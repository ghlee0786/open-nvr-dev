#include "sysmon/local_resource_sampler.h"

#include <algorithm>
#include <functional>
#include <utility>

#include <QThread>
#include <QTimer>

#include "sysmon/local_sampler_probe.h"

namespace nvr::client::sysmon {

ResourceMetric unavailableMetric(ResourceKind kind) {
  ResourceMetric m;
  m.kind = kind;
  m.detail = QStringLiteral("측정 불가");
  return m;
}

namespace {

class SamplerThread : public QThread {
 public:
  SamplerThread(int interval_ms, std::function<void(ResourceSnapshot)> deliver, QObject* parent)
      : QThread(parent), interval_ms_(interval_ms), deliver_(std::move(deliver)) {}

 protected:
  void run() override {
    const auto probe = makeResourceProbe();  // PDH 질의 · DXGI 어댑터 등을 이 스레드에서 열고 닫는다
    QTimer timer;
    connect(&timer, &QTimer::timeout, &timer, [&] { deliver_(probe->sample()); });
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
