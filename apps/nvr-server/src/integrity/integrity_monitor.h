#pragma once
// 제품 무결성(PRD R21.7 · R21.8, 작업 목록 O6) — 시동 판정 · 하루 1회 · 관리자 요청(POST /integrity/verify) 검사와
// 설정 MAC(ConfigMacGuard) 결과를 한 상태로 묶는다. 운영 중 실패는 integrity.failed 감사 · critical 로그와 함께 관리 쓰기를
// 막는다(writesAllowed — REST 503 mgmt_readonly). 녹화 · 라이브는 그대로 두고, 다음 시동은 시동 검사가 거부한다.
//
// 설치 폴더 = 실행 파일 폴더(없으면 그 부모)에서 manifest.json 이 있는 곳. 모드 = 개발 판 Mode::Dev, 설치판
// modeFromModuleInfo(). 매니페스트가 없으면 설치판은 시동 거부, 개발 판은 경고(integrity.no_manifest) 뒤
// configuration "unverified" 로 계속한다(빌드 폴더에서 도는 기존 시험).
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>
#include <nvrintegrity/integrity_service.h>

#include "integrity/config_mac.h"

namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::integrity {

struct IntegrityStatus {
  bool ok = false;                     // 관리 쓰기를 막을 까닭이 없다(제품 판정 ≠ Refuse · 설정 MAC 일치 · 운영 중 실패 없음)
  std::string configuration;           // evaluated(매니페스트 그대로) · modified · unverified(매니페스트 없음)
  nvr::integrity::Profile profile = nvr::integrity::Profile::Standard;
  bool manifest_found = false;
  nvr::integrity::Verdict verdict = nvr::integrity::Verdict::Refuse;
  nvr::integrity::Report product;
  ConfigMacResult config;
  int64_t checked_us = 0;              // 0 = 아직 검사하지 않았다
};

// 계약 [E] 의 응답 모양 — {"ok","configuration","profile","product":{"ok","signature_ok","issues":[{path,scope,kind}]},
// "config":{"ok","mismatched"},"checked_us"}
nlohmann::json toJson(const IntegrityStatus& s);

class IntegrityMonitor {
 public:
  struct Options {
    std::filesystem::path install_dir;  // 비면 findInstallDir()
    std::optional<nvr::integrity::Mode> mode;  // 비면 defaultMode()
    std::optional<bool> require_manifest;      // 비면 설치판만 요구
    nvr::integrity::Profile profile = nvr::integrity::Profile::Standard;
    std::chrono::milliseconds period = std::chrono::hours(24);  // 운영 중 주기 검사(시험은 줄인다)
  };

  // config · audit 은 nullptr 이어도 된다(설정 MAC 없음 · 감사 없음). 둘 다 이 객체보다 오래 살아야 한다.
  IntegrityMonitor(Options opts, ConfigMacGuard* config, auth::AuditLog* audit);
  ~IntegrityMonitor();
  IntegrityMonitor(const IntegrityMonitor&) = delete;
  IntegrityMonitor& operator=(const IntegrityMonitor&) = delete;

  static std::filesystem::path findInstallDir();
  static nvr::integrity::Mode defaultMode();

  // 시동 판정(제품만 — 설정 MAC 시동 대조는 ConfigMacGuard::startupCheck). Refuse → critical server.integrity_failed ·
  // 감사 integrity.failed, Modified → 경고 · 감사 integrity.third_party_modified, Pass → 감사 integrity.check.
  nvr::integrity::Verdict startupCheck();
  // 지금 제품 · 설정 MAC 을 다시 본다. 실패면(처음 한 번) integrity.failed 감사 · critical 로그 · 쓰기 제한.
  IntegrityStatus verifyNow();
  IntegrityStatus status() const;
  bool writesAllowed() const { return writes_allowed_; }
  // ConfigMacGuard::start 의 on_tamper — 감시 스레드가 찾은 설정 변조.
  void onConfigTamper(const ConfigMacResult& r);

  // 하루 1회(Options::period) 검사 스레드. 끝날 때마다 감사 integrity.check(시스템).
  void start();
  void stop();

 private:
  struct Product {
    bool manifest_found = false;
    nvr::integrity::Report report;
    nvr::integrity::Verdict verdict = nvr::integrity::Verdict::Refuse;
  };
  Product checkProduct() const;
  ConfigMacResult checkConfig();
  void fail(const std::string& target, const nlohmann::json& detail);
  void audit(const std::string& action, const std::string& result, const nlohmann::json& detail);
  IntegrityStatus statusLocked() const;

  Options opts_;
  ConfigMacGuard* config_;
  auth::AuditLog* audit_;

  mutable std::mutex mu_;
  Product product_;
  int64_t checked_us_ = 0;
  std::atomic<bool> writes_allowed_{true};
  bool failed_ = false;  // integrity.failed 를 이미 남겼다(쓰기 제한은 다음 시동까지 풀리지 않는다)

  std::mutex run_mu_;
  std::condition_variable run_cv_;
  bool stop_ = false;
  std::thread worker_;
};

}  // namespace nvr::server::integrity
