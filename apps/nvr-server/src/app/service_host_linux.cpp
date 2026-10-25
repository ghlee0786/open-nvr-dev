// 서비스 호스트의 Linux 부분. Linux 서버는 평가 구성 밖이다(R22.1) — 등록은 패키지의 systemd 유닛이 하므로
// --install-service · --uninstall-service 는 유닛 안내만 하고 2 로 끝난다. 재시작은 유닛의 Restart= 가 맡는다.
#include "app/service_host.h"

#include <cstdlib>
#include <iostream>

namespace nvr::server::app::service_platform {

namespace {

int guide(const char* verb) {
  const Edition& ed = Edition::current();
  std::cerr << "nvr-server " << verb << ": Linux 에서는 systemd 유닛으로 등록한다 — 이 명령은 하지 않는다.\n"
            << "  유닛 예(/etc/systemd/system/" << ed.serviceName() << ".service):\n"
            << "    [Service]\n"
            << "    ExecStart=<설치 경로>/nvr-server --config <설정 파일>\n"
            << "    User=" << ed.serviceName() << "\n"
            << "    Restart=on-failure\n"
            << "    RestartSec=60\n"
            << "  등록: systemctl daemon-reload && systemctl enable --now " << ed.serviceName() << "\n"
            << "  해제: systemctl disable --now " << ed.serviceName() << " (데이터는 남는다)\n";
  return 2;
}

}  // namespace

int install(const Config&, const std::vector<std::string>&) { return guide("--install-service"); }

int uninstall(const Config&) { return guide("--uninstall-service"); }

void attach(const Edition&) {}

void reportRunning() {}

void reportStopping() {}

void exitWithoutDump(int code) {
  // abort() 는 코어 덤프를 남길 수 있다 — 곧바로 끝낸다.
  std::_Exit(code);
}

}  // namespace nvr::server::app::service_platform
