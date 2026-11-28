#include "locations/recording_locations.h"

#include <algorithm>
#include <fstream>
#include <set>

#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::locations {

using nlohmann::json;

namespace {

constexpr size_t kMaxSpans = 1000;     // 한 요청의 span 상한
constexpr size_t kBatch = 100;         // 한 번에 올리는 수(R7.5 「1초 또는 100건」)
constexpr int64_t kLookbackUs = 120'000'000;  // 열린 span 이 없으면 이만큼 앞부터 본다
const std::set<std::string, std::less<>> kReasons = {"active", "dual", "failover", "switchover", "fenced", "force"};

bool validSpan(const json& s) {
  if (!s.is_object()) return false;
  const auto str = [&](const char* k) { return s.contains(k) && s[k].is_string() && !s[k].get<std::string>().empty(); };
  const auto i64 = [&](const char* k) { return s.contains(k) && s[k].is_number_integer(); };
  if (!str("camera_id") || !i64("stream") || s["stream"].get<int64_t>() < 0 || !i64("from_us") || s["from_us"].get<int64_t>() <= 0)
    return false;
  if (!s.contains("to_us") || !(s["to_us"].is_null() || (s["to_us"].is_number_integer() && s["to_us"].get<int64_t>() >= s["from_us"].get<int64_t>())))
    return false;
  return str("reason") && kReasons.count(s["reason"].get<std::string>());
}

}  // namespace

int acceptReport(db::Database& db, const std::string& node_id, int64_t epoch, bool is_active, const json& body, json* out) {
  if (!is_active) {
    *out = {{"error", {{"code", "not_active"}, {"message", "녹화 위치는 Active 가 기록한다"}}}};
    return 409;
  }
  if (!body.is_object() || !body.contains("spans") || !body["spans"].is_array() || body["spans"].size() > kMaxSpans) {
    *out = {{"error", {{"code", "bad_request"}, {"message", "본문은 {spans:[…]}(1000개까지) 이다"}}}};
    return 400;
  }
  for (const auto& s : body["spans"])
    if (!validSpan(s)) {
      *out = {{"error", {{"code", "bad_request"}, {"message", "span 은 {camera_id, stream, from_us, to_us|null, reason} 이다"}}}};
      return 400;
    }
  const int64_t now = nvr::nowUs();
  db.transaction([&](db::Database& d) {
    for (const auto& s : body["spans"])
      d.upsert("recording_locations", {{"camera_id", s["camera_id"]}, {"stream", s["stream"]}, {"node_id", node_id},
                                       {"from_us", s["from_us"]}, {"to_us", s["to_us"]}, {"reason", s["reason"]},
                                       {"epoch", epoch}, {"reported_us", now}});
  });
  *out = {{"recorded", body["spans"].size()}};
  return 200;
}

SpanReporter::SpanReporter(Deps deps) : d_(std::move(deps)) {
  std::ifstream in(d_.queue_path, std::ios::binary);
  const json q = in ? json::parse(in, nullptr, false) : json();
  if (!q.is_array()) return;
  for (const auto& s : q) {
    if (!validSpan(s)) continue;
    queue_.push_back(s);
    sent_[{s["camera_id"], s["stream"], s["from_us"]}] = s["to_us"].is_null() ? -1 : s["to_us"].get<int64_t>();
    reason_[s["camera_id"]] = s["reason"];
  }
}

void SpanReporter::save() {
  const auto tmp = d_.queue_path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << json(queue_).dump();
    if (!out) return;
  }
  std::error_code ec;
  std::filesystem::rename(tmp, d_.queue_path, ec);
}

void SpanReporter::tick(int64_t now_us) {
  for (const auto& [cam, reason] : d_.recording()) reason_[cam] = reason;
  bool changed = false;
  for (const auto& [cam, reason] : reason_) {
    int64_t from = now_us - kLookbackUs;
    for (const auto& [key, to] : sent_)
      if (std::get<0>(key) == cam && to < 0) from = std::min(from, std::get<2>(key));
    for (const auto& s : d_.index->spans(cam, 0, from, now_us)) {
      const bool closed = now_us - s.end_us > d_.closed_gap_us;
      const int64_t to = closed ? s.end_us : -1;
      auto [it, fresh] = sent_.try_emplace({cam, s.stream, s.start_us}, to);
      if (!fresh && it->second == to) continue;
      it->second = to;
      queue_.push_back({{"camera_id", cam}, {"stream", s.stream}, {"from_us", s.start_us},
                        {"to_us", closed ? json(s.end_us) : json()}, {"reason", reason}});
      changed = true;
    }
  }
  // 닫혀 보낸 지 오래된 것은 잊는다(다시 보지 않는 범위)
  std::erase_if(sent_, [&](const auto& e) { return e.second >= 0 && e.second < now_us - 2 * kLookbackUs; });

  if (!queue_.empty() && d_.is_active()) {
    json out;
    const int st = acceptReport(*d_.db, d_.node_id, d_.epoch(), true, {{"spans", queue_}}, &out);
    if (st != 200) nvr::log::json({{"level", "warn"}, {"event", "locations.record_failed"}, {"status", st}, {"body", out}});
    queue_.clear();
    changed = true;
  }
  while (!queue_.empty() && !d_.is_active()) {
    const size_t n = std::min(kBatch, queue_.size());
    const json batch = {{"spans", json(std::vector<json>(queue_.begin(), queue_.begin() + n))}};
    if (!d_.send_to_active(batch)) break;  // 닿지 않으면 디스크 큐에 남겨 다음 바퀴에
    queue_.erase(queue_.begin(), queue_.begin() + n);
    changed = true;
  }
  if (changed) save();
}

}  // namespace nvr::server::locations
