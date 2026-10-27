#pragma once
// integrity 영역의 자체시험 제공자(V8) — 제품 매니페스트 · 설정 MAC 을 R21.8 과 같은 함수(IntegrityMonitor::verifyNow)로
// 다시 본다. 실패하면 verifyNow 의 기존 대응(integrity.failed · 관리 쓰기 제한)이 함께 돈다. monitor 가 제공자보다 오래 살아야
// 한다.
#include <memory>
#include <string>

#include "integrity/integrity_monitor.h"
#include "selftest/provider.h"

namespace nvr::server::integrity {

inline std::unique_ptr<selftest::SelfTestProvider> makeSelfTestProvider(IntegrityMonitor& monitor) {
  return selftest::makeSelfTest("integrity", [&monitor] {
    const auto s = monitor.verifyNow();
    std::string detail = "구성 " + s.configuration + " · 제품 " + (s.product.ok ? "일치" : "불일치") + " · 설정 MAC " +
                         (s.config.ok ? "일치" : "불일치");
    return selftest::SelfTestResult{s.ok, detail};
  });
}

}  // namespace nvr::server::integrity
