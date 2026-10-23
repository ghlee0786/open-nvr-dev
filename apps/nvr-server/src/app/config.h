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
  uint16_t api_port = 7080, media_port = 7081;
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
