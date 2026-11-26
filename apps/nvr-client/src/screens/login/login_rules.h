#pragma once
// 로그인 · 잠금(S0)의 규칙 — 화면 위젯과 따로 두어 시험한다.
//   실패 판정 · 안내 문장 · 최근 서버(client.ini) · 기억한 이중화 노드(nodes.json) · 유휴 잠금 덮어쓰기 · Caps Lock.
#include <optional>

#include <QList>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::login {

// 계정 잠금까지 허용하는 실패 횟수(서버 기본 정책 lock_threshold 5)
constexpr int kMaxAttempts = 5;

struct LoginFailure {
  // BadCredentials = 비밀번호 틀림(S0-03) · Locked = 계정 잠김(S0-03) · Fingerprint = 서버 인증서 지문 경고
  // · Unreachable = 모든 노드에 연결할 수 없음(S0-01 — 재시도 타이머, 오프라인 모드 없음)
  // · Expired = 서버 인증서 만료 · 아직 유효하지 않음(결정 M — 무시 · 새로 고정 불가)
  enum class Kind { None, BadCredentials, Locked, Fingerprint, Expired, Unreachable, Other, LoginFailed };
  Kind kind = Kind::None;
  int remaining = -1;          // 잠기기까지 남은 횟수(서버가 주지 않으면 -1)
  qint64 locked_until_us = 0;  // 잠김이 풀리는 시각(UTC μs, 모르면 0)
  QString message;             // 서버 · 연결 오류 문장
  qint64 retry_at_us = 0;      // Unreachable — 다시 로그인할 시각(0 이면 화면이 지금 + kRetryS 로 정한다)
};

// 모든 노드에 연결할 수 없을 때 다시 로그인하기까지(초)
inline constexpr int kRetryS = 10;

// 서버 오류 코드 · HTTP 상태 · 응답 본문(details.remaining · details.locked_until_us)으로 가른다.
//   HTTP 응답 없이 network · timeout 이면 Unreachable(모든 노드를 돌고도 응답이 없었다).
//   login_failed → LoginFailed(V2 — 로그인 전 실패 한 문구), invalid_credentials · bad_credentials · 401 → BadCredentials,
//   account_locked · 423 → Locked,
//   tls_expired → Expired, tls_mismatch · tls_untrusted → Fingerprint, 그 밖 → Other. body 는 없어도 된다(그때는 횟수 · 시각을 모른다).
LoginFailure classifyFailure(int http_status, const QString& code, const QString& message,
                             const nlohmann::json& body = nullptr);
// "✕ 비밀번호가 맞지 않습니다 (3/5)" — remaining 을 모르면 횟수를 빼고 쓴다.
QString badCredentialsText(int remaining);
// V2 · R8.7: 로그인 전 실패(401 login_failed)는 사유를 가리지 않는 한 문구 — 계정 유무 · 비밀번호 · 잠김을 드러내지 않는다
QString loginFailedText();
// 남은 시간 "9:12"(분:초, 1시간 넘으면 "1:05:00"). 지났으면 "0:00".
QString remainingText(qint64 until_us, qint64 now_us);

// ---- 비밀번호 조합 규칙(PRD R8.5 — 서버 passwordPolicy 와 같은 판정 · 같은 코드) ----
//   length(9–64자) · upper · lower · digit · special(공백 뺀 인쇄 가능 기호) · user_id(ID 3자 이상이 들어 있음)
//   · repeat(같은 글자 3번 연속) · sequence(영문 · 숫자 오름 · 내림 3자, 키보드 가로 줄 3자). reuse(직전 3개)는 서버만 안다.
QStringList passwordViolations(const QString& password, const QString& username);
// S0-05 규칙 줄의 글(기호 없이) — 서버 violations 코드도 같은 글로 보인다.
//   length 는 캔버스 글 "9자 이상", 64자를 넘었을 때만 "too_long" 글 "64자 이하" 로 바꿔 보인다.
QString violationText(const QString& code);
// S0-05 사용자 줄의 이유(사용자 ID 뒤 " · " 다음 글).
//   temporary(임시 비밀번호 — 서버 must_change_password 이고 만료는 아님) → "임시 비밀번호 · 바꿔야 들어갈 수 있습니다"
//   그 밖(90일 만료) → changed_us(마지막 변경 시각 UTC μs, 모르면 0)가 있으면 캔버스 글 "마지막 변경 94일 전",
//   모르면 "마지막 변경 90일 넘음".
QString changeNote(bool temporary, qint64 changed_us, qint64 now_us);
// 서버 오류 본문 details.violations(없으면 빈 목록)
QStringList violationsOf(const nlohmann::json& body);

// 최근 서버 — client.ini 'login/recent_servers'(한 항목 = 쉼표로 이은 이중화 주소). 앞이 최근, 최대 kMaxRecent.
constexpr int kMaxRecent = 5;
QStringList recentServers();
void rememberServers(const QStringList& servers);

// 지난 로그인 응답의 cluster.nodes(appDataDir()/nodes.json — net::SessionManager 가 쓴다)
struct KnownNode {
  QString id, url, role;
};
QList<KnownNode> knownNodes();

// 이 관제석의 유휴 잠금 덮어쓰기 — client.ini 'lock/idle_minutes'(0 = 안 함). 값이 없으면 nullopt(서버 정책을 따른다).
std::optional<int> idleLockMinutesOverride();

// Caps Lock 이 켜졌는가. 이 플랫폼에서 물어볼 수 없으면 nullopt(그때는 입력한 글자로 짐작한다).
std::optional<bool> capsLockState();

}  // namespace nvr::client::screens::login
