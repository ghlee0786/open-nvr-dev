// --restore-upgrade 의 서비스 조작(Linux) — 패키지는 preinst/postinst 가 되돌림을 안내하므로(R22.12) 여기서는 systemd 유닛만 멈추고
// 시작한다. 프로그램 폴더는 판 정보의 serverProgramDir(설치판 /opt/open-nvr/server).
#include "app/restore_upgrade.h"

#include <cstdlib>

#include "nvrcore/edition.h"

namespace nvr::server::app {

RestoreServiceOps platformRestoreOps() {
  RestoreServiceOps o;
  o.stop = [] { return std::system("systemctl stop nvr-server.service") == 0; };
  o.start = [] { return std::system("systemctl start nvr-server.service") == 0; };
  o.program_dir = [] { return nvr::Edition::current().serverProgramDir(); };
  return o;
}

}  // namespace nvr::server::app
