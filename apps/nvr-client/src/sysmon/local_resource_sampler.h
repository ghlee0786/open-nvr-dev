#pragma once
// 이 PC 리소스(계약 6) — 백그라운드 스레드에서 읽는다. Windows 는 PDH · GlobalMemoryStatusEx · DXGI,
// Linux 는 /proc · statvfs(local_sampler_win.cpp · local_sampler_linux.cpp).
#include <QObject>

#include "common/resource_types.h"

class QThread;

namespace nvr::client::sysmon {

class LocalResourceSampler : public QObject {
  Q_OBJECT
 public:
  explicit LocalResourceSampler(QObject* parent = nullptr);
  ~LocalResourceSampler() override;

  // 표본 스레드를 띄운다. 이미 돌고 있으면 새 주기로 다시 시작한다.
  // PDH 비율은 두 번 읽어야 나오므로 첫 updated 는 interval_ms 뒤에 온다.
  void start(int interval_ms = 1000);
  // 스레드가 끝날 때까지 기다린다. 그 뒤로는 updated 가 오지 않는다.
  void stop();
  bool isRunning() const;
  // 마지막 표본(아직 없으면 metrics 가 빔). scope ThisPc, 측정 불가 항목은 percent -1.
  ResourceSnapshot snapshot() const;

 signals:
  void updated(const nvr::client::ResourceSnapshot& snapshot);

 private:
  QThread* thread_ = nullptr;
  // stop 뒤 늦게 도착한 이전 스레드의 표본을 버리려고 start 마다 올린다.
  quint64 generation_ = 0;
  ResourceSnapshot last_;
};

}  // namespace nvr::client::sysmon
