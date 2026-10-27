#pragma once
// record 영역의 자체시험 제공자(V8) — 활성 녹화 작업자(볼륨별 쓰기 스레드) 생존 · 볼륨 쓰기 가능. Recorder 가 제공자보다
// 오래 살아야 한다.
#include <memory>

#include "record/recorder.h"
#include "selftest/provider.h"

namespace nvr::server::record {

inline std::unique_ptr<selftest::SelfTestProvider> makeSelfTestProvider(Recorder& recorder) {
  return selftest::makeSelfTest("record", [&recorder] {
    selftest::SelfTestResult r;
    r.ok = recorder.selfTest(&r.detail);
    return r;
  });
}

}  // namespace nvr::server::record
