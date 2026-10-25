// nvr-server [--config <nvr-server.json>] (계약 10). Ctrl+C · SIGTERM 에 정상 종료한다.
// --gen-cert · --import-cert 는 REST 서버 인증서를 넣고 끝난다. `cluster force-active --reason "…"` 은 이중 장애 비상
// 수단(PRD R7.2)으로 로컬 nvr.db 에 강제 승격을 남기고 끝난다.
// 설정 파일 · 데이터 폴더 · 포트의 기본값은 판(nvr::Edition, PRD R22.14)에서 온다. 개발 판만 --data-dir · --instance ·
// --port-base 로 덮어쓸 수 있고, 첫 실행 때 데이터 폴더에 자체 서명 인증서를 만든다.
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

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
#else
#include <termios.h>
#include <unistd.h>
#endif

#include "app/config.h"
#include "app/server.h"
#include "cluster/force_active.h"
#include "nvrcore/edition.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace {

std::atomic<bool> g_stop{false};

extern "C" void onSignal(int) { g_stop = true; }

// 대화형 입력 — 화면에 보이지 않게 에코를 끄고 한 줄을 읽는다.
std::string readPassphrase() {
  std::cerr << "KEK passphrase: " << std::flush;
  std::string line;
#ifdef _WIN32
  HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
  DWORD mode = 0;
  const bool console = GetConsoleMode(h, &mode) != 0;
  if (console) SetConsoleMode(h, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
  std::getline(std::cin, line);
  if (console) SetConsoleMode(h, mode);
#else
  termios old{};
  const bool tty = tcgetattr(STDIN_FILENO, &old) == 0;
  if (tty) {
    termios quiet = old;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
  }
  std::getline(std::cin, line);
  if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &old);
#endif
  std::cerr << "\n";
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return line;
}

std::string envPassphrase() {
#ifdef _WIN32
  // getenv 는 ANSI 코드 페이지로 주므로 넓은 문자로 읽어 UTF-8 로 바꾼다(nvr-export 와 같은 바이트가 되게).
  const wchar_t* w = _wgetenv(L"NVR_KEK_PASSPHRASE");
  return w ? nvr::server::record::utf8Path(std::filesystem::path(w)) : std::string();
#else
  const char* e = std::getenv("NVR_KEK_PASSPHRASE");
  return e ? std::string(e) : std::string();
#endif
}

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
  const nvr::Edition& ed = nvr::Edition::current();
  std::string config_file;
  app::ConfigOverrides overrides;
  std::optional<app::CertCommand> cert;
  std::optional<std::string> force_reason;
  bool bad = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const bool has_value = i + 1 < argc;
    // 다른 판의 인자(설치판의 --data-dir 등 · 개발 판의 --install-service)는 다른 인자보다 먼저 거부한다.
    if (auto why = ed.rejectOption(a)) {
      std::cerr << "nvr-server: " << *why << "\n";
      return 2;
    }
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
    else if (a == "cluster" && has_value && std::string(argv[i + 1]) == "force-active" && !force_reason) {
      force_reason.emplace();
      ++i;
    } else if (a == "--reason" && has_value && force_reason)
      *force_reason = utf8Arg(argv, ++i);
    else
      bad = true;
  }
  if (bad || (force_reason && cert)) {
    std::cerr << "usage: nvr-server [--config <nvr-server.json>]"
              << (ed.isDev() ? " [--data-dir <dir>] [--instance <이름>] [--port-base <n>]" : "") << "\n"
              << "       nvr-server [--config <nvr-server.json>] --gen-cert [--cn <이름>] [--san <이름>]... [--days <일>]\n"
                 "       nvr-server [--config <nvr-server.json>] --import-cert <chain.pem> [--key <key.pem>]\n"
                 "       nvr-server [--config <nvr-server.json>] cluster force-active --reason <사유>\n";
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

  // KEK 가 필요 없다 — 감사는 강제 요청을 적용하는 서버가 남긴다(cluster/force_active.h).
  if (force_reason) {
    const int rc = cluster::forceActive(cfg.data_dir / "nvr.db", cfg.node_id, *force_reason);
    nvr::log::get()->flush();
    return rc;
  }

  if (kc_init() != KC_OK) {
    nvr::log::json({{"level", "critical"}, {"event", "server.kcrypto_failed"}, {"error", kc_last_error()}});
    return 1;
  }

  // 패스프레이즈: 설정 → NVR_KEK_PASSPHRASE → 대화형 입력
  std::string passphrase = cfg.kek_passphrase;
  if (passphrase.empty()) passphrase = envPassphrase();
  if (passphrase.empty()) passphrase = readPassphrase();
  if (passphrase.empty()) {
    nvr::log::json({{"level", "error"}, {"event", "server.no_passphrase"}});
    return 1;
  }
  if (cert) {
    const int rc = app::runCertCommand(cfg, passphrase, *cert);
    nvr::log::get()->flush();
    return rc;
  }
  // 개발 판은 설치 마법사가 없으니 첫 실행 때 자체 서명 인증서를 만든다(active.pem 은 CertStore 의 활성 인증서 파일).
  if (ed.isDev() && cfg.tls.enabled && !std::filesystem::exists(cfg.data_dir / "tls" / "active.pem")) {
    nvr::log::json({{"event", "server.dev_self_signed"}, {"dir", record::utf8Path(cfg.data_dir / "tls")}});
    if (app::runCertCommand(cfg, passphrase, app::CertCommand{}) != 0) {
      nvr::log::get()->flush();
      return 1;
    }
  }

#ifdef _WIN32
  // 새 프로세스 그룹이나 백그라운드로 띄우면 "Ctrl+C 무시" 속성을 물려받는다 — 되돌려야 SIGINT 가 온다.
  SetConsoleCtrlHandler(nullptr, FALSE);
#endif
  std::signal(SIGINT, onSignal);
  std::signal(SIGTERM, onSignal);
  try {
    return app::runServer(cfg, passphrase, g_stop);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "critical"}, {"event", "server.failed"}, {"error", e.what()}});
    nvr::log::get()->flush();
    return 1;
  }
}
