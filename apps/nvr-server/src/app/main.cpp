// nvr-server [--config <nvr-server.json>] (계약 10). Ctrl+C · SIGTERM 에 정상 종료한다.
// --gen-cert · --import-cert 는 REST 서버 인증서를 넣고 끝나고, keys <하위 명령> 은 키 관리(PRD R1.5)를 하고 끝난다.
// --reseal-config 는 설정 MAC 을 다시 봉인하고 끝난다. --set-profile 은 product.profile(무결성 검사 범위, PRD R21.8)을
// 바꾸고 설정 MAC 을 다시 봉인한 뒤 끝난다.
// --validate-setup · --install-service · --uninstall-service · --doctor 는 설치 관리자가 부르는 운영 명령이다(R22).
// KEK 는 설정 key_store 의 KWK 공급자로 연다 — 패스프레이즈를 설정 · 환경 변수 · 명령줄 · 대화형으로 받지 않는다
// (개발 빌드의 시험 모드만 key_store.test_passphrase).
// 설정 파일 · 데이터 폴더 · 포트의 기본값은 판(nvr::Edition, PRD R22.14)에서 온다. 개발 판만 --data-dir · --instance ·
// --port-base 로 덮어쓸 수 있고, 첫 실행 때 데이터 폴더에 자체 서명 인증서를 만든다.
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "app/config.h"
#include "app/doctor.h"
#include "app/server.h"
#include "app/node_keys.h"
#include "app/service_host.h"
#include "app/validate_setup.h"
#include "integrity/profile_command.h"
#include "integrity/reseal_command.h"
#include "nvrcore/edition.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace {

std::atomic<bool> g_stop{false};

extern "C" void onSignal(int) { g_stop = true; }

std::optional<int> parseInt(const std::string& v) {
  size_t used = 0;
  int n = 0;
  try {
    n = std::stoi(v, &used);
  } catch (const std::exception&) {
    return std::nullopt;
  }
  if (used != v.size()) return std::nullopt;
  return n;
}

}  // namespace

int main(int argc, char** argv) {
  using namespace nvr::server;
  // 설치 관리자의 즉시 검사는 설정 파일 · 키 저장소 없이 돈다(임시 폴더에 풀어 부른다) — 설정 · kc_init 보다 먼저.
  if (argc >= 2 && std::string(argv[1]) == "--validate-setup")
    return app::runValidateSetup(std::vector<std::string>(argv + 2, argv + argc));

  const nvr::Edition& ed = nvr::Edition::current();
  // 다른 판의 인자(설치판의 --data-dir 등 · 개발 판의 --install-service)는 다른 인자보다 먼저 거부한다.
  for (int i = 1; i < argc; ++i)
    if (auto why = ed.rejectOption(argv[i])) {
      std::cerr << "nvr-server: " << *why << "\n";
      return 2;
    }

  std::string config_file;
  app::ConfigOverrides overrides;
  std::optional<app::CertCommand> cert;
  bool reseal = false;
  std::optional<nvr::integrity::Profile> set_profile;
  // 하위 명령(--install-service · --uninstall-service · --doctor · keys)과 그 뒤의 인자 — 인자는 그대로 넘긴다
  // (--config 등은 하위 명령 앞에 둔다).
  std::string verb;
  std::vector<std::string> verb_args;
  bool bad = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const bool has_value = i + 1 < argc;
    auto certCmd = [&]() -> app::CertCommand& { return cert ? *cert : cert.emplace(); };
    if (a == "--config" && has_value)
      config_file = argv[++i];
    else if (a == "--data-dir" && has_value)
      overrides.data_dir = std::filesystem::path(argv[++i]);
    else if (a == "--instance" && has_value)
      overrides.instance = argv[++i];
    else if (a == "--port-base" && has_value) {
      overrides.port_base = parseInt(argv[++i]);
      if (!overrides.port_base) bad = true;
    } else if (a == "--gen-cert")
      certCmd();
    else if (a == "--import-cert" && has_value)
      certCmd().import_chain = std::filesystem::path(argv[++i]);
    else if (a == "--key" && has_value)
      certCmd().import_key = std::filesystem::path(argv[++i]);
    else if (a == "--cn" && has_value)
      certCmd().common_name = argv[++i];
    else if (a == "--san" && has_value)
      certCmd().san.push_back(argv[++i]);
    else if (a == "--days" && has_value)
      certCmd().days = std::atoi(argv[++i]);
    else if (a == "--reseal-config")
      reseal = true;
    else if (a == "--set-profile" && has_value) {
      set_profile = nvr::integrity::parseProfile(argv[++i]);
      if (!set_profile) bad = true;
    } else if (a == "--install-service" || a == "--uninstall-service" || a == "--doctor" || a == "keys") {
      verb = a;
      verb_args.assign(argv + i + 1, argv + argc);
      break;
    } else
      bad = true;
  }
  if (bad || int{reseal} + int{cert.has_value()} + int{set_profile.has_value()} + int{!verb.empty()} > 1) {
    std::cerr << "usage: nvr-server [--config <nvr-server.json>]"
              << (ed.isDev() ? " [--data-dir <dir>] [--instance <이름>] [--port-base <n>]" : "") << "\n"
              << "       nvr-server [--config <nvr-server.json>] --gen-cert [--cn <이름>] [--san <이름>]... [--days <일>]\n"
                 "       nvr-server [--config <nvr-server.json>] --import-cert <chain.pem> [--key <key.pem>]\n"
                 "       nvr-server [--config <nvr-server.json>] --reseal-config\n"
                 "       nvr-server [--config <nvr-server.json>] --set-profile standard|certified\n"
                 "       nvr-server [--config <nvr-server.json>] keys <init|rotate-kek|rotate-kwk|escrow-export|backup|restore> …\n"
                 "       nvr-server [--config <nvr-server.json>] --doctor [--json]\n"
              << (ed.isDev() ? "" : "       nvr-server [--config <nvr-server.json>] --install-service | --uninstall-service\n")
              << "       nvr-server --validate-setup <값 JSON> --out <결과 JSON>\n";
    return 2;
  }

  app::Config cfg;
  try {
    // 설정 파일을 주지 않으면 판의 기본 설정 파일 — 저장소 밖에서 돌리는 개발 판은 ""(설정 파일 없이 판의 기본값만).
    const std::filesystem::path file =
        config_file.empty() ? ed.defaultConfigPath() : std::filesystem::path(config_file);
    cfg = app::loadConfig(file, overrides);
    nvr::log::init(cfg.log_dir, cfg.log_level);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "server.config_failed"}, {"error", e.what()}});
    return 1;
  }

  if (kc_init() != KC_OK) {
    nvr::log::json({{"level", "critical"}, {"event", "server.kcrypto_failed"}, {"error", kc_last_error()}});
    return 1;
  }

  auto finish = [](int rc) {
    nvr::log::get()->flush();
    return rc;
  };
  // 자가 진단은 금지 설정(시험 모드 포함)을 "실패" 항목으로 보여 줘야 하고, 서비스 등록 · 해제는 키를 열지 않는다.
  if (verb == "--doctor") return finish(app::runDoctorCommand(cfg, verb_args));
  if (verb == "--install-service" || verb == "--uninstall-service")
    return finish(app::runServiceCommand(cfg, verb, verb_args));

  // 운영 빌드는 시험 모드 구성으로 키를 열지 않는다(PRD R1.5).
  if (auto why = app::testModeRefusal(cfg, app::insecureDevBuild())) {
    nvr::log::json({{"level", "critical"}, {"event", "server.test_mode_refused"}, {"error", *why}});
    return finish(1);
  }
  if (verb == "keys") return finish(app::runKeysCommand(cfg, verb_args));
  if (cert) return finish(app::runCertCommand(cfg, *cert));
  // 로컬 관리 CLI 는 서버와 같은 키 저장소 · nvr.db 를 연다(openKeys). integrity 영역은 nvrsrv_app 을 링크하지 않으므로
  // 여는 일은 여기서 한다 — 1판 감사 키 파일도 서버 시동과 같이 node_keys.audit 로 옮겨 같은 감사 체인에 남긴다.
  auto withKeys = [&](const char* fail_event, const auto& run) {
    try {
      auto opened = app::openKeys(cfg);
      app::migrateAuditKeyFile(*opened.keys, cfg.data_dir);
      return finish(run(*opened.db, *opened.keys));
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", fail_event}, {"error", e.what()}});
      return finish(1);
    }
  };
  if (reseal)
    return withKeys("integrity.reseal_failed", [&](auto& database, auto& keys) {
      return integrity::runResealConfig(cfg, database, keys);
    });
  if (set_profile)
    return withKeys("integrity.set_profile_failed", [&](auto& database, auto& keys) {
      return integrity::runSetProfile(cfg, database, keys, *set_profile);
    });
  // 개발 판은 설치 마법사가 없으니 첫 실행 때 자체 서명 인증서를 만든다(active.pem 은 CertStore 의 활성 인증서 파일).
  if (ed.isDev() && cfg.tls.enabled && !std::filesystem::exists(cfg.data_dir / "tls" / "active.pem")) {
    nvr::log::json({{"event", "server.dev_self_signed"}, {"dir", record::utf8Path(cfg.data_dir / "tls")}});
    if (app::runCertCommand(cfg, app::CertCommand{}) != 0) return finish(1);
  }

#ifdef _WIN32
  // 새 프로세스 그룹이나 백그라운드로 띄우면 "Ctrl+C 무시" 속성을 물려받는다 — 되돌려야 SIGINT 가 온다.
  SetConsoleCtrlHandler(nullptr, FALSE);
#endif
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
  try {
    return app::runServer(cfg, g_stop);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "critical"}, {"event", "server.failed"}, {"error", e.what()}});
    return finish(1);
  }
}
