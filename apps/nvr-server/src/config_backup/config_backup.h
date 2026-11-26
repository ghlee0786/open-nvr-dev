#pragma once
// 설정 백업 · 복원(인증 기준 대조 V7 · TTA T8 · 34장 4.2.2 ③). 파일 nvr-config-<node>-<UTC>.ncb.
//   내용: nvr.db 의 설정 테이블(복제 테이블 전부 — 사용자 · 프로파일 · 정책 · 관리 단말 · 카메라 · 지역 · 그룹 · 녹화 설정 ·
//   이벤트 규칙 · 레이아웃. settings.perm_epoch 는 뺀다) + nvr-server.json 원문. 녹화 · 감사 · 키는 넣지 않는다.
//   보호: 비밀번호에서 PBKDF2-HMAC-SHA256(salt 16B · 600,000회)으로 유도한 키로 ARIA-256-GCM.
//   AAD = "nvr-config-backup/1/" ‖ node_id ‖ 제품 버전 ‖ 머리 전체(머리의 1바이트 변조도 태그 실패가 되게).
//   노드 키 MAC(형식 판 2): 파일 끝 32바이트 = HMAC-SHA256(KBKDF(노드 config_mac 키, "nvr-config-backup/2/node-mac"),
//   그 앞 전체). 이 노드(또는 같은 노드 키를 되살린 노드)가 만든 백업만 복원한다 — 비밀번호를 아는 관리자가 직접 만든 파일로
//   계정 · 프로파일을 넣지 못하게(PRD R21.8 · R8.4, 결정 E).
//   카메라 자격 증명은 백업 안에서도 봉투다 — 노드 KEK 로 풀어 백업 키에서 KBKDF 로 유도한 자격 증명 키로 다시 감싸고,
//   복원 때 그 키로 풀어 복원 노드의 KEK(ISecretBox)로 다시 감싼다.
// 파일 형식(정수는 big-endian):
//   "NVRCFGB\0"(8) ‖ u16 형식 판(1) ‖ u32 반복 수 ‖ salt(16) ‖ i64 만든 시각(us) ‖ nonce(12) ‖
//   u16 길이 ‖ node_id ‖ u16 길이 ‖ 제품 버전 ‖ 암호문(JSON) ‖ 태그(16) ‖ 노드 키 MAC(32)
// 암호 연산은 kcrypto C API 로만 한다.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "common/common/interfaces.h"
#include "db/database.h"

namespace nvr::server::config_backup {

inline constexpr uint16_t kFormatVersion = 2;
inline constexpr uint32_t kIterations = 600000;

// 복원할 수 없는 파일. reason: bad_format(머리가 틀림 · 잘림) · unsupported_version(형식 판 불일치) ·
// auth_failed(비밀번호가 틀렸거나 내용이 바뀜 — GCM 태그 실패) · node_mac(이 노드 키로 만든 백업이 아님 · MAC 이 바뀜)
class BackupError : public std::runtime_error {
 public:
  explicit BackupError(std::string reason)
      : std::runtime_error("config backup: " + reason), reason_(std::move(reason)) {}
  const std::string& reason() const { return reason_; }

 private:
  std::string reason_;
};

struct Options {
  std::string node_id;
  std::filesystem::path config_file;  // 비면 nvr-server.json 을 넣지도 되돌리지도 않는다
  uint32_t iterations = kIterations;  // 시험만 줄인다(복원은 파일 머리의 값을 쓴다)
  // 복원이 nvr-server.json 을 다시 쓴 직후 부른다(설정 MAC 재봉인, R21.8). DB 테이블은 ConfigMacGuard 가 자기 쓰기로 흡수한다.
  std::function<void()> reseal_config;
  // 노드 키 MAC 의 키(keys.db node_keys 의 config_mac, integrity::loadConfigMacKey). 비면 백업 · 복원을 하지 않는다.
  std::vector<uint8_t> node_mac_key;
};

// 복원 트랜잭션 안에서 부르는 검사(PRD R8.4). before 는 테이블을 바꾸기 전, after 는 바꾼 뒤(커밋 전)다. 예외를 던지면
// 트랜잭션을 되돌리고 그 예외가 restore 밖으로 나간다(설정 파일도 바꾸지 않는다).
struct RestoreChecks {
  std::function<void(db::Database&)> before, after;
  // 미리보기(dry_run): after 까지 부른 뒤 트랜잭션을 되돌리고 설정 파일은 쓰지 않는다. 돌려주는 counts 는 바뀔 수,
  // config_file_restored 는 실제 복원이면 설정 파일을 되돌릴 것인가다.
  bool dry_run = false;
};

struct Created {
  std::string filename;  // nvr-config-<node>-<YYYYMMDDTHHMMSSZ>.ncb
  std::vector<uint8_t> bytes;
  std::string sha256;  // hex
};

struct Restored {
  std::string sha256;  // 받은 파일의 hex
  std::string mode;
  std::string source_node;
  int64_t created_us = 0;
  nlohmann::json counts = nlohmann::json::object();  // 테이블별 {upserted, removed}
  bool config_file_restored = false;
  // 테이블은 되돌렸는데 nvr-server.json 을 바꾸지 못했다(비면 그런 일이 없다). 부르는 쪽은 권한을 다시 평가하고 실패로 남긴다.
  // reason: config_file(바꾸지 못함) · config_reseal(바꿨으나 다시 봉인하지 못함 — 옛 파일로 되돌렸으면 config_file_restored 가
  // false, 되돌리지도 못했으면 true 이고 다음 시동 전에 --reseal-config 가 필요하다).
  std::string config_file_error, config_file_reason;
  std::filesystem::path config_file_kept;  // 되돌리지 못해 남긴 옛 설정 파일의 사본(봉인과 맞는 원본)
  // 설정 파일을 되돌릴 때 지금 값으로 남긴 로컬 전용 키(product · key_store · tls · cluster … — 로컬 콘솔만 바꾼다)
  std::vector<std::string> config_local_kept;
};

class ConfigBackup {
 public:
  // secrets 가 nullptr 이면 카메라 자격 증명을 넣지 않는다(복원도 비운 채 둔다).
  ConfigBackup(db::Database& db, ISecretBox* secrets, Options opts);

  // 비밀번호 규칙(R8.5)은 부르는 쪽이 본다. node_mac_key 가 비면 std::logic_error.
  Created create(std::string_view password);
  // mode: merge(백업의 행을 덮어쓰고 나머지는 둔다) · replace(백업에 없는 행은 지운다). 한 트랜잭션으로 쓴다.
  // nvr-server.json 은 replace 이고 같은 노드의 백업일 때만 되돌린다(다음 시동에 반영). 새 내용은 테이블을 바꾸기 전에 임시
  // 파일로 써 두므로 쓸 수 없으면 아무것도 바꾸지 않고 std::runtime_error 다. 파일을 열 수 없으면 BackupError,
  // 모르는 mode 는 std::invalid_argument.
  // node_mac_key 가 비면 std::logic_error.
  Restored restore(std::span<const uint8_t> file, std::string_view password, const std::string& mode,
                   const RestoreChecks& checks = {});

  const Options& options() const { return opts_; }

 private:
  db::Database& db_;
  ISecretBox* secrets_;
  Options opts_;
};

}  // namespace nvr::server::config_backup
