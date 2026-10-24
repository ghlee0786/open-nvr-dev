#pragma once
// 서버 설정 파일 nvr-server.json(PRD R14 + 계약 10).
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace nvr::server::app {

struct Config {
  std::filesystem::path data_dir;
  std::string bind = "0.0.0.0";  // 계약 밖 — REST · Media 를 열 주소
  // api_port 는 REST(TLS). TLS 를 끈 개발 빌드(NVR_INSECURE_DEV)에서 api_port 를 주지 않으면 평문 7080.
  // peer_port 는 노드 간 상호 인증 TLS 리스너 포트.
  uint16_t api_port = 7443, media_port = 7081, peer_port = 7444;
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
    std::string role = "primary";
    std::vector<std::string> peers;
    std::string witness, secret, self_url, media_url;  // self_url · media_url 이 비면 bind 와 포트로 만든다
  } cluster;
  std::vector<std::filesystem::path> volumes;  // 비면 <data_dir>/vol0
  std::filesystem::path log_dir;               // 비면 <data_dir>/logs
  std::string log_level = "info";
  std::string kek_passphrase;
  uint32_t kek_iterations = 600000, password_iterations = 600000;
  std::string bootstrap_admin_password;
  int live_linger_s = 30;
};

// 상대 경로는 설정 파일이 있는 폴더를 기준으로 푼다(서비스는 작업 폴더가 일정하지 않다).
// 읽거나 해석하지 못하면 std::runtime_error.
Config loadConfig(const std::filesystem::path& file);

}  // namespace nvr::server::app
