#pragma once
// 서버 설정 파일 nvr-server.json(PRD R14 + 계약 10).
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "cluster/cluster_config.h"
#include "onvif/discovery.h"

namespace nvr::server::app {

// 키 저장소(PRD R1.5). provider 는 KWK 공급자 이름 — "dpapi-machine"(Windows 기본) · "systemd-creds"(Linux 기본) ·
// "test-passphrase"(시험 모드 전용). test_passphrase 는 test-passphrase 공급자의 패스프레이즈로, 시험 모드에서만 받는다.
struct KeyStoreConfig {
  std::string provider;
  std::optional<std::string> test_passphrase;
};

struct Config {
  // loadConfig 가 실제로 읽은 설정 파일(절대 경로). 설정 파일 없이 판의 기본값만 쓰면 빈 경로 — 설정 MAC(PRD R21.8)이 본다.
  std::filesystem::path config_file;
  std::filesystem::path data_dir;
  std::string bind = "0.0.0.0";  // 계약 밖 — REST · Media 를 열 주소
  // api_port 는 REST(TLS). TLS 를 끈 개발 빌드(NVR_INSECURE_DEV)에서 api_port 를 주지 않으면 판의 평문 포트.
  // peer_port 는 노드 간 상호 인증 TLS 리스너 포트. 기본값은 모두 판 정보(nvr::Edition)에서 loadConfig 가 채운다.
  uint16_t api_port = 0, media_port = 0, peer_port = 0;
  // 서버 인증서 · 감싼 키는 <data_dir>/tls 의 CertStore(nvr-server --gen-cert · --import-cert)에서 읽는다.
  struct {
    bool enabled = true;  // 계약 밖 — false(평문)는 NVR_INSECURE_DEV 빌드만 받는다. 출시 빌드는 설정을 거부한다
    std::filesystem::path ca;  // 피어 인증서를 검증할 CA PEM(노드 간 mTLS)
    bool allow_tls13 = false;
  } tls;
  struct {
    int gop_cache_max_ms = 2000;  // 캐시된 GOP 가 이보다 길면 IDR 하나만 표시용으로 보낸다
  } live;
  std::string node_id, node_name;  // 비면 nvr.db 에 둔 노드 UUID
  struct {
    std::string name;  // 사이트(관제센터) 표시 이름 — 로그인 응답 site.name(PRD R12.2). 클러스터 노드끼리 같은 값
  } site;
  cluster::ClusterSettings cluster;  // "cluster" 절 — cluster::parseClusterConfig 가 읽는다
  // cluster.join_token_ttl_s — 조인 토큰 유효 기간(초, 0 = 기본 1년 — 시험용, 운영 전 3600 이하로, PRD R17.4 예외)
  int64_t join_token_ttl_s = 0;
  std::vector<std::filesystem::path> volumes;  // 비면 <data_dir>/vol0
  std::vector<std::filesystem::path> spare_volumes;  // volumes 의 {path, role:"spare"}(PRD R2.6 — record 볼륨 장애 때 받는다)
  // volumes[i] 의 설치 때 할당(max_use_pct, 0 = 정하지 않음) — 서버 첫 시동에 볼륨 한도로 적용한다(--setup, R22.13)
  std::vector<int> volume_max_use_pct;
  std::filesystem::path log_dir;               // 비면 판의 로그 폴더(<data_dir>/logs — Linux 설치판은 /var/log 아래)
  std::string log_level = "info";
  KeyStoreConfig key_store;  // provider 가 비면 loadConfig 가 플랫폼 기본값(시험 모드 + test_passphrase 면 test-passphrase)으로 채운다
  // 시험 모드 — test-passphrase 공급자를 받는다. 운영 빌드(NVR_INSECURE_DEV 가 아닌 빌드)는 이 값이나 test_passphrase 를
  // 보면 시작을 거부한다(testModeRefusal).
  bool test_mode = false;
  struct {
    std::vector<std::string> ntp_servers;  // ClockMonitor 가 오차를 잴 SNTP 서버(비면 재지 않는다, PRD R2.4)
  } time;
  uint32_t password_iterations = 600000;
  std::string bootstrap_admin_password;
  struct {
    // 첫 관리자 계정 이름(설치 마법사 5단계, 34장 3.4.1 ④). 계정 이름 규칙(auth::usernameViolation)을 어기면 loadConfig 가
    // 거부하고, users 가 빈 채 bootstrap_admin_password 만 있고 이 값이 없으면 서버가 시작을 거부한다.
    std::string admin_username;
    // 첫 관리자가 첫 로그인 때 비밀번호를 바꿔야 하는가(--setup 이 씀 — 일회용 비밀번호면 늘 참, R22.13). 기본 거짓(개발 판).
    bool admin_must_change = false;
    // 첫 관리 단말 IP(설치 마법사 9단계 MgmtIps, PRD R8.7 · R22.13). 단일 호스트만(아니면 loadConfig 가 거부). users 가
    // 빈 첫 시동에 첫 관리자와 함께 관리 단말 목록에 더한다.
    std::vector<std::string> mgmt_ips;
    // 설치 마법사 3단계(R22.13): 카메라 대역(settings.camera_subnets) · 클라이언트 · 관리 단말 허용 대역(netfilter allow) —
    // 첫 시동(users 0행)에만 적용한다.
    std::vector<std::string> camera_subnets, client_cidrs;
    int retention_days = 0;  // 새 카메라 기본 보존 일수(settings.recording_defaults, 0 = 정하지 않음 · 기존 카메라는 그대로)
  } bootstrap;
  struct {
    std::vector<std::string> reserved_names;  // 기본 금지 이름에 더할 이름(제품 · 업체 · 카메라 모델명)
  } account;
  int live_linger_s = 30;
  struct {
    // 무결성 검사 범위(PRD R21.8): standard(LGPL 라이브러리만 다르면 경고 뒤 계속) · certified(거부). 설치 때 정하고
    // 바꾸는 것은 nvr-server --set-profile 뿐이다. 그 밖 값은 loadConfig 가 거부한다.
    std::string profile = "standard";
  } product;
  // onvif.discovery {"multicast":true,"targets":["IPv4[:포트]"]} — 개발 판만(설치판은 키가 있으면 거부). 기본값은 멀티캐스트만.
  onvif::DiscoveryOptions discovery;
};

// 실행 인자로 설정 파일 값을 덮어쓴다(개발 판만 — 설치판은 main 이 이 인자를 거부한다).
struct ConfigOverrides {
  std::filesystem::path data_dir;  // --data-dir
  std::string instance;            // --instance(비면 판의 기본 인스턴스)
  std::optional<int> port_base;    // --port-base: REST · Media · 노드 간 · 평문 포트를 모두 정한다
};

// 상대 경로는 설정 파일이 있는 폴더를 기준으로 푼다(서비스는 작업 폴더가 일정하지 않다).
// file 이 비면 설정 파일 없이 판의 기본값만 쓴다. data_dir · 포트를 주지 않으면 판의 기본값이다.
// 이 판이 쓸 수 없는 경로 · 포트(다른 판의 이름 공간)이거나 읽거나 해석하지 못하면 std::runtime_error.
Config loadConfig(const std::filesystem::path& file);
Config loadConfig(const std::filesystem::path& file, const ConfigOverrides& overrides);

// 이 빌드가 NVR_INSECURE_DEV(개발 판의 평문 · 시험용 패스프레이즈) 빌드인가.
bool insecureDevBuild();

// 시험 모드 판정(PRD R1.5): 시작을 거부할 까닭, 받으면 nullopt. insecure_dev 는 insecureDevBuild() 를 주고, 시험이 운영
// 빌드 쪽 판정을 개발 빌드에서도 볼 수 있게 인자로 받는다.
// - 운영 빌드: test_mode · key_store.test_passphrase · test-passphrase 공급자 중 하나라도 있으면 거부.
// - 개발 빌드: test-passphrase 공급자 · test_passphrase 는 test_mode 와 함께일 때만, 공급자에는 패스프레이즈가 있어야 한다.
std::optional<std::string> testModeRefusal(const Config& cfg, bool insecure_dev);

}  // namespace nvr::server::app
