// 이 PC 리소스 — Linux: /proc/stat · /proc/meminfo · /proc/diskstats · /proc/net/dev · statvfs.
// GPU 는 제조사와 상관없이 쓸 수 있는 사용률 인터페이스가 없어 측정 불가로 둔다(Windows 에서 카운터가 없을 때와 같은 모양).
#include "sysmon/local_sampler_probe.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include <sys/statvfs.h>

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QThread>

#include "common/clock.h"
#include "common/paths.h"
#include "sysmon/resource_format.h"

namespace nvr::client::sysmon {
namespace {

// /proc 파일은 크기가 0 으로 보이지만 readAll 은 끝(EOF)까지 읽는다.
QList<QByteArray> readLines(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  return f.readAll().split('\n');
}

// 카운터가 줄었으면(장치 재설정 등) 그 구간은 0 으로 본다.
double delta(quint64 cur, quint64 prev) { return cur >= prev ? static_cast<double>(cur - prev) : 0.0; }

struct CpuTimes {
  quint64 busy = 0, total = 0;
};

struct DiskCounters {
  quint64 read_sectors = 0, write_sectors = 0, io_ms = 0;
};

struct NetCounters {
  quint64 rx = 0, tx = 0;
};

struct Counters {
  std::vector<std::pair<QByteArray, CpuTimes>> cpu;  // "cpu"(전체) 다음 "cpu0" · "cpu1" … 파일 순서대로
  std::optional<QHash<QByteArray, DiskCounters>> disks;
  std::optional<QHash<QByteArray, NetCounters>> nets;
};

std::vector<std::pair<QByteArray, CpuTimes>> readCpu() {
  std::vector<std::pair<QByteArray, CpuTimes>> out;
  for (const QByteArray& line : readLines(QStringLiteral("/proc/stat"))) {
    if (!line.startsWith("cpu")) continue;
    const QList<QByteArray> f = line.simplified().split(' ');
    if (f.size() < 5) continue;
    // user nice system idle iowait irq softirq steal — guest · guest_nice 는 user · nice 에 이미 들어 있어 더하지 않는다.
    CpuTimes t;
    for (qsizetype i = 1; i < std::min<qsizetype>(f.size(), 9); ++i) t.total += f[i].toULongLong();
    const quint64 idle = f[4].toULongLong() + (f.size() > 5 ? f[5].toULongLong() : 0);
    t.busy = t.total - std::min(idle, t.total);
    out.emplace_back(f[0], t);
  }
  return out;
}

// 물리 디스크만(/sys/block/<이름>/device 가 있는 것) — 파티션 · loop · dm · zram 은 같은 I/O 를 겹쳐 세므로 뺀다.
// Windows PhysicalDisk(_Total) 과 같은 범위다.
std::optional<QHash<QByteArray, DiskCounters>> readDisks() {
  QFile f(QStringLiteral("/proc/diskstats"));
  if (!f.open(QIODevice::ReadOnly)) return std::nullopt;
  QHash<QByteArray, DiskCounters> out;
  for (const QByteArray& line : f.readAll().split('\n')) {
    // major minor name reads merged sectors_read ms writes merged sectors_written ms in_flight io_ticks …
    const QList<QByteArray> fs = line.simplified().split(' ');
    if (fs.size() < 13) continue;
    QByteArray sys_name = fs[2];
    sys_name.replace('/', '!');  // "cciss/c0d0" 는 /sys/block 에서 "cciss!c0d0"
    if (!QFileInfo::exists(QStringLiteral("/sys/block/%1/device").arg(QString::fromLatin1(sys_name)))) continue;
    out.insert(fs[2], {fs[5].toULongLong(), fs[9].toULongLong(), fs[12].toULongLong()});
  }
  return out;
}

std::optional<QHash<QByteArray, NetCounters>> readNets() {
  QFile f(QStringLiteral("/proc/net/dev"));
  if (!f.open(QIODevice::ReadOnly)) return std::nullopt;
  QHash<QByteArray, NetCounters> out;
  for (const QByteArray& line : f.readAll().split('\n')) {
    // "  eth0: rx_bytes packets errs drop fifo frame compressed multicast tx_bytes …"(앞 두 줄은 머리글이라 ':' 가 없다)
    const qsizetype colon = line.indexOf(':');
    if (colon < 0) continue;
    const QByteArray name = line.left(colon).trimmed();
    if (name == "lo") continue;
    const QList<QByteArray> fs = line.mid(colon + 1).simplified().split(' ');
    if (fs.size() < 9) continue;
    out.insert(name, {fs[0].toULongLong(), fs[8].toULongLong()});
  }
  return out;
}

// /sys/class/net/<이름>/speed 는 Mbps. 내려간 인터페이스는 읽기가 EINVAL 로 실패하고, 가상 인터페이스는 -1 을 준다.
double linkBitsPerSec(const QByteArray& name) {
  QFile f(QStringLiteral("/sys/class/net/%1/speed").arg(QString::fromLatin1(name)));
  if (!f.open(QIODevice::ReadOnly)) return 0;
  bool ok = false;
  const long long mbps = f.readAll().trimmed().toLongLong(&ok);
  return ok && mbps > 0 ? static_cast<double>(mbps) * 1e6 : 0;
}

class Probe : public ResourceProbe {
 public:
  Probe() : data_dir_(appDataDir()) {
    prev_ = read();  // 기준 표본
    clock_.start();
  }

  ResourceSnapshot sample() override {
    Counters cur = read();
    const double secs = static_cast<double>(clock_.restart()) / 1000.0;
    ResourceSnapshot s;
    s.scope = ResourceScope::ThisPc;
    s.taken_us = wallUs();
    s.metrics = {cpu(cur), unavailableMetric(ResourceKind::Gpu), ram(), disk(cur, secs), net(cur, secs)};
    prev_ = std::move(cur);
    return s;
  }

 private:
  static Counters read() { return {readCpu(), readDisks(), readNets()}; }

  std::optional<double> cpuPercent(const QByteArray& name, const CpuTimes& cur) const {
    const auto it = std::find_if(prev_.cpu.begin(), prev_.cpu.end(), [&](const auto& p) { return p.first == name; });
    if (it == prev_.cpu.end()) return std::nullopt;
    const double total = delta(cur.total, it->second.total);
    if (total <= 0) return std::nullopt;
    return 100.0 * delta(cur.busy, it->second.busy) / total;
  }

  ResourceMetric cpu(const Counters& cur) const {
    ResourceMetric m = unavailableMetric(ResourceKind::Cpu);
    m.items = {{QStringLiteral("논리 프로세서"), QStringLiteral("%1개").arg(QThread::idealThreadCount())}};
    for (const auto& [name, times] : cur.cpu) {
      const auto v = cpuPercent(name, times);
      if (name == "cpu") {
        if (v) {
          m.percent = clampPercent(*v);
          m.detail = QStringLiteral("사용률 ") + formatPercent(m.percent);
        }
      } else {
        // "cpu3" → "CPU 3"
        m.items.append({QStringLiteral("CPU ") + QString::fromLatin1(name.mid(3)),
                        v ? formatPercent(clampPercent(*v)) : QStringLiteral("측정 불가")});
      }
    }
    return m;
  }

  // Windows(GlobalMemoryStatusEx ullAvailPhys)와 같은 뜻으로 "사용 가능" = MemAvailable(회수 가능한 캐시 포함).
  static ResourceMetric ram() {
    ResourceMetric m = unavailableMetric(ResourceKind::Ram);
    std::optional<double> total, avail;
    for (const QByteArray& line : readLines(QStringLiteral("/proc/meminfo"))) {
      const QList<QByteArray> f = line.simplified().split(' ');  // "MemTotal: 16303420 kB"
      if (f.size() < 2) continue;
      if (f[0] == "MemTotal:") total = f[1].toDouble() * 1024;
      if (f[0] == "MemAvailable:") avail = f[1].toDouble() * 1024;
    }
    if (!total || !avail || *total <= 0) return m;
    const double used = *total - *avail;
    m.percent = clampPercent(100.0 * used / *total);
    m.detail = QStringLiteral("%1 / %2 사용").arg(formatBytes(used), formatBytes(*total));
    m.items = {{QStringLiteral("사용"), formatBytes(used)},
               {QStringLiteral("전체"), formatBytes(*total)},
               {QStringLiteral("사용 가능"), formatBytes(*avail)}};
    return m;
  }

  ResourceMetric disk(const Counters& cur, double secs) const {
    ResourceMetric m = unavailableMetric(ResourceKind::Disk);
    if (cur.disks && prev_.disks && secs > 0) {
      // 사용률 = I/O 가 진행 중이던 시간의 비율(io_ticks) — Windows 의 100 − % Idle Time 과 같은 뜻. 디스크 평균.
      double busy_sum = 0, read_bytes = 0, write_bytes = 0;
      int n = 0;
      for (auto it = cur.disks->cbegin(); it != cur.disks->cend(); ++it) {
        const auto p = prev_.disks->constFind(it.key());
        if (p == prev_.disks->cend()) continue;
        busy_sum += 100.0 * delta(it->io_ms, p->io_ms) / (secs * 1000.0);
        // diskstats 의 섹터는 장치의 섹터 크기와 상관없이 항상 512 바이트다.
        read_bytes += delta(it->read_sectors, p->read_sectors) * 512;
        write_bytes += delta(it->write_sectors, p->write_sectors) * 512;
        ++n;
      }
      if (n > 0) {
        m.percent = clampPercent(busy_sum / n);
        m.detail = QStringLiteral("사용률 ") + formatPercent(m.percent);
        m.items.append({QStringLiteral("읽기"), formatRate(read_bytes / secs)});
        m.items.append({QStringLiteral("쓰기"), formatRate(write_bytes / secs)});
      }
    }
    // Windows 는 시스템 드라이브를 보이지만 Linux 는 드라이브 문자가 없어 클라이언트 데이터 폴더(설정 · 캐시)가 있는 마운트를 보인다.
    struct statvfs st {};
    if (statvfs(QFile::encodeName(data_dir_).constData(), &st) == 0 && st.f_blocks > 0) {
      const double unit = static_cast<double>(st.f_frsize);
      const double total = unit * static_cast<double>(st.f_blocks), free_all = unit * static_cast<double>(st.f_bfree),
                   avail = unit * static_cast<double>(st.f_bavail);
      m.items.append({QStringLiteral("데이터 폴더 %1").arg(data_dir_),
                      QStringLiteral("%1 / %2 사용 · %3 남음")
                          .arg(formatBytes(total - free_all), formatBytes(total), formatBytes(avail))});
    }
    return m;
  }

  ResourceMetric net(const Counters& cur, double secs) const {
    ResourceMetric m = unavailableMetric(ResourceKind::Net);
    if (!cur.nets || !prev_.nets || secs <= 0) return m;
    double rx = 0, tx = 0, bw = 0;
    for (auto it = cur.nets->cbegin(); it != cur.nets->cend(); ++it) {
      const auto p = prev_.nets->constFind(it.key());
      if (p == prev_.nets->cend()) continue;
      rx += delta(it->rx, p->rx) / secs;
      tx += delta(it->tx, p->tx) / secs;
      bw += linkBitsPerSec(it.key());
    }
    // rx · tx 는 바이트/초, bw 는 비트/초(Windows 의 Bytes Total/sec 와 Current Bandwidth 합과 같은 계산)
    if (bw > 0) {
      m.percent = clampPercent(100.0 * (rx + tx) * 8 / bw);
      m.detail = QStringLiteral("수신 %1 · 송신 %2").arg(formatMbps(rx * 8), formatMbps(tx * 8));
    }
    m.items.append({QStringLiteral("수신"), formatMbps(rx * 8)});
    m.items.append({QStringLiteral("송신"), formatMbps(tx * 8)});
    if (bw > 0) m.items.append({QStringLiteral("대역폭(합)"), formatMbps(bw)});
    return m;
  }

  QString data_dir_;
  Counters prev_;
  QElapsedTimer clock_;
};

}  // namespace

std::unique_ptr<ResourceProbe> makeResourceProbe() { return std::make_unique<Probe>(); }

}  // namespace nvr::client::sysmon
