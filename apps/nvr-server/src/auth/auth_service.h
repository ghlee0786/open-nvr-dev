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

#include <initializer_list>

#include <kcrypto/secret_bytes.hpp>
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
  int64_t absolute_until_us = 0;  // 세션 절대 만료 시각(µs)
  bool must_change_password = false;  // 비밀번호를 바꾸기 전에는 정해진 요청만(REST 403)
  bool must_rename = false;  // 인증 구성에서 금지 이름 계정 — 이름을 바꾸기 전에는 정해진 요청만(REST 403 rename_required)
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
  std::vector<std::string> reserved_names;  // 설정 account.reserved_names — 기본 금지 이름에 더한다
  bool certified = false;  // product.profile=certified — 금지 이름 계정에 must_rename 가드를 건다
};

// 계정 이름 규칙(34장 3.4.1 ④): 3~32자 · [A-Za-z0-9._-] 만, 금지 이름(대소문자 무시 — 기본 목록 + extra)이 아니다.
// 어긴 규칙의 오류 코드(bad_request · reserved_username), 지키면 "".
std::string usernameViolation(std::string_view name, const std::vector<std::string>& extra_reserved = {});
bool isReservedUsername(std::string_view name, const std::vector<std::string>& extra_reserved = {});

// 요청 본문의 비밀번호(34장 2.5.1 ③). raw(JSON 본문)를 파싱해 keys 의 문자열 값을 잠금 메모리(SecretBytes)로 옮기고,
// 파싱된 값과 원본 버퍼 raw 를 kc_secure_zero 로 지운다(키는 rest 에서 뺀다). 파싱 실패여도 raw 는 지우고 예외를 다시 던진다.
// 빈 본문은 빈 객체다. 파서가 자라며 놓아 준 중간 버퍼는 지우지 못한다(표준 할당자의 한계).
struct BodySecrets {
  nlohmann::json rest;
  std::map<std::string, kcrypto::SecretBytes> secrets;
  // 없거나 문자열이 아니었으면 ""
  std::string_view view(const std::string& key) const;
  bool has(const std::string& key) const { return secrets.count(key) > 0; }
};
BodySecrets takeSecrets(std::string& raw, std::initializer_list<std::string_view> keys);

// 계정 잠금 통보(auth.lockout 과 함께) — admin 은 잠긴 계정이 관리 권한을 가졌는가.
struct AccountLocked {
  std::string user_id, username, ip;
  int64_t ts_us = 0, locked_until_us = 0;
  bool admin = false;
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
  std::string user;
  std::string_view password;  // 호출자의 버퍼(SecretBytes 등)를 본다 — login 이 끝날 때까지 살아 있어야 한다
  std::string ip;
  bool force = false;
};

struct LoginResult {
  std::string token;  // 성공하면 비지 않는다
  Principal principal;
  // 실패 코드: invalid_credentials · account_locked · account_disabled · mgmt_ip_not_registered · ip_not_allowed ·
  // session_exists · rate_limited. details 는 내부 판정 값(remaining · locked_until_us · since_us/ip · retry_after_s).
  // REST 는 rate_limited · session_exists 밖의 실패를 401 login_failed 하나로 돌려준다(isPreAuthFailure, 34장 2.5.2).
  std::string error;
  nlohmann::json details;
  // 감사 auth.login 의 사유(진짜 사유). 없는 계정은 unknown_user, 그 밖은 비어 있다(오류 코드에서 정한다).
  std::string reason;
  bool password_expired = false;
  std::vector<std::string> replaced;  // force 로 끊은 세션 id
  std::string resume_secret;          // 세션 재개용(R7.7 — 서버는 해시만 둔다)
  explicit operator bool() const { return !token.empty(); }
};

// 잠금 해제 · 비밀번호 변경 결과. error: invalid_credentials{remaining} · account_locked{locked_until_us} ·
// weak_password{violations} · rate_limited{retry_after_s}
// 로그인 전 단계의 실패(사유를 드러내지 않고 login_failed 로 돌려줄 것)인가 — rate_limited · session_exists 가 아니다.
bool isPreAuthFailure(const std::string& error);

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
  // 세션 재개(R7.7): 같은 세션을 이어 새 토큰 · 새 resume_secret. 실패 코드 session_unknown · session_revoked ·
  // rate_limited. 잠긴 세션은 잠긴 채, 세션 수에 다시 세지 않고, 유휴는 재개 시각부터.
  LoginResult resume(const std::string& token, std::string_view resume_secret, const std::string& ip);
  // 옛 API — force 없이 login(LoginAttempt) 를 부른다. 실패하면 error_code 에 LoginResult::error 를 둔다.
  std::optional<std::pair<std::string, Principal>> login(const std::string& user, const std::string& password,
                                                         const std::string& ip, std::string* error_code);
  // 없거나 끝난 세션(절대 시간 · 잠긴 관리 세션의 유휴 · 사용자 없음 · 비활성)은 nullopt. 잠긴 세션도 Principal 을
  // 돌려준다(locked=true) — 막는 것은 호출자(REST 라우트 가드 · Media)다. Touch::Activity 는 잠기지 않은 세션의 유휴를 다시 센다.
  std::optional<Principal> validate(const std::string& token, Touch touch = Touch::None);
  // validate 와 같되 토큰 대신 tokenHash(token) 로 — Media 주기 재검증이 원본 토큰을 쥐고 있지 않게(PRD R8.8).
  std::optional<Principal> validateHash(const std::string& token_hash, Touch touch = Touch::None);
  // validate 와 같되 세션 id 로 — 미디어 티켓의 sid(PRD R19.6).
  std::optional<Principal> validateSession(const std::string& session_id);
  void logout(const std::string& token);
  // 세션을 잠근다(수동). 없는 세션이면 false.
  bool lock(const std::string& token);
  // 같은 사용자의 비밀번호로 잠금을 푼다. 실패는 로그인과 같은 계수에 센다(잠기면 그 계정의 세션을 모두 끊는다).
  AuthCheck unlock(const std::string& token, std::string_view password);
  // 옛 비밀번호 확인 실패는 로그인과 같은 계수에 센다. 성공하면 except_session 을 뺀 그 계정의 세션을 끊는다.
  AuthCheck changePassword(const std::string& user_id, std::string_view old_pw, std::string_view new_pw,
                           const std::string& except_session = {});
  // 옛 API — changePassword 결과의 error 를 error_code 에 둔다.
  bool changePassword(const std::string& user_id, std::string_view old_pw, std::string_view new_pw,
                      std::string* error_code);
  // 조합 규칙 + 최근 3개 재사용(reuse). username 이 비면 ID 포함 규칙을 보지 않는다.
  std::vector<std::string> passwordViolations(const std::string& user_id, const std::string& username,
                                              std::string_view pw);
  // 비밀번호를 바꾸고 이력에 남긴다(검사는 하지 않는다).
  void setPassword(const std::string& user_id, std::string_view pw, bool must_change);
  // users 가 비었을 때만 첫 관리자(role-sysadmin)를 username 으로 만든다(설정 bootstrap.admin_username). 이름이 계정
  // 이름 규칙(usernameViolation)을 어기거나 비밀번호가 조합 규칙을 어기면 std::invalid_argument. must_change 면 첫 로그인 때
  // 비밀번호를 바꿔야 한다(설정 bootstrap.admin_must_change).
  void bootstrapAdmin(const std::string& username, std::string_view password, bool must_change = false);
  // 옛 API — 프로세스 안 시험의 고정 이름 admin. 이름 규칙을 보지 않는다(서버 시작 경로는 쓰지 않는다).
  void bootstrapAdmin(std::string_view password);
  // 이 서버 설정의 계정 이름 규칙(usernameViolation + AuthOptions::reserved_names)
  std::string usernameViolation(std::string_view name) const;
  // 금지 이름을 쓰는 계정(옛 고정 admin 등)마다 경고 로그 · 감사 account.reserved_name_in_use 를 남기고 그 이름들을
  // 돌려준다(서버 시작 때 한 번).
  std::vector<std::string> reportReservedNames();
  // "pbkdf2-sha256$<iter>$<b64 salt16>$<b64 hash32>"
  std::string hashPassword(std::string_view pw);
  bool verifyPassword(std::string_view pw, const std::string& stored);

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
  // 계정이 잠길 때(auth.lockout 을 남긴 뒤, 잠금 밖에서). SSE security_alert 가 구독한다.
  int subscribeAccountLocked(std::function<void(const AccountLocked&)> fn);
  void unsubscribe(int id);

  // 재사용 시도(34장 2.4.1 ④) — 살아 있는 세션이 아닌 토큰으로 온 요청. tokenRejectReason 은 이 노드가 끝낸 세션이면
  // revoked(로그아웃 · 폐기 · 교체 · 잠금 · 비활성) · expired(절대 시간 · 유휴), 모르면 unknown(재시작 전에 끝난 세션 포함).
  // auditTokenReuse 는 그 사유로 감사 auth.token_reuse{target·detail.token_hash = 해시 앞 8자, ip, reason} 를 남긴다 —
  // 같은 IP · 토큰은 60초에 한 행으로 묶는다(첫 시도는 바로, 나머지는 창이 끝날 때 횟수로 — access.denied 와 같은 방식).
  // REST(ApiServer · SSE) 와 Media HELLO 가 401 을 낼 때 부른다. 빈 토큰(토큰 없음)은 부르지 않는다.
  std::string tokenRejectReason(const std::string& token_hash);
  void auditTokenReuse(const std::string& token_hash, const std::string& ip);

  // 모든 세션의 유휴 잠금 · 만료를 지금 시각으로 판정하고 끝난 재사용 묶음을 감사에 쓴다(background 스레드가 1초마다 부른다).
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
  // why: 재사용 판정용 끝난 사유(revoked · expired)
  void endLocked(const std::string& session_id, const std::string& user_id, After& after, const char* why = "revoked");
  void flushTokenReuse(bool all);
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
  std::map<int, std::function<void(const AccountLocked&)>> locked_subs_;

  // 끝난 세션의 token_hash → (revoked · expired, 끝난 시각). 재시작하면 비어 unknown 이 된다.
  struct ReuseBundle {
    int64_t start_us = 0;
    int suppressed = 0;
    std::string reason;
  };
  std::mutex reuse_mu_;
  std::map<std::string, std::pair<std::string, int64_t>> ended_;
  std::map<std::string, ReuseBundle> reuse_;  // key = ip \x1f token_hash
  // 모르는 토큰(unknown)의 IP 당 60초 창 — 토큰을 바꿔 가며 보내 감사 행을 요청마다 늘리지 못하게 한다.
  struct UnknownWindow {
    int64_t start_us = 0;
    int rows = 0;        // 이 창에서 만든 행
    int suppressed = 0;  // 상한을 넘겨 행을 만들지 않은 요청
  };
  std::map<std::string, UnknownWindow> unknown_ips_;

  std::mutex stop_mu_;
  std::condition_variable stop_cv_;
  bool stop_ = false;
  std::thread worker_;
};

}  // namespace nvr::server::auth
