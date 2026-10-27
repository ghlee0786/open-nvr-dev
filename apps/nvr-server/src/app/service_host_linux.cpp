// 서비스 호스트의 Linux 부분. Linux 서버는 평가 구성 밖이다(R22.1) — 등록은 패키지의 systemd 유닛이 하므로
// --install-service · --uninstall-service 는 유닛 안내만 하고 2 로 끝난다. 재시작은 유닛의 Restart= 가 맡는다.
#include "app/service_host.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <nlohmann/json.hpp>

namespace nvr::server::app::service_platform {

namespace {

// 이 노드의 KWK 자격 이름(PRD R1.5): <data>/keys/kek-*.bin 의 kdf.cred. 노드별 이름 전의 설치(kdf 에 cred 없음)는 nvr-kwk,
// 키를 아직 만들지 않았으면 이름 꼴만 보인다.
std::string kwkCredential(const Config& cfg) {
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator(cfg.data_dir / "keys", ec)) {
    const std::string f = e.path().filename().string();
    if (f.rfind("kek-", 0) != 0 || e.path().extension() != ".bin") continue;
    std::ifstream in(e.path(), std::ios::binary);
    const auto j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_object() || j.value("kwk_provider", "") != "systemd-creds") continue;
    const auto& kdf = j.contains("kdf") ? j["kdf"] : nlohmann::json();
    return kdf.is_object() && kdf.contains("cred") && kdf["cred"].is_string() ? kdf["cred"].get<std::string>()
                                                                               : std::string("nvr-kwk");
  }
  return "nvr-kwk-<노드 UUID>";
}

int guide(const char* verb, const Config& cfg) {
  const Edition& ed = Edition::current();
  std::cerr << "nvr-server " << verb << ": Linux 에서는 systemd 유닛으로 등록한다 — 이 명령은 하지 않는다.\n"
            << "  유닛 예(/etc/systemd/system/" << ed.serviceName() << ".service):\n"
            << "    [Service]\n"
            << "    ExecStart=<설치 경로>/nvr-server --config <설정 파일>\n"
            << "    User=" << ed.serviceName() << "\n"
            << "    LoadCredentialEncrypted=" << kwkCredential(cfg) << "\n"
            << "    Restart=on-failure\n"
            << "    RestartSec=60\n"
            << "  등록: systemctl daemon-reload && systemctl enable --now " << ed.serviceName() << "\n"
            << "  해제: systemctl disable --now " << ed.serviceName() << " (데이터는 남는다)\n";
  return 2;
}

}  // namespace

int install(const Config& cfg, const std::vector<std::string>&) { return guide("--install-service", cfg); }

int uninstall(const Config& cfg) { return guide("--uninstall-service", cfg); }

void attach(const Edition&) {}

void reportRunning() {}

void reportStopping() {}

void exitWithoutDump(int code) {
  // abort() 는 코어 덤프를 남길 수 있다 — 곧바로 끝낸다.
  std::_Exit(code);
}

}  // namespace nvr::server::app::service_platform
