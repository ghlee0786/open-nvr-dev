// nvr-server --config <nvr-server.json> (계약 10). Ctrl+C · SIGTERM 에 정상 종료한다.
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

#include "app/config.h"
#include "app/server.h"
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

}  // namespace

int main(int argc, char** argv) {
  std::string config_file;
  for (int i = 1; i < argc; ++i)
    if (std::string(argv[i]) == "--config" && i + 1 < argc) config_file = argv[++i];
  if (config_file.empty()) {
    std::cerr << "usage: nvr-server --config <nvr-server.json>\n";
    return 2;
  }

  using namespace nvr::server;
  app::Config cfg;
  try {
    cfg = app::loadConfig(std::filesystem::path(config_file));
    nvr::log::init(cfg.log_dir, cfg.log_level);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "server.config_failed"}, {"error", e.what()}});
    return 1;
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
