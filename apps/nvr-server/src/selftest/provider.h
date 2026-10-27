#pragma once
// 자체시험 제공자(V8, PRD R21.7). 모듈마다 자기 항목을 SelfTestProvider 로 내고, 서버 조립(app/)이 SelfTestRegistry
// (selftest/registry.h)에 모아 등록한다. 헤더만 있다 — 제공자를 내는 모듈은 이 파일만 포함하고 링크할 것이 없다.
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace nvr::server::selftest {

struct SelfTestResult {
  bool ok = false;
  std::string detail;  // 사람이 읽는 요약 · 실패 사유
};

class SelfTestProvider {
 public:
  virtual ~SelfTestProvider() = default;
  // 결과 항목 이름(kcrypto · auth · audit · netfilter · record · media · integrity · tls)
  virtual std::string name() const = 0;
  // 레지스트리가 한 번에 하나씩 부른다. 던진 예외는 실패(detail = 예외 메시지)로 본다.
  virtual SelfTestResult run() = 0;
};

// 함수 하나로 만든 제공자
class FnSelfTest : public SelfTestProvider {
 public:
  FnSelfTest(std::string name, std::function<SelfTestResult()> fn) : name_(std::move(name)), fn_(std::move(fn)) {}
  std::string name() const override { return name_; }
  SelfTestResult run() override { return fn_(); }

 private:
  std::string name_;
  std::function<SelfTestResult()> fn_;
};

inline std::unique_ptr<SelfTestProvider> makeSelfTest(std::string name, std::function<SelfTestResult()> fn) {
  return std::make_unique<FnSelfTest>(std::move(name), std::move(fn));
}

}  // namespace nvr::server::selftest
