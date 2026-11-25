#pragma once
// 접속 허용 · 차단 목록(netfilter, 인증 기준 대조 V6 · TTA T1). 시스템 설정 settings.netfilter(복제 대상)
//   {"mode":"off"|"allow"|"deny","entries":[{"cidr","label"}]}
// allow 는 목록에 든 출발지만 받고, deny 는 목록에 든 출발지를 막는다. REST(7443) · Media(7081) 가 TCP 를 받은 직후 ·
// TLS 전에 admit() 으로 판정하고, 막으면 응답 없이 끊는다. 노드 간(7444)은 피어 목록이 따로 막으므로 걸지 않는다.
// 관리 단말(R8.7) · 업무 단말(allowed_ips) 판정은 로그인에서 따로 걸린다 — 셋 다 통과해야 들어온다.
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"

namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::net {

struct NetFilterEntry {
  std::string cidr, label;
};

struct NetFilterConfig {
  std::string mode = "off";  // off · allow · deny
  std::vector<NetFilterEntry> entries;
};
void to_json(nlohmann::json& j, const NetFilterEntry& e);
void to_json(nlohmann::json& j, const NetFilterConfig& c);

// 목록 항목 수 상한(판정은 항목마다 비교한다)
inline constexpr size_t kMaxEntries = 1024;

// 요청 본문 · 저장 값을 검사하고 정규형으로 바꾼다(cidr 는 normalizeCidr, 겹친 cidr 는 하나로). 모르는 mode · cidr 가
// 아님 · 항목이 너무 많음 · 형식이 틀리면 std::invalid_argument(무엇이 틀렸는지).
NetFilterConfig parseNetFilter(const nlohmann::json& j);

// "10.0.0.0/8" · "2001:db8::/32" · 단일 주소("192.0.2.7" → /32, IPv6 → /128)를 정규형("<망 주소>/<길이>")으로.
// 호스트 비트는 0 으로 지운다. IPv4 대응 IPv6 단일 주소는 IPv4 로 본다. 주소가 아니면 nullopt.
std::optional<std::string> normalizeCidr(std::string_view cidr);

// 이 설정이 그 출발지 IP 를 받는가. 주소가 아닌 ip 는 allow · deny 모드에서 받지 않는다(off 는 언제나 받는다).
bool netfilterAllows(const NetFilterConfig& c, std::string_view ip);

class NetFilter {
 public:
  // settings.netfilter 를 읽고, 그 키가 바뀌면(자기 쓰기 · 복제 적용 · 스냅숏) 다시 읽는다. 읽지 못하면 마지막으로 읽은 목록을
  // 그대로 쓰고, 처음부터 읽지 못했으면 루프백만 받는다(열지 않는다).
  explicit NetFilter(db::Database& db);
  ~NetFilter();
  NetFilter(const NetFilter&) = delete;
  NetFilter& operator=(const NetFilter&) = delete;

  // 거부를 감사 access.denied{reason:"netfilter"}(60초 묶음 — AuditLog::denied)로 남길 곳. nullptr 이면 남기지 않는다.
  void setAudit(auth::AuditLog* audit);

  NetFilterConfig config() const;
  // settings.netfilter 에 쓴다(복제된다). 판정은 곧바로 새 설정을 쓴다.
  void set(const NetFilterConfig& c);

  // 수락 지점이 부른다(여러 스레드). service 는 감사 대상 이름(rest · media). false 면 끊는다.
  bool admit(const std::string& ip, std::string_view service);

  // 자체시험 항목 netfilter(V8): 저장된 목록 읽기 · 쓰고 있는 목록과 견주기 · 판정 1회. ok 가 아니면 detail 에 까닭. 앞선 읽기가 실패해 있으면 실패로
  // 알리고 다시 읽는다.
  struct SelfTestResult {
    bool ok = true;
    std::string detail;
  };
  SelfTestResult selfTest();

 private:
  struct State;
  void reload();
  std::shared_ptr<const State> state() const;

  db::Database& db_;
  int sub_ = 0;
  mutable std::mutex mu_;
  std::shared_ptr<const State> state_;
  std::atomic<auth::AuditLog*> audit_{nullptr};
};

}  // namespace nvr::server::net
