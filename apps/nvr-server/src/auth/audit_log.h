#pragma once
// 감사 로그. 노드 로컬 파일 audit.db(WAL · synchronous=FULL)에 HMAC 체인으로 남긴다. 암호 연산은 kcrypto C API 로만
// 한다(먼저 kc_init). 서버 안의 모든 감사 행은 이 클래스 하나로 쓴다 — 텍스트 로그는 감사 기록을 대신하지 않는다.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"

struct sqlite3;

namespace nvr::server::auth {

// 감사 행 하나. action 은 감사 이벤트 카탈로그 코드(auth.login · camera.update …)다. 빈 문자열은 NULL 로 넣는다.
struct AuditEvent {
  std::string action;
  // auth · perm · view · export · request · retention · config · security · audit. 비면 action 으로 정한다.
  std::string category;
  std::string user_id;
  std::string username;  // 시스템 작업은 비워 둔다("system" 으로 넣는다)
  std::string ip;
  std::string target;
  std::string result = "ok";  // ok · denied · failed
  std::string reason;         // 사유 · 거부 코드
  nlohmann::json detail;      // 이전 → 이후 값 등. null 이면 NULL
};

// action 의 분류(카탈로그 표). 표에 없는 코드는 "config".
std::string auditCategoryOf(const std::string& action);

// 노드 밖 앵커 — seq 행까지의 체인 머리. JSON 은 {node_id, seq, rows, chain_head(hex), ts_us}.
struct AuditCheckpoint {
  std::string node_id;
  int64_t seq = 0;
  int64_t rows = 0;  // 만들 때 audit 표의 행 수
  int64_t ts_us = 0;
  std::vector<uint8_t> chain_head;
};
void to_json(nlohmann::json& j, const AuditCheckpoint& c);
void from_json(const nlohmann::json& j, AuditCheckpoint& c);

// 체크포인트를 노드 밖(이중화 피어 · syslog)으로 보내는 곳. send 는 감사 쓰기 경로에서 불리므로 짧게 끝나야 한다
// (느린 곳은 구현이 큐에 넣고 바로 돌아온다).
class IAuditCheckpointSink {
 public:
  virtual ~IAuditCheckpointSink() = default;
  virtual bool send(const AuditCheckpoint& cp, std::string* error) = 0;
  // 이 곳이 마지막으로 받아 둔 체크포인트 — 검증이 대조한다. 되읽을 수 없는 곳(syslog)은 nullopt.
  virtual std::optional<AuditCheckpoint> latest() { return std::nullopt; }
};

// syslog 로 보낸다: RFC 5424 메시지(facility log audit · notice, MSGID audit.checkpoint, 본문 = 체크포인트 JSON)를
// RFC 5425(TLS) 의 octet-counting 틀 "<길이> <메시지>" 로 감싸 transport 에 넘긴다. TLS 연결은 transport 가 맡는다.
class SyslogCheckpointSink : public IAuditCheckpointSink {
 public:
  using Transport = std::function<bool(const std::string& frame, std::string* error)>;
  SyslogCheckpointSink(std::string hostname, Transport transport);
  bool send(const AuditCheckpoint& cp, std::string* error) override;
  static std::string frame(const std::string& hostname, const AuditCheckpoint& cp);

 private:
  std::string hostname_;
  Transport transport_;
};

struct AuditOptions {
  std::string node_id;                       // genesis 에 들어간다 — 노드마다 고정
  int64_t max_bytes = int64_t{1024} << 20;   // audit.max_mb. 그중 5% 는 예약 영역
  int retention_days = 730;                  // audit.retention_days. 365 미만은 365 로 올린다
  int perm_retention_days = 1095;            // 권한 분류(perm) 행. 1,095 미만은 1,095 로 올린다
  int64_t checkpoint_rows = 1000;            // 이만큼 쌓이면 체크포인트
  int64_t checkpoint_interval_us = 600'000'000;  // 또는 이만큼 지나면(새 행이 있을 때)
  bool background = true;                    // 1초마다 tick() 을 부르는 스레드를 띄운다(시험은 끄고 직접 부른다)
  std::function<int64_t()> epoch;            // 행의 epoch. 없으면 0
  std::function<int64_t()> now_us;           // 시험용 가짜 시계. 없으면 nvr::nowUs
};

// 조회 조건. 빈 문자열 · 0 은 거르지 않는다. user 는 username 또는 user_id.
// user · action · result · category 는 쉼표로 여러 값(같은 필터 안은 OR)을 받는다. target 은 값 하나(쉼표가 든 대상이 있다).
// 필터(user · action · result · category · target · q) 사이는 match_any 가 false 면 AND, true 면 OR 이다. 기간(from · to)은
// 언제나 AND 다. q 는 대상 · 사유의 부분 일치(ASCII 대소문자 무시).
struct AuditQuery {
  int64_t from_us = 0, to_us = 0;
  std::string user, action, result, category, target;
  std::string q;
  std::string sort = "ts";     // ts · seq · user · action · result · category — 같은 값끼리는 seq 를 같은 방향으로
  std::string order = "desc";  // asc · desc
  bool match_any = false;
  int limit = 1000;
};
// AuditQuery::sort 로 받는 값인가
bool auditSortValid(const std::string& sort);

// 용량 — used_pct 는 예약 영역을 뺀 일반 영역(max_bytes 의 95%) 기준. level: ok · warn(70%) · critical(90%) · full(100%).
struct AuditCapacity {
  int64_t used_bytes = 0, max_bytes = 0;
  int used_pct = 0;
  std::string level = "ok";
};
void to_json(nlohmann::json& j, const AuditCapacity& c);

// 옮겨 넣는 행(옛 nvr.db 표 이전) — 원래 시각을 그대로 쓴다.
struct AuditImportRow {
  int64_t ts_us = 0;
  AuditEvent event;
};

// 옛 nvr.db audit 표 한 행(SELECT * 의 JSON)의 chain — prev 는 앞 행의 chain(첫 행은 빈 값).
std::vector<uint8_t> legacyAuditChain(const std::vector<uint8_t>& key, const std::vector<uint8_t>& prev,
                                      const nlohmann::json& row);

// 각 행에 chain = HMAC-SHA256(audit_key, prev_chain ‖ canonical(row)) 를 단다. 첫 행의 prev 는
// genesis = HMAC-SHA256(audit_key, "nvr-audit-genesis" ‖ node_id). seq 는 1 부터 빈틈없이 늘고 지운 번호를 다시 쓰지 않는다.
class AuditLog {
 public:
  // audit.db 를 열거나 만든다. 실패하면 std::runtime_error.
  static std::unique_ptr<AuditLog> open(const std::filesystem::path& path, std::vector<uint8_t> audit_key,
                                        AuditOptions options);
  // 옛 API — nvr.db 의 옛 audit 표(id · detail 문자열, genesis 없음)에 쓴다. 용량 · 체크포인트 · 점검 기록은 없다.
  [[deprecated("AuditLog::open(audit.db, key, options) 를 쓴다")]] AuditLog(db::Database& db,
                                                                        std::vector<uint8_t> audit_key);
  ~AuditLog();
  AuditLog(const AuditLog&) = delete;
  AuditLog& operator=(const AuditLog&) = delete;

  // 남기지 못하면 false — 가득 찼는데(auditFull) 예약 영역 대상(로그인 · 라이브 시청 · 보안 · 감사 분류)이 아니거나
  // 예약 영역까지 다 찼다. 쓰기 실패(DB 오류)는 std::runtime_error.
  bool write(const AuditEvent& e);
  [[deprecated("write(AuditEvent) 를 쓴다")]] void write(const std::string& user_id, const std::string& username,
                                                       const std::string& action, const std::string& target,
                                                       const std::string& detail, const std::string& ip);
  // access.denied — 같은 사용자 · 대상은 60초에 한 행으로 묶는다(첫 거부는 바로, 나머지는 창이 끝날 때 횟수로).
  void denied(const std::string& user_id, const std::string& username, const std::string& ip,
              const std::string& target, const std::string& code);
  // 같은 key 의 행을 access.denied 와 같은 방식으로 60초에 한 행으로 묶는다 — 첫 행은 바로(detail.count=1), 창 안의
  // 나머지는 창이 끝날 때(tick · 다음 같은 key · 소멸) 한 행으로(detail.count · from_us · to_us). ev.detail 이 객체면
  // 그 필드를 그대로 두고 위 필드를 더한다. crypto.op_failed · auth.token_reuse 가 쓴다.
  void writeBundled(const std::string& key, const AuditEvent& ev);
  // 이전용(audit_migrate) — 한 쓰기 트랜잭션에서 rows 를 차례로(각자 ts_us 그대로) 잇고 끝에 last 를 지금 시각으로 쓰고
  // 이전 진행값 legacy_last_id 를 audit_meta 에 둔다(보관 정리가 지우지 않는 곳). 용량 거절은 건너뛴다(덮어쓰지도 버리지도
  // 않음). 실패하면 모두 되돌리고 던진다. on_row(i) 는 i 번째 행을 넣기 전에 부른다.
  void importRows(const std::vector<AuditImportRow>& rows, const AuditEvent& last, int64_t legacy_last_id,
                  const std::function<void(size_t)>& on_row = {});
  // 앞 이전들이 옮긴 마지막 옛 id(audit_meta). 없으면 0.
  int64_t legacyMigratedId();

  // 일반 영역이 가득 찼다 — 예약 영역 밖의 감사 대상 행위는 503 audit_full 로 거절한다.
  bool auditFull() const { return full_; }
  AuditCapacity capacity();
  // 단계(ok · warn · critical · full)가 바뀔 때 부른다(쓰기를 마친 스레드에서, 잠금 밖).
  void setCapacityListener(std::function<void(const AuditCapacity&)> fn);

  // name 은 sent_to 에 남는 이름(peer · syslog …). sink 가 nullptr 이면 뺀다.
  void setCheckpointSink(const std::string& name, std::shared_ptr<IAuditCheckpointSink> sink);
  // 지금 체크포인트를 만든다: audit.checkpoint 행을 쓰고 그 행까지의 체인 머리를 audit_checkpoints 에 두고 싱크로 보낸다.
  // 보내지 못한 곳은 audit.checkpoint(failed) 행으로 남긴다. 행을 쓰지 못하면 nullopt.
  std::optional<AuditCheckpoint> checkpoint();
  // 주기 작업 — 끝난 access.denied 묶음 기록 · 시간 체크포인트 · 보관 정리(1시간마다).
  void tick();
  // 보관 기간이 지났고 노드 밖으로 보낸 체크포인트까지인 앞쪽 행을 지우고(audit.purge) 지운 행 수를 돌려준다.
  int64_t purge();

  // 체인 검증 — {ok, empty, rows, first_seq, last_seq, first_bad_seq(없으면 null), anchor:{seq, ok, source}(없으면 null)}.
  // ok 는 체인(가운데 수정 · 삭제 · 삽입 · seq 빈틈)만, anchor 는 최신 외부 체크포인트(없으면 로컬)와의 대조
  // (끝부분 · 전체 삭제)다. 0 이면 범위 끝을 두지 않는다.
  nlohmann::json verify(int64_t from_seq = 0, int64_t to_seq = 0);
  bool verifyChain();
  // 자체시험(V8 audit 항목): audit.selftest 행을 하나 쓰고 → 그 행까지의 최근 체인(최대 1,000행, 옛 표는 전체)을 확인하고 →
  // 용량 단계를 본다(full 이면 실패). detail 에 요약 · 사유를 둔다.
  bool selfTest(std::string* detail);

  // 최근 것부터. 행은 {seq, node_id, epoch, ts_us, user_id, username, ip, action, target, result, reason, detail(JSON),
  // category, chain(hex)} 이다.
  nlohmann::json list(const AuditQuery& q);
  // 옛 API — 행은 {id, ts_us, user_id, username, action, target, detail, ip, chain(hex)}.
  [[deprecated("list(AuditQuery) 를 쓴다")]] nlohmann::json list(int64_t from_us, int64_t to_us,
                                                               const std::string& user, const std::string& action,
                                                               int limit);
  // 오래된 것부터 CSV(머리 줄 포함, RFC 4180 따옴표). rows 에 행 수를 둔다.
  std::string exportCsv(const AuditQuery& q, int64_t* rows);
  // 가장 최근 로컬 체크포인트
  std::optional<AuditCheckpoint> latestCheckpoint();

  // 정기 점검 기록(audit_inspections). id 를 만들어 넣은 행을 돌려준다.
  nlohmann::json addInspection(const std::string& inspector, int64_t from_us, int64_t to_us, const std::string& scope,
                               const std::string& result, const std::string& action);
  nlohmann::json inspections(int limit);

 private:
  struct Bundle {
    int64_t start_us = 0;
    int64_t suppressed = 0;
    AuditEvent ev;
  };
  AuditLog(std::vector<uint8_t> audit_key, AuditOptions options);
  int64_t now() const;
  // 체인 꼬리(마지막 행, 앞쪽을 모두 정리했으면 마지막 체크포인트)를 audit.db 에서 다시 읽는다 — 여러 프로세스(서버 · 로컬 명령)가
  // 같은 파일에 쓰므로 메모리 값은 캐시일 뿐이다. 쓰기 트랜잭션(BEGIN IMMEDIATE) 안에서 부른다.
  void loadTailLocked();
  // 부르는 쪽이 BEGIN IMMEDIATE 를 연 뒤 부른다(꼬리를 다시 읽고 잇는다).
  // ts_us 가 0 이면 지금 시각. imported 면 용량 거절을 건너뛴다(이전).
  bool insertLocked(const AuditEvent& e, const std::string& category, int64_t* seq, int64_t ts_us = 0,
                    bool imported = false);
  void refreshCapacityLocked();
  void afterWrite(bool level_changed, bool checkpoint_due);
  bool legacyWrite(const AuditEvent& e);
  void flushDenied(bool all);
  static nlohmann::json bundleDetail(const Bundle& b, int64_t count);
  nlohmann::json rowJson(const nlohmann::json& r) const;

  db::Database* legacy_ = nullptr;  // 옛 생성자일 때만
  sqlite3* db_ = nullptr;
  std::vector<uint8_t> key_;
  AuditOptions opt_;
  std::vector<uint8_t> genesis_;

  std::recursive_mutex mu_;  // db_ · 아래 상태
  int64_t last_seq_ = 0;
  std::vector<uint8_t> last_chain_;
  int64_t last_cp_seq_ = 0, last_cp_us_ = 0, last_purge_us_ = 0;
  AuditCapacity cap_;
  std::atomic<bool> full_{false};
  std::string notified_level_ = "ok";
  std::function<void(const AuditCapacity&)> cap_listener_;
  std::map<std::string, std::shared_ptr<IAuditCheckpointSink>> sinks_;

  std::mutex denied_mu_;
  std::map<std::string, Bundle> denied_;

  std::mutex stop_mu_;
  std::condition_variable stop_cv_;
  bool stop_ = false;
  std::thread worker_;
};

// ---- kcrypto 실패 감사(V4 — crypto.op_failed · crypto.keygen_failed) ----
// 서버가 kcrypto 를 부른 곳의 실패를 한 감사 로그로 모은다. 호출 지점마다 AuditLog 를 넘기지 않게 프로세스에 하나를 둔다 —
// 서버 조립이 붙이고, 감사 로그를 없애기 전에 nullptr 로 뗀다. 붙지 않았으면 로그(error)만 남긴다.
// 모듈이 ERROR 상태면 감사 행의 HMAC 체인도 계산할 수 없어 행을 남기지 못한다 — 그때는 critical 로그만 남는다.
void setCryptoFailureAudit(AuditLog* audit);
// rc 가 KC_OK(0) 가 아니면 crypto.op_failed{op, code} 를 남긴다(같은 op 는 60초 묶음 · 횟수). 받은 rc 를 그대로 돌려준다:
//   if (cryptoCheck("mac", kc_hmac_sha256(...)) != KC_OK) …
// op: encrypt · decrypt · sign · verify · mac · kdf · random · hash.
int cryptoCheck(const char* op, int rc);
// rc 가 0 이 아니면 crypto.keygen_failed{kind, code} 를 남긴다(묶지 않는다). kind: DEK · KEK · TLS · node · export ·
// media_ticket …
int keygenCheck(const char* kind, int rc);
// kc_rc 의 이름(KC_ERR_STATE …). 모르는 값은 "rc=<n>".
std::string kcRcName(int rc);

}  // namespace nvr::server::auth
