#pragma once
// 사용자 인증 · 세션(계약 5, PRD R8). 암호 연산은 kcrypto C API 로만 한다(먼저 kc_init).
// 로그인 판정 순서: IP 속도 제한 · 동시 해시 상한 → 비밀번호 → 계정 상태 → 관리 · 업무 단말 IP → 세션 수.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::auth {

class AuditLog;

struct Principal {
  std::string user_id, username, token_hash;
  std::vector<std::string> global;  // 모든 프로파일의 전역 권한 합
  std::vector<nvr::dto::RoleProfile> profiles;
  // 세션으로 얻었을 때만 채운다(principalFor 는 비워 둔다).
  std::string session_id;
  std::string session_kind;  // mgmt · work
  bool locked = false;       // 유휴 · 수동 잠금(REST 423)
  std::string lock_mode;     // 잠긴 세션의 방식: screen · operation
  bool must_change_password = false;  // 비밀번호를 바꾸기 전에는 정해진 요청만(REST 403)
};

// 보안 정책(settings.security_policy, GET/PUT /system/security-policy). JSON 키는 필드 이름과 같다.
struct SecurityPolicy {
  int mgmt_idle_s = 600;           // 관리 세션 유휴 잠금 60~600
  int work_idle_s = 600;           // 업무 세션 유휴 잠금 60~600
  std::string lock_mode = "screen";  // 업무 세션 잠금 방식 screen · operation(관리 세션은 언제나 screen)
  int absolute_s = 43200;          // 절대 시간 3600~43200
  int revalidate_s = 300;          // Media 주기 재검증 300~600
  bool mgmt_one_per_profile = true;  // 같은 관리 프로파일을 다른 계정이 동시에 쓰지 못한다
  // 계정당 세션 1(업무 프로파일 session_limit 2~4)과 두 번째 로그인 409. 끄면 프로파일의 session_limit 만 본다.
  bool single_session = false;
  // 관리자가 정한 비밀번호(POST /users · PUT /users 의 password)를 임시로 보고 전체 조합 규칙(ID 포함 금지 등)을 걸며
  // 첫 로그인 때 바꾸게 한다. 끄면 ID 포함 금지를 빼고 검사하고 강제 변경을 넣지 않는다. 초기화(password-reset)는 언제나 켠 것과 같다.
  bool admin_password_temporary = false;
  int password_max_age_days = 90;  // 지나면 로그인 응답 password_expired
  bool password_force_on_expiry = false;  // 켜면 만료된 비밀번호는 강제 변경과 같다
};
void to_json(nlohmann::json& j, const SecurityPolicy& p);
// 빠진 키는 base 의 값. 범위 밖 · 모르는 키 · 형식이 틀리면 std::invalid_argument(무엇이 틀렸는지).
SecurityPolicy policyFrom(const nlohmann::json& j, const SecurityPolicy& base);

// 관리 단말(settings.mgmt_terminals). kind: admin · readonly(감사자 단말).
struct MgmtTerminal {
  std::string ip, label, kind = "admin";
};
void to_json(nlohmann::json& j, const MgmtTerminal& t);
void from_json(const nlohmann::json& j, MgmtTerminal& t);

struct AuthOptions {
  uint32_t password_iterations = 600000;
  int lock_threshold = 5;
  int lock_minutes = 10;
  int login_rate_per_min = 10;  // IP 하나의 로그인 시도(해시 전에 센다). 루프백은 세지 않는다
  int hash_concurrency = 0;     // 동시 비밀번호 해시 상한. 0 이면 max(2, 코어 수 / 4)
  bool background = true;       // 1초마다 sweep() 을 부르는 스레드(시험은 끄고 직접 부른다)
  std::function<int64_t()> now_us;  // 시험용 가짜 시계. 없으면 nvr::nowUs
};

// 비밀번호 조합 규칙(PRD R8.5) — 어긴 규칙: length · upper · lower · digit · special · user_id · repeat · sequence.
// username 이 비면 ID 포함 규칙은 보지 않는다. 재사용(reuse)은 AuthService 가 이력으로 본다.
std::vector<std::string> passwordPolicy(std::string_view pw, std::string_view username);

// 단일 호스트 IP 를 정규형(IPv4 점 표기 · IPv6 RFC 5952 소문자 압축, IPv4 대응 IPv6 는 IPv4)으로. CIDR · 범위 ·
// 와일드카드 · 0.0.0.0 · :: · any 는 error 에 single_host_only, 주소가 아니면 bad_request 를 두고 nullopt.
std::optional<std::string> normalizeSingleHost(std::string_view ip, std::string* error = nullptr);

enum class Touch { None, Activity };  // Activity 일 때만 유휴 시간(last_activity_us)을 새로 센다
enum class SessionState { active, locked, ended };

struct LoginAttempt {
  std::string user, password, ip;
  bool force = false;
};

struct LoginResult {
  std::string token;  // 성공하면 비지 않는다
  Principal principal;
  // 실패 코드: invalid_credentials · account_locked · account_disabled · mgmt_ip_not_registered · ip_not_allowed ·
  // session_exists · rate_limited. details 는 오류 코드 표의 필드(remaining · locked_until_us · since_us/ip ·
  // retry_after_s).
  std::string error;
  nlohmann::json details;
  bool password_expired = false;
  std::vector<std::string> replaced;  // force 로 끊은 세션 id
  explicit operator bool() const { return !token.empty(); }
};

// 잠금 해제 · 비밀번호 변경 결과. error: invalid_credentials{remaining} · account_locked{locked_until_us} ·
// weak_password{violations} · rate_limited{retry_after_s}
struct AuthCheck {
  std::string error;
  nlohmann::json details;
  explicit operator bool() const { return error.empty(); }
};

class AuthService {
 public:
  AuthService(db::Database& db, AuthOptions opts);
  ~AuthService();
  AuthService(const AuthService&) = delete;
  AuthService& operator=(const AuthService&) = delete;

  // 남기면 계정 잠금(auth.lockout) · 유휴 잠금(session.lock) · 시간 만료(session.timeout)를 감사에 쓴다.
  void setAudit(AuditLog* audit);
  AuditLog* audit() const { return audit_.load(); }

  LoginResult login(const LoginAttempt& a);
  // 옛 API — force 없이 login(LoginAttempt) 를 부른다. 실패하면 error_code 에 LoginResult::error 를 둔다.
  std::optional<std::pair<std::string, Principal>> login(const std::string& user, const std::string& password,
                                                         const std::string& ip, std::string* error_code);
  // 없거나 끝난 세션(절대 시간 · 잠긴 관리 세션의 유휴 · 사용자 없음 · 비활성)은 nullopt. 잠긴 세션도 Principal 을
  // 돌려준다(locked=true) — 막는 것은 호출자(REST 라우트 가드 · Media)다. Touch::Activity 는 잠기지 않은 세션의 유휴를 다시 센다.
  std::optional<Principal> validate(const std::string& token, Touch touch = Touch::None);
  // validate 와 같되 토큰 대신 tokenHash(token) 로 — Media 주기 재검증이 원본 토큰을 쥐고 있지 않게(PRD R8.8).
  std::optional<Principal> validateHash(const std::string& token_hash, Touch touch = Touch::None);
  void logout(const std::string& token);
  // 세션을 잠근다(수동). 없는 세션이면 false.
  bool lock(const std::string& token);
  // 같은 사용자의 비밀번호로 잠금을 푼다. 실패는 로그인과 같은 계수에 센다(잠기면 그 계정의 세션을 모두 끊는다).
  AuthCheck unlock(const std::string& token, const std::string& password);
  // 옛 비밀번호 확인 실패는 로그인과 같은 계수에 센다. 성공하면 except_session 을 뺀 그 계정의 세션을 끊는다.
  AuthCheck changePassword(const std::string& user_id, const std::string& old_pw, const std::string& new_pw,
                           const std::string& except_session = {});
  // 옛 API — changePassword 결과의 error 를 error_code 에 둔다.
  bool changePassword(const std::string& user_id, const std::string& old_pw, const std::string& new_pw,
                      std::string* error_code);
  // 조합 규칙 + 최근 3개 재사용(reuse). username 이 비면 ID 포함 규칙을 보지 않는다.
  std::vector<std::string> passwordViolations(const std::string& user_id, const std::string& username,
                                              const std::string& pw);
  // 비밀번호를 바꾸고 이력에 남긴다(검사는 하지 않는다).
  void setPassword(const std::string& user_id, const std::string& pw, bool must_change);
  // users 가 비었을 때만 admin(role-sysadmin) 을 만든다. 비밀번호가 조합 규칙을 어기면 std::invalid_argument.
  void bootstrapAdmin(const std::string& password);
  // "pbkdf2-sha256$<iter>$<b64 salt16>$<b64 hash32>"
  std::string hashPassword(const std::string& pw);
  bool verifyPassword(const std::string& pw, const std::string& stored);

  // 계정 잠금(user_lockout)을 푼다.
  void unlockAccount(const std::string& user_id);
  // 잠겼으면 풀리는 시각(us), 아니면 0
  int64_t lockedUntil(const std::string& user_id);

  SecurityPolicy policy();
  void setPolicy(const SecurityPolicy& p);

  // 관리 단말 목록. set 은 항목마다 normalizeSingleHost 로 고치고 겹친 IP 를 하나로 합친다(틀리면 std::invalid_argument,
  // what() 은 single_host_only 또는 bad_request). add · remove 는 error 코드를 돌려준다("" 이면 됨) — 로컬 복구 명령용.
  std::vector<MgmtTerminal> mgmtTerminals();
  void setMgmtTerminals(const std::vector<MgmtTerminal>& list);
  std::string addMgmtTerminal(const std::string& ip, const std::string& label, const std::string& kind = "admin");
  std::string removeMgmtTerminal(const std::string& ip);
  // 이 목록이 그 사용자의 그 IP 로그인을 받는가(감사자는 readonly 도)
  static bool mgmtTerminalAllows(const std::vector<MgmtTerminal>& list, const std::string& ip, bool audit_only);

  // 권한 회수(PRD R8.8). 권한 쓰기 라우트는 쓰기와 같은 트랜잭션에서 bumpPermEpoch 를 부르고, 커밋 뒤
  // notifyPrincipalChanged 로 영향받는 사용자를 알린다. 구독은 id 를 돌려주고, 구독자는 사라지기 전에 unsubscribe 한다.
  int64_t permEpoch();
  int64_t bumpPermEpoch();
  int subscribePrincipalChanged(std::function<void(const std::vector<std::string>&)> fn);
  void notifyPrincipalChanged(const std::vector<std::string>& user_ids);
  // 세션이 잠기거나 · 풀리거나(active) · 끝날 때(ended). 부르는 스레드는 요청 스레드 또는 sweep 스레드다.
  int subscribeSessionState(std::function<void(const std::string& session_id, const std::string& user_id, SessionState)> fn);
  void unsubscribe(int id);

  // 모든 세션의 유휴 잠금 · 만료를 지금 시각으로 판정한다(background 스레드가 1초마다 부른다).
  void sweep();
  // 세션이 있는 사용자 id
  std::vector<std::string> activeUsers();
  // 세션 하나를 끝낸다(reason: logout · revoked · replaced · lockout · password_changed …).
  void endSession(const std::string& session_id, const std::string& reason);

  // 계약 밖 도우미 — DB 에 두는 세션 키 hex(SHA-256(token)), 사용자의 Principal(토큰 없이)
  static std::string tokenHash(const std::string& token);
  std::optional<Principal> principalFor(const std::string& user_id);
  // 사용자의 세션을 모두 끝낸다(삭제 · 비활성화 때). except_session 은 남긴다.
  void dropSessions(const std::string& user_id, const std::string& except_session = {});

 private:
  struct Bucket {
    double tokens = 0;
    int64_t at_us = 0;
  };
  // DB 잠금을 놓은 뒤에 할 일(구독자 알림 · 감사). 구독자가 자기 잠금을 쥐고 AuthService 를 부르는 스레드와 서로
  // 기다리지 않게 알림은 잠금 밖에서 한다.
  using After = std::vector<std::function<void()>>;
  void run(After& after);
  int64_t now() const;
  bool takeRateToken(const std::string& ip, int* retry_after_s);
  bool tryHash();
  void releaseHash();
  // 실패를 세고 잠겼으면 풀리는 시각을 돌려준다(잠긴 계정의 세션을 모두 끊는다). remaining 은 잠금까지 남은 횟수.
  int64_t countFailure(const std::string& user_id, const std::string& username, const std::string& ip, int* remaining,
                       After& after);
  const std::string& dummyHash();
  // 세션 행(kSessionSelect)을 지금 시각으로 판정한다 — 유휴 잠금 · 만료 처리, 살아 있으면 Principal. seen 이면
  // last_seen_us 를 새로 쓴다. db 잠금을 쥐고 부른다.
  std::optional<Principal> evaluate(const nlohmann::json& row, const SecurityPolicy& pol, int64_t now, Touch touch,
                                    bool seen, After& after);
  void endLocked(const std::string& session_id, const std::string& user_id, After& after);
  void emit(const std::string& session_id, const std::string& user_id, SessionState s);
  void auditSystem(const std::string& action, const std::string& user_id, const std::string& username,
                   const std::string& ip, const std::string& target, const std::string& reason,
                   const nlohmann::json& detail = nullptr);

  db::Database& db_;
  AuthOptions opts_;
  std::atomic<AuditLog*> audit_{nullptr};

  std::mutex rate_mu_;
  std::map<std::string, Bucket> buckets_;
  // 없는 계정 이름의 (실패 수, 잠금 끝) — 남은 횟수 · 잠금이 계정 존재를 드러내지 않게
  std::map<std::string, std::pair<int, int64_t>> unknown_failures_;
  std::mutex hash_mu_;
  int hashing_ = 0, hash_max_ = 2;
  std::once_flag dummy_once_;
  std::string dummy_;

  std::mutex subs_mu_;
  int next_sub_ = 1;
  std::map<int, std::function<void(const std::vector<std::string>&)>> principal_subs_;
  std::map<int, std::function<void(const std::string&, const std::string&, SessionState)>> session_subs_;

  std::mutex stop_mu_;
  std::condition_variable stop_cv_;
  bool stop_ = false;
  std::thread worker_;
};

}  // namespace nvr::server::auth
