#pragma once
// 노드 간 연결이 안 되거나 거절된 까닭의 로그(이벤트 cluster.peer_fault). 같은 (방향 · 노드 · 까닭)은 60초에 한 줄로 묶는다 — 하트비트가
// 초마다 실패해도 로그가 넘치지 않게. 인증서 원문 · 키는 싣지 않는다.
//   dir: out(거는 쪽) · in(받는 쪽). node: 상대 node_id(체인 검증을 못 지난 상대는 주장을 믿지 않고 "-").
//   reason: unreachable · tls · cert_untrusted · node_id_mismatch · no_reply · config(거는 쪽) ·
//           cert_untrusted · not_listed · body_node_mismatch(받는 쪽)
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

namespace nvr::server::cluster {

class PeerFaultLog {
 public:
  // sink 가 없으면 서버 로그(warn). now_us 는 시험용 시계(없으면 단조 시계).
  explicit PeerFaultLog(std::function<void(const nlohmann::json&)> sink = {}, std::function<int64_t()> now_us = {});
  void fault(const std::string& dir, const std::string& node, const std::string& reason, const std::string& detail = {});
  static PeerFaultLog& instance();

 private:
  struct Bundle {
    int64_t start_us = 0;
    int suppressed = 0;
  };
  std::function<void(const nlohmann::json&)> sink_;
  std::function<int64_t()> now_us_;
  std::mutex mu_;
  std::map<std::string, Bundle> bundles_;
};

}  // namespace nvr::server::cluster
