#include "export/export_runner.h"

#include <algorithm>
#include <map>

#include "db/repos.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrexport/plan.h"
#include "nvrstore/recindex.h"

namespace nvr::server::exports {

namespace fs = std::filesystem;
namespace nx = ::nvr::exports;
using nlohmann::json;

namespace {

constexpr int64_t kGapUs = 2'000'000;  // R16 — 공백(> 2초)에서 파일을 끊는다

json rangesJson(const std::vector<Range>& rs) {
  json a = json::array();
  for (const auto& [s, e] : rs) a.push_back({s, e});
  return a;
}

// [from, to) 로 자르고 시작 순서로 둔다.
std::vector<Range> clip(const std::vector<Range>& rs, int64_t from, int64_t to) {
  std::vector<Range> out;
  for (auto [s, e] : rs) {
    s = std::max(s, from);
    e = std::min(e, to);
    if (s < e) out.emplace_back(s, e);
  }
  std::sort(out.begin(), out.end());
  return out;
}

// a 에서 minus 를 뺀다(minus 는 시작 순서).
std::vector<Range> subtract(const std::vector<Range>& a, const std::vector<Range>& minus) {
  std::vector<Range> out;
  for (auto [s, e] : a) {
    for (const auto& [ms, me] : minus) {
      if (me <= s || ms >= e) continue;
      if (ms > s) out.emplace_back(s, ms);
      s = std::max(s, me);
      if (s >= e) break;
    }
    if (s < e) out.emplace_back(s, e);
  }
  return out;
}

}  // namespace

struct CameraPlan {
  std::string camera;
  std::vector<Range> forbidden, other_node, gaps;
  int64_t recorded_us = 0;
  uint64_t bytes = 0;
  std::vector<nx::PlanPart> parts;
};

struct ExportRunner::Plan {
  std::string kind = "export", origin = "api", reason, purpose;
  std::vector<CameraPlan> cams;
  json request;  // 표에 남길 본문(password 뺌)
};

ExportRunner::ExportRunner(db::Database& db, store::RecIndex& index, auth::PermissionEvaluator& perms,
                           auth::AuditLog* audit, ExportOptions opts)
    : db_(db), index_(index), perms_(perms), audit_(audit), opts_(std::move(opts)) {
  // 앞 프로세스가 죽으며 남긴 작업 — 하위 프로세스도 함께 끝났으므로 이어 갈 수 없다.
  for (const auto& r : db_.query("SELECT id FROM exports WHERE state IN ('queued','preparing')")) {
    const std::string id = r["id"];
    db_.exec("UPDATE exports SET state='failed', error='server_restarted', finished_us=? WHERE id=?", {now(), id});
    std::error_code ec;
    fs::remove_all(jobDir(id), ec);
  }
}

int64_t ExportRunner::now() const { return opts_.now_us ? opts_.now_us() : nvr::nowUs(); }

fs::path ExportRunner::jobDir(const std::string& id) const { return opts_.data_dir / "exports" / id; }

void ExportRunner::audit(const std::string& user_id, const std::string& username, const std::string& ip,
                         const std::string& action, const std::string& target, const json& detail) {
  if (!audit_) {
    nvr::log::json({{"msg", "감사"}, {"action", action}, {"target", target}, {"detail", detail}});
    return;
  }
  try {
    auth::AuditEvent e;
    e.action = action;
    e.user_id = user_id;
    e.username = username;
    e.ip = ip;
    e.target = target;
    e.result = "ok";
    e.detail = detail;
    audit_->write(e);
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "error"}, {"msg", "감사 쓰기 실패"}, {"action", action}, {"error", ex.what()}});
  }
}

// ---- 요청 검사 · 계획 ----

ExportRunner::Plan ExportRunner::plan(const auth::Principal& p, const json& body, bool for_create) {
  auto bad = [](const std::string& field, const std::string& m) {
    return ExportError(400, "bad_request", m, {{"field", field}});
  };
  auto unsupported = [](const std::string& what, const std::string& m) {
    return ExportError(400, "unsupported", m, {{"what", what}});
  };
  if (!body.is_object()) throw bad("", "본문은 JSON 객체여야 한다");
  Plan out;
  std::vector<std::string> cameras;
  int64_t from_us = 0, to_us = 0;
  int stream = 0, split_minutes = 60;
  uint64_t max_bytes = uint64_t{1} << 30;
  bool split_on_gap = true;
  try {
    if (!body.contains("cameras") || !body["cameras"].is_array() || body["cameras"].empty())
      throw bad("cameras", "cameras 가 필요하다");
    for (const auto& c : body["cameras"])
      if (std::find(cameras.begin(), cameras.end(), c.get<std::string>()) == cameras.end())
        cameras.push_back(c.get<std::string>());
    from_us = body.at("from_us").get<int64_t>();
    to_us = body.at("to_us").get<int64_t>();
    const std::string s = body.value("stream", "main");
    if (s != "main" && s != "sub") throw bad("stream", "stream 은 main 또는 sub 이다");
    stream = s == "main" ? 0 : 1;
    if (body.contains("split")) {
      split_minutes = body["split"].value("minutes", split_minutes);
      max_bytes = body["split"].value("max_bytes", max_bytes);
    }
    split_on_gap = body.value("split_on_gap", true);
    if (for_create) {
      out.kind = body.value("kind", "export");
      out.origin = body.value("origin", "api");
      out.reason = body.value("reason", "");
      out.purpose = body.value("purpose", "");
    }
  } catch (const json::exception& e) {
    throw bad("", std::string("본문 형식이 틀렸다: ") + e.what());
  }
  if (from_us >= to_us) throw bad("from_us", "from_us 는 to_us 보다 앞이어야 한다");
  if (to_us - from_us > opts_.max_span_us) throw bad("to_us", "한 작업은 최대 7일이다");
  if (split_minutes < 0) throw bad("split.minutes", "split.minutes 는 0 이상이다");
  if (max_bytes != 0 && max_bytes < kMinSplitBytes) throw bad("split.max_bytes", "split.max_bytes 는 0 또는 1 MiB 이상이다");

  if (for_create) {
    if (out.kind != "export" && out.kind != "subject_request") throw bad("kind", "kind 는 export 또는 subject_request 이다");
    if (out.origin != "playback" && out.origin != "download" && out.origin != "api")
      throw bad("origin", "origin 은 playback · download · api 중 하나다");
    // 1단계에서 못 하는 것은 조용히 원본을 내보내지 않고 거부한다(R16 · R8.9).
    const std::string format = body.value("format", "mp4");
    if (format == "nvb_player") throw unsupported("format", "nvb_player 는 재생기(3단계)가 나온 뒤에 받는다");
    if (format != "mp4") throw bad("format", "format 은 mp4 또는 nvb_player 이다");
    if (opts_.certified)
      throw ExportError(400, "format_not_allowed", "인증 구성(product.profile=certified)은 평문 MP4 반출을 거부한다");
    const std::string watermark = body.value("watermark", "subtitle");
    if (watermark == "burn_in") throw unsupported("watermark", "화면에 입히는 워터마크는 재인코딩 작업(2단계)이다");
    if (watermark != "subtitle" && watermark != "none") throw bad("watermark", "watermark 는 subtitle · burn_in · none 이다");
    if (body.value("mask", false)) throw unsupported("mask", "마스크 내보내기는 재인코딩 작업(2단계)이다");
    if (out.reason.find_first_not_of(" \t\r\n") == std::string::npos) throw bad("reason", "reason(반출 사유)이 필요하다");
    out.request = body;
    out.request.erase("password");
  }

  db::CameraRepo cams(db_);
  const int64_t now_us = now();
  int64_t parts_total = 0;
  for (const auto& id : cameras) {
    // 없는 카메라와 권한 없는 카메라를 구분하지 않는다(있는지도 드러내지 않는다).
    if (!(perms_.cameraPerms(p, id) & nvr::perm::EXPORT))
      throw ExportError(403, "forbidden", "내보내기 권한이 없는 카메라: " + id, {{"need", "EXPORT"}});
    CameraPlan cp;
    cp.camera = id;
    // playback_limit_hours 밖(재생 하한 앞)은 빼고 excluded.why=forbidden. INT64_MAX 는 재생 권한이 아예 없음.
    int64_t from = from_us;
    const int64_t floor = perms_.playbackFloorUs(p, id, now_us);
    if (floor > from_us) {
      from = std::min(floor, to_us);
      cp.forbidden.emplace_back(from_us, from);
    }
    if (from < to_us) {
      nx::PlanInput in;
      std::map<int64_t, fs::path> paths;  // file_id → .nvb
      uint64_t seg_bytes = 0;
      for (const auto& seg : index_.segments(id, stream, from, to_us)) {
        if (!paths.count(seg.file_id)) {
          const auto f = index_.fileById(seg.file_id);
          if (!f) continue;
          paths[seg.file_id] = fs::path(std::u8string(f->path.begin(), f->path.end()));
        }
        in.segments.push_back({seg.file_id, seg.start_us, seg.end_us, paths[seg.file_id], static_cast<uint64_t>(seg.length)});
        seg_bytes += static_cast<uint64_t>(seg.length);
      }
      in.from_us = from;
      in.to_us = to_us;
      in.split_minutes = split_minutes;
      in.max_bytes = max_bytes;
      in.split_on_gap = split_on_gap;
      in.gap_us = kGapUs;
      in.tz_offset_min = opts_.tz_offset_min;
      in.camera_name = cams.get(id)->name;
      const auto gaps = nx::gaps(in);
      // 부분 수의 위 끝을 planParts 전에 잰다(review b944): 1 + 공백 끊기 + 시간 끊기 + 크기 끊기(욕심 나눔이라 2배).
      int64_t bound = 1 + (split_on_gap ? static_cast<int64_t>(gaps.size()) : 0);
      if (split_minutes > 0) bound += (to_us - from) / (int64_t{split_minutes} * 60'000'000);
      if (max_bytes > 0) bound += static_cast<int64_t>(2 * (seg_bytes / max_bytes));
      parts_total += bound;
      if (parts_total > kMaxParts)
        throw ExportError(400, "bad_request", "파일이 너무 많이 나뉜다(한 작업 " + std::to_string(kMaxParts) + "개까지)",
                          {{"field", "split"}, {"reason", "too_many_parts"}});
      cp.parts = nx::planParts(in);
      if (opts_.other_node) cp.other_node = clip(opts_.other_node(id, from, to_us), from, to_us);
      cp.gaps = subtract(gaps, cp.other_node);
      for (const auto& part : cp.parts) {
        cp.recorded_us += part.to_us - part.from_us;
        cp.bytes += part.est_bytes;
      }
    }
    out.cams.push_back(std::move(cp));
  }
  return out;
}

json ExportRunner::estimate(const auth::Principal& p, const json& body) {
  json cams = json::array();
  for (const auto& cp : plan(p, body, false).cams)
    cams.push_back({{"camera", cp.camera},
                    {"recorded_us", cp.recorded_us},
                    {"gaps", rangesJson(cp.gaps)},
                    {"forbidden", rangesJson(cp.forbidden)},
                    {"other_node", rangesJson(cp.other_node)},
                    {"bytes", cp.bytes},
                    {"files", cp.parts.size()}});
  return {{"cameras", cams}};
}

std::string ExportRunner::create(const auth::Principal& p, const json& body) {
  const Plan pl = plan(p, body, true);
  json excluded = json::array();
  for (const auto& cp : pl.cams) {
    if (!cp.forbidden.empty())
      excluded.push_back({{"camera", cp.camera}, {"ranges", rangesJson(cp.forbidden)}, {"why", "forbidden"}});
    if (!cp.gaps.empty())
      excluded.push_back({{"camera", cp.camera}, {"ranges", rangesJson(cp.gaps)}, {"why", "no_recording"}});
    if (!cp.other_node.empty())
      excluded.push_back({{"camera", cp.camera}, {"ranges", rangesJson(cp.other_node)}, {"why", "other_node"}});
  }
  const std::string id = nvr::Uuid::generate().str();
  const int64_t t = now();
  std::lock_guard lk(mu_);
  const auto count = [&](const std::string& extra, const std::vector<json>& args) {
    return db_.query("SELECT COUNT(*) AS n FROM exports WHERE state IN ('queued','preparing')" + extra, args)[0]["n"]
        .get<int64_t>();
  };
  if (count(" AND created_by=?", {p.user_id}) >= opts_.per_user || count("", {}) >= opts_.total)
    throw ExportError(429, "rate_limited", "동시에 도는 내보내기 작업이 많다(사용자당 " + std::to_string(opts_.per_user) +
                                               " · 전체 " + std::to_string(opts_.total) + ")",
                      {{"retry_after_s", 30}});
  db_.exec(
      "INSERT INTO exports(id, kind, origin, state, progress, created_by, created_by_name, created_us, expires_us, "
      "reason, purpose, request, excluded, files) VALUES(?,?,?,'queued',0,?,?,?,?,?,?,?,?,'[]')",
      {id, pl.kind, pl.origin, p.user_id, p.username, t, t + opts_.keep_us, pl.reason, pl.purpose, pl.request.dump(),
       excluded.dump()});
  return id;
}

// ---- 조회 · 취소 · 정리 ----

namespace {

json rowOut(const json& r) {
  json out = {{"id", r["id"]},
              {"kind", r["kind"]},
              {"origin", r["origin"]},
              {"state", r["state"]},
              {"progress", r["progress"]},
              {"created_by", r["created_by"]},
              {"created_by_name", r["created_by_name"]},
              {"created_us", r["created_us"]},
              {"expires_us", r["expires_us"]},
              {"reason", r["reason"]},
              {"purpose", r["purpose"]},
              {"excluded", json::parse(r["excluded"].get<std::string>())},
              {"files", json::parse(r["files"].get<std::string>())}};
  if (!r["error"].is_null()) out["error"] = r["error"];
  return out;
}

}  // namespace

std::optional<json> ExportRunner::get(const auth::Principal& p, const std::string& id) {
  const auto rows = db_.query("SELECT * FROM exports WHERE id=? AND created_by=?", {id, p.user_id});
  if (rows.empty()) return std::nullopt;
  return rowOut(rows[0]);
}

json ExportRunner::list(const auth::Principal& p, const ListQuery& q) {
  std::string sql = "SELECT * FROM exports WHERE created_by=?";
  std::vector<json> args{p.user_id};
  const auto where = [&](const char* clause, json v) {
    sql += clause;
    args.push_back(std::move(v));
  };
  if (!q.kind.empty()) where(" AND kind=?", q.kind);
  if (!q.state.empty()) where(" AND state=?", q.state);
  if (q.from_us) where(" AND created_us>=?", q.from_us);
  if (q.to_us) where(" AND created_us<?", q.to_us);
  if (!q.cursor.empty()) {
    int64_t c = 0;
    try {
      c = std::stoll(q.cursor);
    } catch (const std::exception&) {
      throw ExportError(400, "bad_request", "cursor 가 틀렸다", {{"field", "cursor"}});
    }
    where(" AND created_us<?", c);
  }
  const int limit = std::clamp(q.limit, 1, 200);
  sql += " ORDER BY created_us DESC, id LIMIT " + std::to_string(limit + 1);
  auto rows = db_.query(sql, args);
  std::string next;
  if (static_cast<int>(rows.size()) > limit) {
    rows.resize(limit);
    next = std::to_string(rows.back()["created_us"].get<int64_t>());
  }
  json out = json::array();
  for (const auto& r : rows) out.push_back(rowOut(r));
  return {{"exports", out}, {"next_cursor", next}};
}

std::optional<std::string> ExportRunner::cancel(const auth::Principal& p, const std::string& id, const std::string& ip) {
  const auto before = get(p, id);
  if (!before) return std::nullopt;
  const std::string was = (*before)["state"];
  if (was == "queued" || was == "preparing" || was == "ready" || was == "partial") {
    std::error_code ec;
    fs::remove_all(jobDir(id), ec);
    db_.exec("UPDATE exports SET state='cancelled', finished_us=? WHERE id=? AND state=?", {now(), id, was});
    audit(p.user_id, p.username, ip, "export.cancel", id, {{"export_id", id}, {"was", was}});
  }
  return get(p, id)->value("state", "");
}

void ExportRunner::sweep(int64_t now_us) {
  for (const auto& r : db_.query(
           "SELECT id, created_by FROM exports WHERE state IN ('ready','partial') AND expires_us<=?", {now_us})) {
    const std::string id = r["id"];
    std::error_code ec;
    fs::remove_all(jobDir(id), ec);
    db_.exec("UPDATE exports SET state='expired' WHERE id=? AND state IN ('ready','partial')", {id});
    audit("", "", "", "export.expire", id, {{"export_id", id}, {"created_by", r["created_by"]}});
  }
}

}  // namespace nvr::server::exports
