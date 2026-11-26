#pragma once
// 이벤트 규칙 동작 webhook 실행(S19 E2 · PRD R12.2 `/event-rules` · R15). 규칙 엔진 작업 스레드는 넣기만 하고(push),
// 보내기는 이 큐의 작업 스레드들이 한다 — 느린 수신처가 규칙 평가를 막지 않게. 수신처(host)마다 동시 1건이고, 재시도는
// 「다음 시각」 을 단 채 큐에 되넣는다(작업 스레드는 기다리며 자지 않는다) — 응답 없는 수신처 하나가 묶는 것은 작업 스레드
// 하나뿐이다(리뷰2 10f3 M1). 수신처가 연달아 일시 실패하면 한동안 바로 실패(host_blocked)하고, 큐가 차 버린 것도 감사한다.
// 보낼 때마다: https 만 · 대상 호스트가 허용 목록(settings.webhook_allow, system.config)에 있어야 · 이름을 여기서 한 번 풀어
// 나온 주소를 모두 검사하고(루프백 · 링크로컬 · 클라우드 메타데이터 · 사설 · CGNAT · 멀티캐스트 거부) 그 주소로만 붙는다
// (DNS 재바인딩) · 리다이렉트는 따르지 않는다 · 연결 · 읽기 시간 상한 · 보내는 본문 · 받는 응답 크기 상한.
// 토큰은 규칙 저장 때 CK 로 봉인한 것(AAD "nvr-webhook/1/<rule_id>")을 보낼 때만 열어 Authorization: Bearer 로 싣는다.
// 결과는 감사 event_rule.webhook{rule, event_id, host, ok, status?, reason?, attempts}.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "common/common/interfaces.h"
#include "db/database.h"

namespace nvr::server::api {

// 허용 목록 settings.webhook_allow {"hosts":[호스트…]} — 호스트 이름(소문자) 또는 IP 리터럴, 정확히 같아야 한다.
// 비어 있으면(기본) 모든 webhook 을 보내지 않는다.
std::vector<std::string> loadWebhookAllow(db::Database& db);
void saveWebhookAllow(db::Database& db, const std::vector<std::string>& hosts);
// PUT 본문 검사(64개까지 · 253바이트까지 · 이름 글자 [a-z0-9.-] 또는 IP). 틀리면 std::invalid_argument
std::vector<std::string> parseWebhookAllow(const nlohmann::json& j);

// 늘 거부하는 주소면 까닭(IPv4 대응 IPv6 는 IPv4 로 본다). ip 가 주소가 아니면 "주소가 아니다".
std::optional<std::string> webhookAddressReason(const std::string& ip);

// 봉인 AAD
std::string webhookTokenAad(const std::string& rule_id);

struct WebhookJob {
  std::string rule_id, rule_name, event_id;
  std::string url;
  int retries = 0;
  std::string token_enc;  // base64(봉인 토큰). 비면 Authorization 없이
  std::string body;       // 보낼 JSON
};

struct WebhookOutcome {
  bool ok = false;
  int status = 0;      // 받은 HTTP 상태(못 받았으면 0)
  std::string reason;  // 실패 까닭: not_https · not_allowed · address_rejected · resolve_failed · too_large ·
                       // secret_unavailable · redirect · timeout · unreachable · tls · status · no_reply ·
                       // reply_too_large · host_blocked(수신처 차단 중) · queue_full(큐가 차 버림)
  int attempts = 0;    // 실제로 요청을 보낸(연결을 시도한) 횟수
};

class WebhookSender {
 public:
  struct Options {
    int connect_ms = 3000;
    int read_ms = 5000;           // 읽기 · 쓰기 각각
    size_t max_body = 64 * 1024;  // 보내는 본문 상한(넘으면 too_large, 보내지 않음)
    size_t max_reply = 64 * 1024; // 받는 응답 본문 상한
    int retry_base_ms = 1000;     // 재시도 간격 = base × 2^n, 30초까지
    size_t cap = 256;             // 큐 상한(차면 가장 오래된 것을 버리고 센다 · 감사 queue_full)
    int workers = 4;              // 작업 스레드 수(수신처마다 동시 1건)
    int breaker_fails = 3;        // 수신처별 연속 일시 실패가 이만큼이면
    int breaker_ms = 60'000;      // 이동안 그 수신처로는 보내지 않고 바로 실패(host_blocked)
    int resolve_ms = 3000;        // 이름 풀기 상한(넘으면 resolve_failed)
    int max_resolving = 8;        // 살아 있는 풀기 스레드 상한 — 넘으면 띄우지 않고 바로 resolve_failed(이름 서버가 멈춰도 안 쌓임)
    // 이름 → IP 글자 목록(기본 asio · getaddrinfo). 시험이 멈춘 이름 서버를 흉내 내려고 바꾼다.
    std::function<std::vector<std::string>(const std::string& host)> resolver;
    // 주소 판정(기본 webhookAddressReason). 시험이 루프백 시험 서버를 쓰려고 바꾼다.
    std::function<std::optional<std::string>(const std::string& ip)> check_address;
    // 비우면 시스템 신뢰 저장소. 시험은 시험 CA PEM 을 준다.
    std::string ca_pem;
  };

  WebhookSender(db::Database& db, ISecretBox* secrets, auth::AuditLog* audit, Options opts);
  ~WebhookSender();  // stop()
  WebhookSender(const WebhookSender&) = delete;
  WebhookSender& operator=(const WebhookSender&) = delete;

  // 곧바로 돌아온다. 멈췄으면 false.
  bool push(WebhookJob job);
  void stop();  // 남은 것을 버리고(재시도 대기도 깨운다) 합류. 여러 번 불러도 된다
  uint64_t dropped() const { return dropped_; }
  int resolving() const { return *resolving_; }  // 살아 있는 이름 풀기 스레드 수(진단 · 시험)
  void waitIdle();  // 큐(재시도 대기 포함)가 비고 보내는 중인 것이 없을 때까지(시험)

  // 한 건을 재시도까지 이 스레드에서 끝까지 보낸다(시험 · 진단 — 큐 · 수신처 차단은 거치지 않는다). 감사는 쓰지 않는다.
  WebhookOutcome deliver(const WebhookJob& job);

 private:
  using Clock = std::chrono::steady_clock;
  struct Pending {
    WebhookJob job;
    std::string host;
    int tries = 0;  // 지금까지 시도한 차례
    int sent = 0;   // 실제로 요청을 보낸 횟수
    Clock::time_point due;
  };
  struct HostState {
    int fails = 0;  // 연속 일시 실패
    Clock::time_point blocked_until;
  };
  WebhookOutcome attempt(const WebhookJob& job, const std::string& token);
  WebhookOutcome once(const WebhookJob& job);  // 토큰을 열어 한 번 보낸다
  int64_t backoffMs(int n) const;
  void finish(const WebhookJob& job, const std::string& host, const WebhookOutcome& o);  // 감사
  void run();
  db::Database& db_;
  ISecretBox* secrets_;
  auth::AuditLog* audit_;
  Options opts_;
  std::mutex mu_;
  std::condition_variable cv_, idle_cv_;
  std::deque<Pending> q_;
  std::set<std::string> inflight_;           // 지금 보내는 중인 수신처
  std::map<std::string, HostState> hosts_;   // 수신처별 연속 실패 · 차단
  bool stop_ = false;
  int busy_ = 0;
  std::atomic<uint64_t> dropped_{0};
  // 풀기 스레드는 상한을 넘기면 떼어 두고(detach) 끝나면 스스로 줄인다 — 그래서 이 계수는 sender 보다 오래 살 수 있게 공유한다
  std::shared_ptr<std::atomic<int>> resolving_ = std::make_shared<std::atomic<int>>(0);
  std::vector<std::thread> workers_;
};

}  // namespace nvr::server::api
