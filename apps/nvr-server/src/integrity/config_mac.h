#pragma once
// 설정값 MAC(PRD R21.8 '설정값' 행). 보호 테이블 · nvr-server.json 의 HMAC 을 노드 로컬 cluster_state
// "config_mac/v1" 에 두고, 시동 때 대조하고(startupCheck) 운영 중에는 감시 스레드가 대조 · 갱신한다(start).
//
// 정상 쓰기와 직접 고침을 가르는 기준은 PRAGMA data_version 이다 — 같은 연결에서 읽은 값은 다른 연결(sqlite3 CLI 등)이
// 커밋했을 때만 바뀐다. 바뀌지 않았으면 서버 자신의 쓰기뿐이므로 MAC 을 다시 계산해 기록하고, 바뀌었으면 기록과 먼저
// 대조해 다르면 on_tamper 를 부르고 기록을 덮어쓰지 않는다(다시 봉인은 --reseal-config 뿐).
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "db/database.h"

namespace nvr::store {
class KeyStore;
}

namespace nvr::server::integrity {

// users · roles · user_roles · settings · cameras + camera_subnets · mgmt_terminals(그때 nvr.db 에 없으면 빈 테이블로 본다)
const std::vector<std::string>& protectedTables();

struct ConfigMacResult {
  bool ok = true;
  bool fresh_sealed = false;
  std::vector<std::string> mismatched;  // "file:nvr-server.json" · "table:<이름>" · "record:missing"
};

// keys.db node_keys 의 config_mac(32바이트). KEK 에서 유도하지 않는다.
std::vector<uint8_t> loadConfigMacKey(nvr::store::KeyStore& ks);

class ConfigMacGuard {
 public:
  // config_file 이 비면 파일 MAC 없음(기록의 "file" 은 null).
  ConfigMacGuard(db::Database& db, std::vector<uint8_t> key, std::filesystem::path config_file);
  ~ConfigMacGuard();
  ConfigMacGuard(const ConfigMacGuard&) = delete;
  ConfigMacGuard& operator=(const ConfigMacGuard&) = delete;

  // 기록 없음 + users 0행(새 데이터 폴더) → resealAll · fresh_sealed. 기록 없음 + users 있음 → "record:missing".
  // 기록 있음 → verifyAll.
  ConfigMacResult startupCheck();
  // 지금 값과 기록을 대조한다(기록은 고치지 않는다).
  ConfigMacResult verifyAll();
  // 지금 값으로 기록을 새로 쓴다(--reseal-config · 새 데이터 폴더).
  void resealAll();
  // 감시 스레드(1초 주기)와 Database 구독(보호 테이블의 upsert/remove/복제 적용/스냅숏 직후 갱신)을 켠다.
  // on_tamper 는 감시 스레드에서 처음 탐지했을 때 한 번 불린다.
  void start(std::function<void(const ConfigMacResult&)> on_tamper);
  // 마지막으로 자기 쓰기를 반영하고 멈춘다. 여러 번 불러도 된다.
  void stop();
  ConfigMacResult lastResult() const;

 private:
  struct Record {
    std::optional<std::string> file;
    std::map<std::string, std::string> tables;
  };
  // db 뮤텍스를 잡고 한 읽기 트랜잭션 안에서 부른다.
  int64_t dataVersion();
  std::optional<Record> readRecord();
  void writeRecord(const Record& r);
  std::string tableMac(const std::string& table);
  std::optional<std::string> fileMac();
  Record computeAll();
  static ConfigMacResult compare(const Record& expected, const Record& actual);
  // fn 을 BEGIN … COMMIT 안에서 돌린다(실패면 ROLLBACK 하고 다시 던진다). 열린 트랜잭션 안이면 false(돌리지 않음).
  bool inSnapshot(const std::function<void()>& fn);

  void tick();
  void onChange(const db::Change& ch);
  void setResult(const ConfigMacResult& r);

  db::Database& db_;
  std::vector<uint8_t> key_;
  std::filesystem::path config_file_;

  // 순서: db 뮤텍스 → state_mu_ (on_tamper 는 둘 다 놓고 부른다)
  mutable std::mutex state_mu_;
  ConfigMacResult last_;
  int64_t last_dv_ = -1;       // 마지막으로 확인한 data_version
  int64_t last_changes_ = -1;  // 그때의 sqlite3_total_changes(자기 연결의 쓰기 수)
  bool tampered_ = false;      // 탐지 뒤에는 기록을 갱신하지 않는다

  std::function<void(const ConfigMacResult&)> on_tamper_;
  int sub_ = 0;
  std::mutex run_mu_;
  std::condition_variable run_cv_;
  bool stop_ = false, wake_ = false;
  std::thread worker_;
};

}  // namespace nvr::server::integrity
