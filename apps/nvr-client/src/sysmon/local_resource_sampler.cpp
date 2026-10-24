#include "sysmon/local_resource_sampler.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <QHash>
#include <QStringList>
#include <QThread>
#include <QTimer>

#ifdef _WIN32
#include <windows.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wrl/client.h>
#endif

#include "common/clock.h"
#include "sysmon/resource_format.h"

namespace nvr::client::sysmon {
namespace {

ResourceMetric unavailable(ResourceKind kind) {
  ResourceMetric m;
  m.kind = kind;
  m.detail = QStringLiteral("측정 불가");
  return m;
}

#ifdef _WIN32

using Microsoft::WRL::ComPtr;

// PDH 질의 하나. 비율 카운터는 직전 수집과의 차이로 값이 나오므로 최소 두 번 수집해야 한다.
class Pdh {
 public:
  Pdh() {
    if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) query_ = nullptr;
  }
  ~Pdh() {
    if (query_) PdhCloseQuery(query_);
  }
  Pdh(const Pdh&) = delete;
  Pdh& operator=(const Pdh&) = delete;

  // 영문 경로로 더한다 — 한국어 Windows 는 카운터 이름이 번역되어 있어 PdhAddCounter 로는 못 찾는다.
  // 없는 카운터면 nullptr.
  PDH_HCOUNTER add(const wchar_t* path) {
    PDH_HCOUNTER c = nullptr;
    if (!query_ || PdhAddEnglishCounterW(query_, path, 0, &c) != ERROR_SUCCESS) return nullptr;
    return c;
  }
  bool collect() { return query_ && PdhCollectQueryData(query_) == ERROR_SUCCESS; }

  // % 카운터도 100 에서 자르지 않는다(% Processor Utility 는 터보 때 100 을 넘는다 — 자르기는 clampPercent).
  static constexpr DWORD kFormat = PDH_FMT_DOUBLE | PDH_FMT_NOCAP100;

  static std::optional<double> value(PDH_HCOUNTER c) {
    if (!c) return std::nullopt;
    PDH_FMT_COUNTERVALUE v{};
    if (PdhGetFormattedCounterValue(c, kFormat, nullptr, &v) != ERROR_SUCCESS) return std::nullopt;
    if (v.CStatus != PDH_CSTATUS_VALID_DATA && v.CStatus != PDH_CSTATUS_NEW_DATA) return std::nullopt;
    return v.doubleValue;
  }

  // 와일드카드 카운터의 인스턴스별 값(읽지 못하면 nullopt, 인스턴스가 없으면 빈 목록)
  static std::optional<std::vector<std::pair<QString, double>>> values(PDH_HCOUNTER c) {
    if (!c) return std::nullopt;
    DWORD bytes = 0, count = 0;
    PDH_STATUS st = PdhGetFormattedCounterArrayW(c, kFormat, &bytes, &count, nullptr);
    if (st == ERROR_SUCCESS) return std::vector<std::pair<QString, double>>{};
    if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA)) return std::nullopt;
    std::vector<std::byte> buf(bytes);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    if (PdhGetFormattedCounterArrayW(c, kFormat, &bytes, &count, items) != ERROR_SUCCESS) return std::nullopt;
    std::vector<std::pair<QString, double>> out;
    out.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
      const auto& it = items[i];
      // 사이에 끝난 프로세스의 GPU 엔진 등은 상태가 무효로 온다 — 건너뛴다.
      if (it.FmtValue.CStatus != PDH_CSTATUS_VALID_DATA && it.FmtValue.CStatus != PDH_CSTATUS_NEW_DATA) continue;
      out.emplace_back(QString::fromWCharArray(it.szName), it.FmtValue.doubleValue);
    }
    return out;
  }

  static std::optional<double> sum(PDH_HCOUNTER c) {
    auto vs = values(c);
    if (!vs) return std::nullopt;
    double s = 0;
    for (const auto& [name, v] : *vs) s += v;
    return s;
  }

 private:
  PDH_HQUERY query_ = nullptr;
};

double asDouble(ULONGLONG bytes) { return static_cast<double>(bytes); }

// PDH GPU Engine 인스턴스 이름과 DXGI 어댑터를 잇는 열쇠 "0X…_0X…"(LUID High_Low)
QString luidKey(const LUID& luid) {
  return QString::asprintf("0x%08X_0x%08X", static_cast<unsigned>(luid.HighPart), static_cast<unsigned>(luid.LowPart))
      .toUpper();
}
// "pid_1234_luid_0x00000000_0x0000D1A5_phys_0_eng_3_engtype_3D" → "0X00000000_0X0000D1A5"
QString luidOfInstance(const QString& instance) {
  const qsizetype from = instance.indexOf(QLatin1String("luid_"));
  if (from < 0) return {};
  const qsizetype to = instance.indexOf(QLatin1String("_phys"), from);
  return instance.mid(from + 5, to < 0 ? -1 : to - from - 5).toUpper();
}

struct GpuAdapter {
  ComPtr<IDXGIAdapter3> adapter;
  QString name;
  QString luid;
};

// 표본 스레드 안에서만 만들고 쓰고 지운다.
class Probe {
 public:
  Probe() {
    cpu_ = pdh_.add(L"\\Processor Information(_Total)\\% Processor Utility");
    if (!cpu_) cpu_ = pdh_.add(L"\\Processor Information(_Total)\\% Processor Time");
    disk_idle_ = pdh_.add(L"\\PhysicalDisk(_Total)\\% Idle Time");
    disk_read_ = pdh_.add(L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec");
    disk_write_ = pdh_.add(L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec");
    net_total_ = pdh_.add(L"\\Network Interface(*)\\Bytes Total/sec");
    net_rx_ = pdh_.add(L"\\Network Interface(*)\\Bytes Received/sec");
    net_tx_ = pdh_.add(L"\\Network Interface(*)\\Bytes Sent/sec");
    net_bw_ = pdh_.add(L"\\Network Interface(*)\\Current Bandwidth");
    // 드라이버 · OS 에 따라 없을 수 있다(WDDM 2.x 이상) — 없으면 GPU 사용률은 측정 불가.
    gpu_3d_ = pdh_.add(L"\\GPU Engine(*engtype_3D)\\Utilization Percentage");
    openAdapters();
    pdh_.collect();  // 기준 표본
  }

  ResourceSnapshot sample() {
    collected_ = pdh_.collect();
    ResourceSnapshot s;
    s.scope = ResourceScope::ThisPc;
    s.taken_us = wallUs();
    s.metrics = {cpu(), gpu(), ram(), disk(), net()};
    return s;
  }

 private:
  std::optional<double> value(PDH_HCOUNTER c) const { return collected_ ? Pdh::value(c) : std::nullopt; }
  std::optional<double> sum(PDH_HCOUNTER c) const { return collected_ ? Pdh::sum(c) : std::nullopt; }

  void openAdapters() {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return;
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
      DXGI_ADAPTER_DESC1 d{};
      ComPtr<IDXGIAdapter3> a3;
      // Microsoft Basic Render Driver 같은 소프트웨어 어댑터는 뺀다.
      if (FAILED(a->GetDesc1(&d)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || FAILED(a.As(&a3))) continue;
      adapters_.push_back({a3, QString::fromWCharArray(d.Description), luidKey(d.AdapterLuid)});
    }
  }

  ResourceMetric cpu() const {
    ResourceMetric m = unavailable(ResourceKind::Cpu);
    if (auto v = value(cpu_)) {
      m.percent = clampPercent(*v);
      m.detail = QStringLiteral("사용률 ") + formatPercent(m.percent);
    }
    m.items = {{QStringLiteral("논리 프로세서"), QStringLiteral("%1개").arg(QThread::idealThreadCount())}};
    return m;
  }

  ResourceMetric gpu() const {
    ResourceMetric m = unavailable(ResourceKind::Gpu);
    // 엔진 인스턴스(프로세스 × 엔진)를 어댑터별로 더하고 가장 바쁜 어댑터를 값으로 쓴다.
    std::optional<QHash<QString, double>> per_adapter;
    if (auto vs = collected_ ? Pdh::values(gpu_3d_) : std::nullopt) {
      per_adapter.emplace();
      for (const auto& [instance, v] : *vs) (*per_adapter)[luidOfInstance(instance)] += v;
      double busiest = 0;
      for (double v : *per_adapter) busiest = std::max(busiest, v);
      m.percent = clampPercent(busiest);
      m.detail = QStringLiteral("3D 사용률 ") + formatPercent(m.percent);
    }
    for (const auto& a : adapters_) {
      QStringList parts;
      if (per_adapter) parts << QStringLiteral("3D ") + formatPercent(clampPercent(per_adapter->value(a.luid, 0)));
      // CurrentUsage 는 시스템 전체가 아니라 이 프로세스(디코딩 표면 등)의 사용량이다.
      DXGI_QUERY_VIDEO_MEMORY_INFO info{};
      if (SUCCEEDED(a.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
        parts << QStringLiteral("이 앱 메모리 %1 / 예산 %2").arg(formatBytes(asDouble(info.CurrentUsage)), formatBytes(asDouble(info.Budget)));
      m.items.append({a.name, parts.isEmpty() ? QStringLiteral("측정 불가") : parts.join(QStringLiteral(" · "))});
    }
    return m;
  }

  static ResourceMetric ram() {
    ResourceMetric m = unavailable(ResourceKind::Ram);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms) || ms.ullTotalPhys == 0) return m;
    const double total = asDouble(ms.ullTotalPhys), avail = asDouble(ms.ullAvailPhys), used = total - avail;
    m.percent = clampPercent(100.0 * used / total);
    m.detail = QStringLiteral("%1 / %2 사용").arg(formatBytes(used), formatBytes(total));
    m.items = {{QStringLiteral("사용"), formatBytes(used)},
               {QStringLiteral("전체"), formatBytes(total)},
               {QStringLiteral("사용 가능"), formatBytes(avail)}};
    return m;
  }

  ResourceMetric disk() const {
    ResourceMetric m = unavailable(ResourceKind::Disk);
    if (auto idle = value(disk_idle_)) {
      m.percent = clampPercent(100.0 - *idle);
      m.detail = QStringLiteral("사용률 ") + formatPercent(m.percent);
    }
    if (auto rd = value(disk_read_)) m.items.append({QStringLiteral("읽기"), formatRate(*rd)});
    if (auto wr = value(disk_write_)) m.items.append({QStringLiteral("쓰기"), formatRate(*wr)});
    wchar_t windir[MAX_PATH]{};
    if (GetSystemWindowsDirectoryW(windir, MAX_PATH) >= 3) {
      const std::wstring root(windir, 3);  // "C:\"
      ULARGE_INTEGER avail{}, total{}, free_all{};
      if (GetDiskFreeSpaceExW(root.c_str(), &avail, &total, &free_all) && total.QuadPart > 0)
        m.items.append({QStringLiteral("시스템 드라이브 %1").arg(QString::fromWCharArray(windir, 2)),
                        QStringLiteral("%1 / %2 사용 · %3 남음")
                            .arg(formatBytes(asDouble(total.QuadPart - free_all.QuadPart)), formatBytes(asDouble(total.QuadPart)),
                                 formatBytes(asDouble(avail.QuadPart)))});
    }
    return m;
  }

  ResourceMetric net() const {
    ResourceMetric m = unavailable(ResourceKind::Net);
    const auto total = sum(net_total_), rx = sum(net_rx_), tx = sum(net_tx_), bw = sum(net_bw_);
    // Bytes Total/sec 는 바이트, Current Bandwidth 는 비트/초
    if (total && bw && *bw > 0) {
      m.percent = clampPercent(100.0 * *total * 8 / *bw);
      m.detail = QStringLiteral("사용률 ") + formatPercent(m.percent);
    }
    if (rx) m.items.append({QStringLiteral("수신"), formatMbps(*rx * 8)});
    if (tx) m.items.append({QStringLiteral("송신"), formatMbps(*tx * 8)});
    if (bw) m.items.append({QStringLiteral("대역폭(합)"), formatMbps(*bw)});
    if (m.percent >= 0 && rx && tx)
      m.detail = QStringLiteral("수신 %1 · 송신 %2").arg(formatMbps(*rx * 8), formatMbps(*tx * 8));
    return m;
  }

  Pdh pdh_;
  bool collected_ = false;
  PDH_HCOUNTER cpu_ = nullptr, disk_idle_ = nullptr, disk_read_ = nullptr, disk_write_ = nullptr;
  PDH_HCOUNTER net_total_ = nullptr, net_rx_ = nullptr, net_tx_ = nullptr, net_bw_ = nullptr;
  PDH_HCOUNTER gpu_3d_ = nullptr;
  std::vector<GpuAdapter> adapters_;
};

#else

// Windows 밖에서는 측정하지 않는다(빌드만 되게).
class Probe {
 public:
  ResourceSnapshot sample() {
    ResourceSnapshot s;
    s.taken_us = wallUs();
    for (auto k : {ResourceKind::Cpu, ResourceKind::Gpu, ResourceKind::Ram, ResourceKind::Disk, ResourceKind::Net})
      s.metrics.append(unavailable(k));
    return s;
  }
};

#endif

class SamplerThread : public QThread {
 public:
  SamplerThread(int interval_ms, std::function<void(ResourceSnapshot)> deliver, QObject* parent)
      : QThread(parent), interval_ms_(interval_ms), deliver_(std::move(deliver)) {}

 protected:
  void run() override {
    Probe probe;  // PDH 질의 · DXGI 어댑터를 이 스레드에서 열고 닫는다
    QTimer timer;
    connect(&timer, &QTimer::timeout, &timer, [&] { deliver_(probe.sample()); });
    timer.start(interval_ms_);
    exec();
  }

 private:
  int interval_ms_;
  std::function<void(ResourceSnapshot)> deliver_;
};

}  // namespace

LocalResourceSampler::LocalResourceSampler(QObject* parent) : QObject(parent) {}

LocalResourceSampler::~LocalResourceSampler() { stop(); }

void LocalResourceSampler::start(int interval_ms) {
  stop();
  const quint64 gen = generation_;
  // 0 이하면 QTimer 가 쉬지 않고 돈다 — PDH 비율도 의미가 없어지므로 하한을 둔다.
  thread_ = new SamplerThread(
      std::max(interval_ms, 100),
      [this, gen](ResourceSnapshot s) {
        // 표본 스레드에서 불린다 — 이 객체의 스레드로 넘겨 last_ · updated 를 다룬다.
        QMetaObject::invokeMethod(
            this,
            [this, gen, s = std::move(s)] {
              if (gen != generation_) return;
              last_ = s;
              emit updated(last_);
            },
            Qt::QueuedConnection);
      },
      this);
  thread_->setObjectName(QStringLiteral("nvr-sysmon"));
  // 보통 우선순위 — LowPriority 면 PC 가 바쁠 때 몇 분씩 돌지 못해 배지가 멈춘다. 표본 작업은 가볍다.
  thread_->start();
}

void LocalResourceSampler::stop() {
  if (!thread_) return;
  // exec() 전에 quit 해도 QThread 가 기억해 두었다가 exec() 가 바로 끝난다.
  thread_->quit();
  thread_->wait();
  delete thread_;
  thread_ = nullptr;
  ++generation_;  // 이미 큐에 올라온 표본을 버린다
}

bool LocalResourceSampler::isRunning() const { return thread_ && thread_->isRunning(); }

ResourceSnapshot LocalResourceSampler::snapshot() const { return last_; }

}  // namespace nvr::client::sysmon
