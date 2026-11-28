// nvr-server [--config <nvr-server.json>] (계약 10). Ctrl+C · SIGTERM 에 정상 종료한다.
// --gen-cert · --import-cert 는 REST 서버 인증서를, --import-node-cert 는 노드 간 mTLS 노드 인증서 · 클러스터 CA 를 넣고
// 끝나고, keys <하위 명령> 은 키 관리(PRD R1.5)를 하고 끝난다. --print-routes 는 구성별 수신 포트 · 라우트 목록(R21.5)을
// 내고 끝난다.
// `cluster force-active --reason "…"` 은 이중 장애 비상 수단(PRD R7.2)으로 로컬 nvr.db 에 강제 승격을 남기고 끝난다.
// --reseal-config 는 설정 MAC 을 다시 봉인하고 끝난다. --set-profile 은 product.profile(무결성 검사 범위, PRD R21.8)을
// 바꾸고 설정 MAC 을 다시 봉인한 뒤 끝난다.
// `admin netfilter off` 는 접속 허용 · 차단 목록을 끄는 로컬 복구 명령(OS 관리자 · 감사)이다.
// `admin mgmt-ip list|add|remove` 는 관리 단말 IP 목록의 로컬 복구 명령(OS 관리자 · 감사 mgmt_ip.recover, PRD R8.7)이다.
// --version 은 제품 · 구성요소 식별 정보(V5 — 실행 파일 · kcrypto 해시 · 매니페스트 해시 · OpenSSL 버전)를 JSON 으로 내고 끝난다.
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
// CommandLineToArgvW
#include <shellapi.h>
#endif

#include "app/config.h"
#include "app/doctor.h"
#include "app/force_active_command.h"
#include "app/install_audit.h"
#include "app/join_token_command.h"
#include "app/crypto_reinit_command.h"
#include "app/mgmt_ip_command.h"
#include "app/node_audit.h"
#include "app/restore_upgrade.h"
#include "app/server.h"
#include "app/setup_command.h"
#include "app/upgrade_commands.h"
#include "app/node_keys.h"
#include "app/service_host.h"
#include "app/validate_setup.h"
#include "integrity/identity.h"
#include "integrity/integrity_monitor.h"
#include "integrity/profile_command.h"
#include "integrity/reseal_command.h"
#include "integrity/verify_install_command.h"
#include "net/netfilter_command.h"
#include "nvrcore/edition.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace {

std::atomic<bool> g_stop{false};

extern "C" void onSignal(int) { g_stop = true; }

// 명령줄 인자 i 를 UTF-8 로(--reason 처럼 사람이 쓰는 글). Windows 의 argv 는 ANSI 코드 페이지라 넓은 문자로 다시 읽는다.
std::string utf8Arg(char** argv, int i) {
#ifdef _WIN32
  int n = 0;
  LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
  std::string out = w && i < n ? nvr::server::record::utf8Path(std::filesystem::path(w[i])) : std::string(argv[i]);
  LocalFree(w);
  return out;
#else
  return argv[i];
#endif
}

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
  // 업그레이드 되돌림(R22.12 6단계) — 설치판이 백업해 둔 옛 판 실행 파일로 부른다. 설정을 읽기 전에(새 판 설정일 수 있다).
  if (argc == 3 && std::string(argv[1]) == "--restore-upgrade") {
    const std::string b = utf8Arg(argv, 2);
    auto ops = app::platformRestoreOps();
    ops.on_restored = [](const std::filesystem::path& data) {  // 감사 system.upgrade(rolled_back) — 되돌린 옛 설정 · 키로
      if (kc_get_state() != KC_STATE_APPROVED && kc_init() != KC_OK) return;
      const app::Config cfg = app::loadConfig(data / "nvr-server.json", {});
      auto opened = app::openKeys(cfg);
      const auto audit = app::openCommandAudit(cfg, *opened.db, *opened.keys);
      auth::AuditEvent ev;
      ev.action = "system.upgrade";
      ev.target = "nvr-server";
      ev.reason = "rolled_back";
      ev.detail = {{"result", "rolled_back"}};
      audit->write(ev);
    };
    return app::restoreUpgrade(std::filesystem::path(std::u8string(b.begin(), b.end())), ops, std::cout);
  }
  // 설치 마법사 창 7 [연결 시험](R22.13 · R17.4 예외) — 설정 · 키 없이 토큰 지문으로 첫 노드를 고정 확인만 한다.
  if (argc >= 2 && std::string(argv[1]) == "--probe-peer") {
    std::vector<std::string> a;
    for (int k = 2; k < argc; ++k) a.push_back(utf8Arg(argv, k));
    return app::runProbePeerCommand(a);
  }
  // 설치판의 설정 적용(PRD R22.13) — 설정 파일이 아직 없거나 바뀌기 전이라 설정을 읽기 전에 한다. [--config f] --setup --answers f
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "--setup") {
      std::filesystem::path config = nvr::Edition::current().defaultConfigPath(), answers;
      bool ok = true;
      for (int k = 1; k < argc; ++k) {
        const std::string a = argv[k];
        if (a == "--setup") continue;
        if ((a == "--data-dir" || a == "--instance" || a == "--port-base") && k + 1 < argc) {
          ++k;  // 개발 판 인자 — 설정 적용은 설정 파일의 값만 본다
          continue;
        }
        if ((a == "--config" || a == "--answers") && k + 1 < argc) {
          const std::string val = utf8Arg(argv, ++k);
          (a == "--config" ? config : answers) = std::filesystem::path(std::u8string(val.begin(), val.end()));
        } else {
          ok = false;
        }
      }
      if (!ok || answers.empty()) {
        std::cerr << "usage: nvr-server [--config <nvr-server.json>] --setup --answers <값 JSON>\n";
        return 2;
      }
      return app::runSetupCommand(config, answers, std::cout);
    }
  // 식별 정보는 설정 · 키 없이 낸다. 해시는 kcrypto 로 계산한다 — 자가시험이 실패하면 해시는 null 이고 종료 코드는 1.
  if (argc == 2 && std::string(argv[1]) == "--version") {
    const bool kc_ok = kc_init() == KC_OK;
    std::cout << integrity::productIdentity().dump(2) << "\n";
    return kc_ok ? 0 : 1;
  }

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
  std::optional<std::string> force_reason;
  std::optional<std::string> reinit_reason;  // crypto reinit --reason(결정 I)
  bool reseal = false;
  bool print_routes = false;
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
    else if (a == "--import-node-cert" && has_value) {
      certCmd().import_chain = std::filesystem::path(argv[++i]);
      certCmd().node = true;
    } else if (a == "--cluster-ca" && has_value)
      certCmd().cluster_ca = std::filesystem::path(argv[++i]);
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
    else if (a == "--print-routes")
      print_routes = true;
    else if (a == "--set-profile" && has_value) {
      set_profile = nvr::integrity::parseProfile(argv[++i]);
      if (!set_profile) bad = true;
    } else if (a == "cluster" && has_value && std::string(argv[i + 1]) == "join-token" && verb.empty()) {
      verb = "cluster join-token";  // 첫 노드의 일회용 조인 토큰(R22.13 창 7 · R17.4 예외)
      ++i;
    } else if (a == "cluster" && has_value && std::string(argv[i + 1]) == "force-active" && !force_reason) {
      force_reason.emplace();
      ++i;
    } else if (a == "crypto" && has_value && std::string(argv[i + 1]) == "reinit" && !reinit_reason) {
      reinit_reason.emplace();
      ++i;
    } else if (a == "--reason" && has_value && force_reason)
      *force_reason = utf8Arg(argv, ++i);
    else if (a == "--reason" && has_value && reinit_reason)
      *reinit_reason = utf8Arg(argv, ++i);
    else if (a == "--install-service" || a == "--uninstall-service" || a == "--doctor" || a == "keys" ||
               a == "admin" || a == "--audit-event" || a == "--verify-install" || a == "--migrate" ||
               a == "--upgrade-precheck") {
      verb = a;
      // 하위 명령의 인자에는 사람이 쓰는 글(--label · --reason 등)이 있다 — Windows 에서도 UTF-8 로(spare 15).
      for (int j = i + 1; j < argc; ++j) verb_args.push_back(utf8Arg(argv, j));
      break;
    } else
      bad = true;
  }
  if (bad || int{reseal} + int{cert.has_value()} + int{set_profile.has_value()} + int{!verb.empty()} +
                 int{force_reason.has_value()} + int{reinit_reason.has_value()} + int{print_routes} >
                 1) {
    std::cerr << "usage: nvr-server [--config <nvr-server.json>]"
              << (ed.isDev() ? " [--data-dir <dir>] [--instance <이름>] [--port-base <n>]" : "") << "\n"
              << "       nvr-server [--config <nvr-server.json>] --gen-cert [--cn <이름>] [--san <이름>]... [--days <일>]\n"
                 "       nvr-server [--config <nvr-server.json>] --import-cert <chain.pem> [--key <key.pem>]\n"
                 "       nvr-server [--config <nvr-server.json>] --import-node-cert <chain.pem> --key <key.pem> --cluster-ca <ca.pem>\n"
                 "       nvr-server [--config <nvr-server.json>] --print-routes\n"
                 "       nvr-server [--config <nvr-server.json>] --reseal-config\n"
                 "       nvr-server [--config <nvr-server.json>] --set-profile standard|certified\n"
                 "       nvr-server [--config <nvr-server.json>] keys <init|rotate-kek|rotate-kwk|escrow-export|backup|restore> …\n"
                 "       nvr-server [--config <nvr-server.json>] --doctor [--json]\n"
                 "       nvr-server [--config <nvr-server.json>] admin netfilter off\n"
                 "       nvr-server [--config <nvr-server.json>] admin mgmt-ip list | add <ip> [--label <이름>] [--kind admin|readonly] | remove <ip>\n"
                 "       nvr-server [--config <nvr-server.json>] cluster force-active --reason <사유>\n"
                 "       nvr-server [--config <nvr-server.json>] cluster join-token\n"
                 "       nvr-server [--config <nvr-server.json>] crypto reinit --reason <사유>\n"
                 "       nvr-server [--config <nvr-server.json>] --audit-event system.uninstall|system.reinstall [--reason <글>]\n"
                 "       nvr-server [--config <nvr-server.json>] --verify-install | --migrate | --upgrade-precheck\n"
              << (ed.isDev() ? "" : "       nvr-server [--config <nvr-server.json>] --install-service | --uninstall-service\n")
              << "       nvr-server --validate-setup <값 JSON> --out <결과 JSON>\n"
                 "       nvr-server --version\n";
    return 2;
  }

  app::Config cfg;
  try {
    // 설정 파일을 주지 않으면 판의 기본 설정 파일 — 저장소 밖에서 돌리는 개발 판은 ""(설정 파일 없이 판의 기본값만).
    const std::filesystem::path file =
        config_file.empty() ? ed.defaultConfigPath() : std::filesystem::path(config_file);
    cfg = app::loadConfig(file, overrides);
    nvr::log::init(cfg.log_dir, cfg.log_level);
    for (const auto& w : cfg.cluster.warnings) nvr::log::json({{"level", "warn"}, {"event", "config.warning"}, {"msg", w}});
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "server.config_failed"}, {"error", e.what()}});
    return 1;
  }

  // 성공 경로는 KEK 가 필요 없다 — 감사는 강제 요청을 적용하는 서버가 남긴다(cluster/force_active.h).
  if (force_reason) {
    const int rc = app::runForceActiveCommand(cfg, *force_reason);
    nvr::log::get()->flush();
    return rc;
  }
  // 도는 서버의 모듈이 ERROR 일 때 쓴다 — 이 프로세스는 요청만 남긴다(감사는 적용한 서버가, 거부는 이 명령이).
  if (reinit_reason) {
    const int rc = app::runCryptoReinitCommand(cfg, *reinit_reason);
    nvr::log::get()->flush();
    return rc;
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
  // 설치판의 업그레이드 단계(PRD R22.12) — 키를 열지 않는다. 결과는 표준 출력의 JSON 하나.
  if (verb == "--verify-install")
    return finish(integrity::runVerifyInstall(integrity::IntegrityMonitor::findInstallDir(),
                                              integrity::IntegrityMonitor::defaultMode(),
                                              *nvr::integrity::parseProfile(cfg.product.profile), std::cout));
  if (verb == "--migrate") return finish(app::runMigrateCommand(cfg, std::cout));
  if (verb == "--upgrade-precheck") return finish(app::runUpgradePrecheckCommand(cfg, std::cout));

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
      const auto audit = app::openCommandAudit(cfg, database, keys);  // 서버와 같은 audit.db(ⓐ2)
      return integrity::runResealConfig(cfg, database, keys, *audit);
    });
  if (set_profile)
    return withKeys("integrity.set_profile_failed", [&](auto& database, auto& keys) {
      const auto audit = app::openCommandAudit(cfg, database, keys);
      return integrity::runSetProfile(cfg, database, keys, *audit, *set_profile);
    });
  if (verb == "cluster join-token")
    return withKeys("cluster.join_token_failed", [&](auto& database, auto& keys) {
      const auto audit = app::openCommandAudit(cfg, database, keys);
      return app::runJoinTokenCommand(cfg, database, keys, *audit, std::cout);
    });
  if (verb == "admin" && !verb_args.empty() && verb_args[0] == "mgmt-ip")
    return withKeys("mgmt_ip.admin_failed", [&](auto& database, auto& keys) {
      return app::runMgmtIpCommand(cfg, database, keys, std::vector<std::string>(verb_args.begin() + 1, verb_args.end()));
    });
  if (verb == "admin")
    return withKeys("netfilter.admin_failed", [&](auto& database, auto& keys) {
      const auto audit = app::openCommandAudit(cfg, database, keys);
      return net::runAdminCommand(cfg, database, keys, *audit, verb_args);
    });
  // 설치 관리자의 제거 · 재설치 감사(V4 · R22.12) — 인자 오류는 키를 열기 전에 2.
  if (verb == "--audit-event") {
    const auto install_audit = app::parseInstallAuditArgs(verb_args);
    if (!install_audit) {
      std::cerr << "usage: nvr-server --audit-event system.uninstall|system.reinstall [--reason <글>]\n";
      return finish(2);
    }
    return withKeys("system.install_audit_failed",
                    [&](auto& database, auto& keys) { return app::runInstallAudit(cfg, database, keys, *install_audit); });
  }
  // 개발 판은 설치 마법사가 없으니 첫 실행 때 자체 서명 인증서를 만든다(active.pem 은 CertStore 의 활성 인증서 파일).
  if (ed.isDev() && cfg.tls.enabled && !std::filesystem::exists(cfg.data_dir / "tls" / "active.pem")) {
    nvr::log::json({{"event", "server.dev_self_signed"}, {"dir", record::utf8Path(cfg.data_dir / "tls")}});
    app::CertCommand first;
    first.automatic = true;
    if (app::runCertCommand(cfg, first) != 0) return finish(1);
  }

#ifdef _WIN32
  // 새 프로세스 그룹이나 백그라운드로 띄우면 "Ctrl+C 무시" 속성을 물려받는다 — 되돌려야 SIGINT 가 온다.
  SetConsoleCtrlHandler(nullptr, FALSE);
#endif
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
#ifndef _WIN32
  // 상대가 끊은 TLS 연결에 close_notify 를 쓰면(OpenSSL 은 MSG_NOSIGNAL 없이 write) SIGPIPE 로 프로세스가 죽는다 — 끊김은
  // 쓰기 오류로만 받는다(노드 간 · 증인 연결).
  std::signal(SIGPIPE, SIG_IGN);
#endif
  try {
    return app::runServer(cfg, g_stop, print_routes ? &std::cout : nullptr);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "critical"}, {"event", "server.failed"}, {"error", e.what()}});
    return finish(1);
  }
}
