#include "app/keys_platform.h"

#include <termios.h>
#include <unistd.h>

#include <cstdlib>
#include <iostream>

namespace nvr::server::app {

const char* platformKwkProvider() { return "systemd-creds"; }

std::unique_ptr<nvr::store::IKwkProvider> makePlatformKwkProvider() { return nvr::store::makeSystemdKwkProvider(); }

bool localAdminConsole(std::string* why) {
  if (geteuid() != 0) {
    if (why) *why = "root(sudo)로 돌려야 한다";
    return false;
  }
  if (std::getenv("SSH_CONNECTION") != nullptr) {
    if (why) *why = "서버의 로컬 콘솔에서 돌려야 한다(SSH 세션 거부)";
    return false;
  }
  return true;
}

std::string readConsoleSecret(const char* prompt) {
  std::cerr << prompt << std::flush;
  termios old{};
  const bool tty = tcgetattr(STDIN_FILENO, &old) == 0;
  if (tty) {
    termios quiet = old;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
  }
  std::string line;
  std::getline(std::cin, line);
  if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &old);
  std::cerr << "\n";
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return line;
}

}  // namespace nvr::server::app
