#pragma once
// 로그인 화면(S0)의 규칙 — 화면 위젯과 따로 두어 시험한다.
//   로그인 실패 판정 · 비밀번호 규칙 · 최근 서버(client.ini) · 기억한 이중화 노드(nodes.json) · 잠금 설정 · Caps Lock.
#include <optional>

#include <QList>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::login {

// 계정 잠금까지 허용하는 실패 횟수(서버 정책 5회 · 10분)
constexpr int kMaxAttempts = 5;

struct LoginFailure {
  enum class Kind { None, BadCredentials, Locked, Other };
  Kind kind = Kind::None;
  int remaining = -1;          // 잠기기까지 남은 횟수(서버가 주지 않으면 -1)
  qint64 locked_until_us = 0;  // 잠김이 풀리는 시각(UTC μs, 모르면 0)
  QString message;             // 서버 · 연결 오류 문장(Other)
};

// 401 {code:"bad_credentials", remaining} · 423 {locked_until} — 필드는 error 객체 안이나 본문 맨 위 어느 쪽이든 읽는다.
// locked_until 은 UTC μs 수 또는 ISO 8601 글자. 그 밖의 실패는 Other(message).
LoginFailure classifyLoginFailure(int http_status, const nlohmann::json& body, const QString& message = {});
// "✕ 비밀번호가 맞지 않습니다 (3/5)" — remaining 을 모르면 횟수를 빼고 쓴다.
QString badCredentialsText(int remaining);
// 남은 시간 "9:12"(분:초, 1시간 넘으면 "1:05:00"). 지났으면 "0:00".
QString remainingText(qint64 until_us, qint64 now_us);

// 새 비밀번호 규칙(서버 규칙과 같다): 9자 이상 · 영문 · 숫자 · 특수 문자 3종 모두 · 두 칸이 같음
struct PasswordRules {
  bool length = false;
  bool kinds = false;
  bool match = false;
  bool all() const { return length && kinds && match; }
};
PasswordRules checkPasswordRules(const QString& password, const QString& confirm);

// 최근 서버 — client.ini 'login/recent_servers'(한 항목 = 쉼표로 이은 이중화 주소). 앞이 최근, 최대 kMaxRecent.
constexpr int kMaxRecent = 5;
QStringList recentServers();
void rememberServers(const QStringList& servers);

// 지난 로그인 응답의 cluster.nodes(appDataDir()/nodes.json — net::SessionManager 가 쓴다)
struct KnownNode {
  QString id, url, role;
};
QList<KnownNode> knownNodes();

// 잠금 방식 · 유휴 시간 — client.ini 'lock/mode'(screen | console, 기본 screen) · 'lock/idle_minutes'(기본 30, 0 = 안 함)
enum class LockMode { Screen, Console };
LockMode lockMode();
int idleLockMinutes();

// Caps Lock 이 켜졌는가. 이 플랫폼에서 물어볼 수 없으면 nullopt(그때는 입력한 글자로 짐작한다).
std::optional<bool> capsLockState();

// 로그인 대화 상자가 받은 비밀번호를 비밀번호 변경 단계로 넘기는 자리(메모리에만, 꺼내면 지운다).
// 서버의 변경 요청이 현재 비밀번호를 함께 받기 때문이다.
void stashLoginPassword(const QString& password);
QString takeLoginPassword();

}  // namespace nvr::client::screens::login
