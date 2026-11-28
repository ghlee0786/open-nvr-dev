#include "locations/recording_locations.h"

#include <algorithm>
#include <fstream>
#include <optional>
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
    for (const auto& s : body["spans"]) {
      // 새 열린 행이면 같은 노드 · 카메라 · stream 의 앞 열린 행을 닫는다 — 노드가 열린 행을 잊었어도(t183 5f12 리뷰 M1 ③)
      if (s["to_us"].is_null())
        for (const auto& r : d.query("SELECT from_us FROM recording_locations WHERE camera_id=? AND stream=? AND node_id=? AND "
                                     "to_us IS NULL AND from_us<?",
                                     {s["camera_id"], s["stream"], node_id, s["from_us"]}))
          d.upsert("recording_locations", {{"camera_id", s["camera_id"]}, {"stream", s["stream"]}, {"node_id", node_id},
                                           {"from_us", r["from_us"]}, {"to_us", s["from_us"]}});
      d.upsert("recording_locations", {{"camera_id", s["camera_id"]}, {"stream", s["stream"]}, {"node_id", node_id},
                                       {"from_us", s["from_us"]}, {"to_us", s["to_us"]}, {"reason", s["reason"]},
                                       {"epoch", epoch}, {"reported_us", now}});
    }
  });
  *out = {{"recorded", body["spans"].size()}};
  return 200;
}

int closeOpenRows(db::Database& db, const std::string& node_id) {
  int n = 0;
  db.transaction([&](db::Database& d) {
    for (const auto& r : d.query("SELECT camera_id, stream, from_us, reported_us FROM recording_locations WHERE node_id=? AND "
                                 "to_us IS NULL",
                                 {node_id})) {
      const int64_t to = std::max(r["reported_us"].get<int64_t>(), r["from_us"].get<int64_t>());
      d.upsert("recording_locations",
               {{"camera_id", r["camera_id"]}, {"stream", r["stream"]}, {"node_id", node_id}, {"from_us", r["from_us"]}, {"to_us", to}});
      ++n;
    }
  });
  return n;
}

SpanReporter::SpanReporter(Deps deps) : d_(std::move(deps)) {
  std::ifstream in(d_.queue_path, std::ios::binary);
  const json f = in ? json::parse(in, nullptr, false) : json();
  const json q = f.is_object() ? f.value("queue", json()) : f;
  if (q.is_array())
    for (const auto& s : q) {
      if (!validSpan(s)) continue;
      queue_.push_back(s);
      if (!s["to_us"].is_null()) sent_[{s["camera_id"], s["stream"], s["from_us"]}] = s["to_us"].get<int64_t>();
      reason_[s["camera_id"]] = s["reason"];
    }
  // 보낸 열린 행 — 다시 시동해도 그 행을 닫을 수 있게(리뷰 M1 ③)
  if (f.is_object() && f.contains("open") && f["open"].is_object())
    for (const auto& [cam, o] : f["open"].items()) {
      if (!o.is_object() || !o.contains("from_us") || !o.contains("end_us") || !o["from_us"].is_number_integer() ||
          !o["end_us"].is_number_integer())
        continue;
      open_[cam] = {o["from_us"].get<int64_t>(), o["end_us"].get<int64_t>(), o.value("sent_us", int64_t{0})};
      if (o.contains("reason") && o["reason"].is_string() && kReasons.count(o["reason"].get<std::string>()))
        reason_.try_emplace(cam, o["reason"].get<std::string>());
      else
        reason_.try_emplace(cam, "active");
    }
}

void SpanReporter::save() {
  json open = json::object();
  for (const auto& [cam, o] : open_)
    open[cam] = {{"from_us", o.from}, {"end_us", o.end}, {"sent_us", o.sent_us}, {"reason", reason_[cam]}};
  const auto tmp = d_.queue_path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << json{{"queue", queue_}, {"open", open}}.dump();
    if (!out) return;
  }
  std::error_code ec;
  std::filesystem::rename(tmp, d_.queue_path, ec);
}

void SpanReporter::tick(int64_t now_us) {
  std::set<std::string> recording;
  for (const auto& [cam, reason] : d_.recording()) {
    reason_[cam] = reason;
    recording.insert(cam);
  }
  bool changed = false;
  const auto push = [&](const std::string& cam, int64_t from, std::optional<int64_t> to, const std::string& reason) {
    queue_.push_back({{"camera_id", cam}, {"stream", 0}, {"from_us", from}, {"to_us", to ? json(*to) : json()}, {"reason", reason}});
    changed = true;
  };
  for (const auto& [cam, reason] : reason_) {
    auto op = open_.find(cam);
    const int64_t from = op == open_.end() ? now_us - kLookbackUs : std::min(now_us - kLookbackUs, op->second.from);
    auto spans = d_.index->spans(cam, 0, from, now_us);
    std::sort(spans.begin(), spans.end(), [](const auto& a, const auto& b) { return a.start_us < b.start_us; });
    // 녹화 중인 카메라의 마지막 span 은 끝이 open_gap_us 안이면 열린 구간이다 — 세그먼트는 닫힐 때만 색인되므로(기본 4초 ·
    // 최대 60초) 세그먼트 사이의 틈으로 닫지 않는다(리뷰 M1 ①)
    const bool open_now = recording.count(cam) && !spans.empty() && now_us - spans.back().end_us <= d_.open_gap_us;
    std::optional<size_t> skip;  // 열린 행으로 다룬 span
    if (op != open_.end()) {
      Open& o = op->second;
      // 그 열린 행이 이어지는 span — 마지막으로 본 끝을 품은 것(보존 정리로 시작이 옮겨 가도 같은 span, 리뷰 M1 ②)
      std::optional<size_t> cont;
      for (size_t i = 0; i < spans.size(); ++i)
        if (spans[i].start_us <= o.end && spans[i].end_us >= o.end) cont = i;
      if (open_now && cont && *cont + 1 == spans.size()) {
        o.end = spans.back().end_us;  // 같은 행을 이어 쓴다
        skip = cont;
        if (now_us - o.sent_us >= d_.refresh_us) {  // 녹화 중임을 다시 알린다(Active 의 reported_us)
          push(cam, o.from, std::nullopt, reason);
          o.sent_us = now_us;
        }
      } else {
        // 끝났다(녹화가 멈춤 · 새 span 이 열림 · 꺼졌다 돌아옴) — 그 행을 이어진 span 의 끝, 없으면 마지막으로 본 끝으로 닫는다
        const int64_t to = cont ? spans[*cont].end_us : o.end;
        push(cam, o.from, to, reason);
        sent_[{cam, 0, o.from}] = to;
        if (cont) sent_[{cam, 0, spans[*cont].start_us}] = spans[*cont].end_us;  // 옮겨 간 시작으로 따로 보내지 않는다
        open_.erase(op);
      }
    }
    if (open_now && !skip) {
      const auto& s = spans.back();
      open_[cam] = {s.start_us, s.end_us, now_us};
      push(cam, s.start_us, std::nullopt, reason);
      skip = spans.size() - 1;
    }
    for (size_t i = 0; i < spans.size(); ++i) {
      if (skip && i == *skip) continue;
      const auto& s = spans[i];
      auto [it, fresh] = sent_.try_emplace({cam, s.stream, s.start_us}, s.end_us);
      if (!fresh && it->second == s.end_us) continue;
      it->second = s.end_us;
      push(cam, s.start_us, s.end_us, reason);
    }
    // 이번에 다시 보지 않는 범위(from 앞에서 끝난 것)만 잊는다 — 묶인 from 안의 닫힌 것을 잊으면 매번 다시 보낸다(리뷰 M1 ②)
    std::erase_if(sent_, [&](const auto& e) { return std::get<0>(e.first) == cam && e.second < from; });
  }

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
