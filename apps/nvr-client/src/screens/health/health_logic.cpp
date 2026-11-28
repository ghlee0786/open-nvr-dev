#include "screens/health/health_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <QRegularExpression>

#include "common/json_util.h"
#include "sysmon/server_health.h"

namespace nvr::client::screens::health {

using nlohmann::json;

namespace {

QString str(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j[key].is_string() ? qs(j[key].get<std::string>()) : QString();
}

template <class T>
std::optional<T> num(const json& j, const char* key) {
  if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return std::nullopt;
  return j[key].get<T>();
}

bool flag(const json& j, const char* key) { return j.is_object() && j.contains(key) && j[key].is_boolean() && j[key].get<bool>(); }

ChannelDiag channelFromJson(const json& j) {
  ChannelDiag c;
  if (!j.is_object()) return c;
  c.state = str(j, "state");
  const json& s = j.contains("stats") ? j["stats"] : json();
  c.bitrate_kbps = num<double>(s, "bitrate_kbps").value_or(0);
  c.fps = num<double>(s, "fps").value_or(0);
  c.jitter_ms = num<double>(s, "jitter_ms").value_or(0);
  c.lost = num<qint64>(s, "lost").value_or(0);
  c.clock_skew_ms = num<qint64>(s, "clock_skew_ms");
  c.gop_ms = num<qint64>(s, "gop_ms");
  c.gov_length = num<int>(s, "gov_length");
  c.codec = str(s, "codec");
  c.bitrate_limit_kbps = num<double>(s, "bitrate_limit_kbps").value_or(0);
  c.rate_control = str(s, "rate_control");
  if (j.contains("attempts") && j["attempts"].is_array()) {
    for (const json& a : j["attempts"]) {
      Attempt at;
      at.number = num<int>(a, "attempt").value_or(0);
      at.started_us = num<qint64>(a, "started_us").value_or(0);
      at.ok = flag(a, "ok");
      if (a.contains("stages") && a["stages"].is_array())
        for (const json& st : a["stages"])
          at.stages.push_back({str(st, "stage"), str(st, "detail"), num<qint64>(st, "t_ms").value_or(0), flag(st, "ok"),
                               flag(st, "skipped")});
      c.attempts.push_back(std::move(at));
    }
  }
  return c;
}

const QString kStreaming = QStringLiteral("STREAMING");
const QString kFailed = QStringLiteral("FAILED");
const QString kNoValue = QStringLiteral("—");

}  // namespace

CameraDiag diagnosticsFromJson(const json& body) {
  CameraDiag d;
  if (!body.is_object() || !body.contains("channels")) return d;
  const json& ch = body["channels"];
  if (ch.is_object()) {
    if (ch.contains("record")) d.record = channelFromJson(ch["record"]);
    if (ch.contains("live")) d.live = channelFromJson(ch["live"]);
  }
  return d;
}

bool isFastPath(const Attempt& a) {
  return std::any_of(a.stages.begin(), a.stages.end(),
                     [](const Stage& s) { return s.name == QLatin1String("OPTIONS") && s.skipped; });
}

AttemptRow summarizeAttempt(const Attempt& a, bool latest) {
  AttemptRow r;
  r.number = a.number;
  r.started_us = a.started_us;
  r.at_us = a.started_us;
  r.path = a.number == 1 ? QStringLiteral("최초 연결") : isFastPath(a) ? QStringLiteral("빠른 재연결") : QStringLiteral("재연결");
  const auto failed = std::find_if(a.stages.begin(), a.stages.end(), [](const Stage& s) { return s.name == kFailed; });
  for (const Stage& s : a.stages)
    if (s.name == QLatin1String("FIRST_KEYFRAME") && s.ok) r.first_keyframe_ms = s.t_ms;
  if (failed != a.stages.end()) {
    r.result = a.ok ? AttemptResult::Dropped : AttemptResult::Failed;
    r.cause = failed->detail;
    // 끊김은 연결 시도가 아니라 끊긴 사건 — 표의 시각은 끊긴 때(캔버스 "#9 14:31:49.640")
    if (a.ok) r.at_us = a.started_us + failed->t_ms * 1000;
    // 실패한 단계는 FAILED 바로 앞에 ok=false 로 남는다. 끊김은 STREAMING 뒤라 앞 단계가 STREAMING 이다.
    r.stopped_stage = failed != a.stages.begin() ? std::prev(failed)->name : kFailed;
  } else if (a.ok) {
    r.result = AttemptResult::Success;
    r.stopped_stage = kStreaming;
  } else {
    r.result = latest ? AttemptResult::InProgress : AttemptResult::Closed;
    r.stopped_stage = a.stages.empty() ? kNoValue : a.stages.back().name;
  }
  return r;
}

QString resultText(AttemptResult r) {
  switch (r) {
    case AttemptResult::Success: return QStringLiteral("성공");
    case AttemptResult::Failed: return QStringLiteral("실패");
    case AttemptResult::Dropped: return QStringLiteral("끊김");
    case AttemptResult::InProgress: return QStringLiteral("진행 중");
    case AttemptResult::Closed: return QStringLiteral("닫힘");
  }
  return {};
}

bool isBad(AttemptResult r) { return r == AttemptResult::Failed || r == AttemptResult::Dropped; }

std::vector<AttemptRow> attemptRows(const ChannelDiag& ch) {
  std::vector<AttemptRow> rows;
  bool cached = false;  // 앞에서 STREAMING 까지 간 시도가 있다 — rtsp_cache 가 있다
  for (size_t i = 0; i < ch.attempts.size(); ++i) {
    const Attempt& a = ch.attempts[i];
    AttemptRow r = summarizeAttempt(a, i + 1 == ch.attempts.size());
    const bool reached_options = std::any_of(a.stages.begin(), a.stages.end(),
                                             [](const Stage& s) { return s.name == QLatin1String("OPTIONS"); });
    if (r.result == AttemptResult::Failed && a.number != 1 && !reached_options)
      r.path = cached ? QStringLiteral("빠른 재연결") : QStringLiteral("재연결");
    if (r.result == AttemptResult::Dropped) {
      r.path = kNoValue;
      r.first_keyframe_ms = -1;
    }
    if (a.ok) cached = true;
    rows.push_back(std::move(r));
  }
  return rows;
}

std::vector<WaterfallBar> waterfall(const Attempt& a) {
  std::vector<WaterfallBar> out;
  qint64 prev = 0;
  for (const Stage& s : a.stages) {
    if (s.name == kStreaming || s.name == kFailed) continue;
    WaterfallBar b;
    b.stage = s.name;
    b.label = s.name;
    // 캔버스: "DESCRIBE → 401"(응답 코드) · "AUTH (Digest)"(인증 방식은 괄호) · "SETUP video"
    if (!s.detail.isEmpty() && s.detail.size() <= 12) {
      bool digits = false;
      s.detail.toInt(&digits);
      if (digits) b.label += QStringLiteral(" → ") + s.detail;
      else if (s.name == QLatin1String("AUTH")) b.label += QStringLiteral(" (%1)").arg(s.detail);
      else b.label += QLatin1Char(' ') + s.detail;
    }
    b.start_ms = prev;
    b.skipped = s.skipped;
    b.failed = !s.ok;
    b.dur_ms = s.skipped ? 0 : std::max<qint64>(0, s.t_ms - prev);
    if (!s.skipped) prev = std::max(prev, s.t_ms);
    out.push_back(b);
  }
  return out;
}

qint64 waterfallTotalMs(const std::vector<WaterfallBar>& bars) {
  qint64 t = 0;
  for (const auto& b : bars) t = std::max(t, b.start_ms + b.dur_ms);
  return t;
}

namespace {

bool reachedKeyframe(const Attempt& a) {
  return std::any_of(a.stages.begin(), a.stages.end(),
                     [](const Stage& s) { return s.name == QLatin1String("FIRST_KEYFRAME") && s.ok; });
}

}  // namespace

const Attempt* latestAttempt(const ChannelDiag& ch, bool fast) {
  const Attempt* any = nullptr;
  for (auto it = ch.attempts.rbegin(); it != ch.attempts.rend(); ++it) {
    if (it->stages.empty() || isFastPath(*it) != fast) continue;
    if (reachedKeyframe(*it)) return &*it;
    if (!any) any = &*it;
  }
  return any;
}

qint64 dropGapUs(const ChannelDiag& ch, size_t index) {
  if (index >= ch.attempts.size()) return -1;
  const Attempt& a = ch.attempts[index];
  if (!a.ok) return -1;  // STREAMING 전에 실패한 시도는 끊김이 아니다
  const auto failed = std::find_if(a.stages.begin(), a.stages.end(), [](const Stage& s) { return s.name == kFailed; });
  if (failed == a.stages.end()) return -1;
  const qint64 dropped_us = a.started_us + failed->t_ms * 1000;
  for (size_t i = index + 1; i < ch.attempts.size(); ++i)
    for (const Stage& s : ch.attempts[i].stages)
      if (s.name == QLatin1String("FIRST_KEYFRAME") && s.ok)
        return std::max<qint64>(0, ch.attempts[i].started_us + s.t_ms * 1000 - dropped_us);
  return -1;
}

std::optional<int> adviceGovLength(const ChannelDiag& ch) {
  if (!ch.gop_ms || *ch.gop_ms <= kAdviceGopMs) return std::nullopt;
  if (!ch.gov_length || *ch.gov_length <= 0) return std::nullopt;
  return std::max(1, static_cast<int>(std::lround(double(*ch.gov_length) * kAdviceGopMs / double(*ch.gop_ms))));
}

QString bitrateText(double kbps) {
  if (kbps >= 1000) return QStringLiteral("%1 Mbps").arg(kbps / 1000.0, 0, 'f', 1);
  return QStringLiteral("%1 kbps").arg(std::lround(kbps));
}

QString bitrateLimitText(double limit_kbps, const QString& rate_control) {
  if (limit_kbps <= 0) return {};
  // 4096 kbps → "4.096", 2000 → "2", 850 → "0.85"
  QString t = QStringLiteral("상한 %1").arg(QString::number(limit_kbps / 1000.0, 'f', 3).remove(QRegularExpression(QStringLiteral("\\.?0+$"))));
  if (!rate_control.isEmpty()) t += QStringLiteral(" · ") + rate_control;
  return t;
}

QString skewText(qint64 skew_ms) {
  const qint64 a = std::llabs(skew_ms);
  // 0.1초 단위로 0 이면 부호 없이 — "−0.0초" 처럼 보이지 않게
  if (a < 50) return QStringLiteral("0.0초");
  const QString sign = skew_ms < 0 ? QStringLiteral("−") : QStringLiteral("+");
  if (a < 60'000) return sign + QStringLiteral("%1초").arg(a / 1000.0, 0, 'f', 1);
  const qint64 s = a / 1000;
  return sign + QStringLiteral("%1분 %2초").arg(s / 60).arg(s % 60);
}

// ---------------------------------------------------------------- 지연

namespace {

bool has(double v) { return v > 0; }

// p95 목표를 p50 · p99 로 가른다
Verdict p95Verdict(double p50, double p99, double goal) {
  if (!has(p50) && !has(p99)) return Verdict::None;
  if (has(p99) && p99 < goal) return Verdict::Ok;
  if (p50 >= goal) return Verdict::Over;
  return Verdict::Unknown;
}

Verdict p99Verdict(double p99, double goal) {
  if (!has(p99)) return Verdict::None;
  return p99 < goal ? Verdict::Ok : Verdict::Over;
}

}  // namespace

std::vector<LatencyRow> latencyRows(const video::LatencyStats& s) {
  const bool server = s.server_samples > 0;
  const bool client = s.samples > 0;
  auto v = [](bool ok, double x) { return ok ? x : -1.0; };
  std::vector<LatencyRow> rows;
  rows.push_back({QStringLiteral("서버 내부"), QStringLiteral("rx_us→tx_us"), QStringLiteral("p99 < 15"),
                  v(server, s.server_p50_ms), -1, v(server, s.server_p99_ms),
                  server ? p99Verdict(s.server_p99_ms, 15) : Verdict::None});
  // 서버 송신 시각과 이 PC 수신 시각은 서로 다른 시계라 오프셋 보정 없이는 빼지 않는다
  rows.push_back({QStringLiteral("네트워크"), QStringLiteral("tx_us→수신"), kNoValue, -1, -1, -1, Verdict::None});
  rows.push_back({QStringLiteral("지터 버퍼"), QStringLiteral("수신→디코딩 시작"), QStringLiteral("0~80 적응"),
                  v(client, s.queue_p50_ms), -1, v(client, s.queue_p99_ms),
                  client ? (s.queue_p99_ms <= 80 ? Verdict::Ok : Verdict::Over) : Verdict::None});
  rows.push_back({QStringLiteral("디코딩"), s.decoder.isEmpty() ? QStringLiteral("디코더") : s.decoder, kNoValue,
                  v(client, s.decode_p50_ms), -1, v(client, s.decode_p99_ms), Verdict::None});
  rows.push_back({QStringLiteral("표시 대기"), QStringLiteral("디코딩→화면"), kNoValue, v(client, s.present_p50_ms), -1,
                  v(client, s.present_p99_ms), Verdict::None});
  LatencyRow pc{QStringLiteral("PC 합계"), QStringLiteral("수신→표시"), QStringLiteral("p95 < 40"),
                v(client, s.client_p50_ms), -1, v(client, s.client_p99_ms),
                client ? p95Verdict(s.client_p50_ms, s.client_p99_ms, 40) : Verdict::None};
  pc.total = true;
  rows.push_back(pc);
  LatencyRow sys{QStringLiteral("시스템 추가 지연"), QStringLiteral("rx_us→표시"), QStringLiteral("p95 < 60"), -1, -1, -1,
                 Verdict::None};
  sys.total = true;
  rows.push_back(sys);
  return rows;
}

QString verdictText(Verdict v) {
  switch (v) {
    case Verdict::Ok: return QStringLiteral("목표 안");
    case Verdict::Over: return QStringLiteral("목표 넘음");
    case Verdict::Unknown: return QStringLiteral("판정 보류");
    case Verdict::None: break;
  }
  return kNoValue;
}

video::LatencyStats windowStats(const std::vector<LatencySnapshot>& snaps, qint64 from_us) {
  std::vector<const LatencySnapshot*> in;
  for (const auto& sn : snaps)
    if (sn.t_us >= from_us && sn.s.samples > 0) in.push_back(&sn);
  if (in.empty()) return {};
  video::LatencyStats out = in.back()->s;  // 디코더 · 해상도 · fps 는 마지막 것
  using L = video::LatencyStats;
  auto median = [&](double L::*f) {
    std::vector<double> v;
    for (const auto* sn : in)
      if (sn->s.*f > 0) v.push_back(sn->s.*f);
    return v.empty() ? 0.0 : video::percentile(v, 50);
  };
  auto maxOf = [&](double L::*f) {
    double mx = 0;
    for (const auto* sn : in) mx = std::max(mx, sn->s.*f);
    return mx;
  };
  out.server_p50_ms = median(&L::server_p50_ms);
  out.server_p99_ms = maxOf(&L::server_p99_ms);
  out.client_p50_ms = median(&L::client_p50_ms);
  out.client_p99_ms = maxOf(&L::client_p99_ms);
  out.queue_p50_ms = median(&L::queue_p50_ms);
  out.queue_p99_ms = maxOf(&L::queue_p99_ms);
  out.decode_p50_ms = median(&L::decode_p50_ms);
  out.decode_p99_ms = maxOf(&L::decode_p99_ms);
  out.present_p50_ms = median(&L::present_p50_ms);
  out.present_p99_ms = maxOf(&L::present_p99_ms);
  int server = 0;
  for (const auto* sn : in) server = std::max(server, sn->s.server_samples);
  out.server_samples = server;
  const qint64 shown = static_cast<qint64>(in.back()->s.displayed) - static_cast<qint64>(in.front()->s.displayed);
  out.samples = in.size() > 1 && shown > 0 ? static_cast<int>(shown) : in.back()->s.samples;
  return out;
}

QString msText(double ms) { return ms < 0 ? kNoValue : QString::number(ms, 'f', ms < 10 ? 1 : 0); }

// ---------------------------------------------------------------- 시스템 상태

HealthInfo healthFromJson(const json& body) {
  HealthInfo h;
  h.kcrypto_state = str(body, "kcrypto_state");
  h.cameras = num<int>(body, "cameras").value_or(-1);
  h.recording = num<int>(body, "recording").value_or(-1);
  h.role = str(body, "role");
  h.epoch = num<qint64>(body, "epoch").value_or(-1);
  if (body.is_object() && body.contains("clock") && body["clock"].is_object()) {
    const json& c = body["clock"];
    h.has_clock = true;
    h.clock_synced = flag(c, "synced");
    h.clock_offset_ms = num<qint64>(c, "offset_ms").value_or(0);
    h.clock_checked_us = num<qint64>(c, "checked_us").value_or(0);
    h.clock_source = str(c, "source");
  }
  h.server = sysmon::fromHealthJson(body);
  return h;
}

bool cryptoOk(const QString& state) { return state == QLatin1String("APPROVED"); }
bool cryptoError(const QString& state) { return state == QLatin1String("ERROR"); }

std::vector<IntegrityRow> integrityFromTimeline(const json& body, const IntegrityOptions& opt) {
  std::vector<IntegrityRow> problems, fine;
  if (!body.is_object() || !body.contains("cameras") || !body["cameras"].is_array()) return {};
  const qint64 to_us = opt.from_us + opt.cell_us * opt.cells;
  for (const json& cam : body["cameras"]) {
    IntegrityRow row;
    row.camera = str(cam, "id");
    std::vector<std::pair<qint64, qint64>> spans;
    if (cam.contains("spans") && cam["spans"].is_array())
      for (const json& s : cam["spans"])
        if (s.is_array() && s.size() >= 2 && s[0].is_number() && s[1].is_number())
          spans.emplace_back(s[0].get<qint64>(), s[1].get<qint64>());
    std::sort(spans.begin(), spans.end());
    std::vector<std::pair<qint64, qint64>> untrusted;
    if (cam.contains("untrusted") && cam["untrusted"].is_array())
      for (const json& s : cam["untrusted"])
        if (s.is_array() && s.size() >= 2 && s[0].is_number() && s[1].is_number())
          untrusted.emplace_back(s[0].get<qint64>(), s[1].get<qint64>());
    if (spans.empty()) {
      row.cells.assign(opt.cells, Cell::NoRecording);
      for (int i = 0; i < opt.cells; ++i)
        if (opt.from_us + opt.cell_us * i >= opt.now_us) row.cells[i] = Cell::Future;
      fine.push_back(std::move(row));
      continue;
    }
    const qint64 judged_to = std::min(to_us, opt.now_us - opt.grace_us);
    for (int i = 0; i < opt.cells; ++i) {
      const qint64 lo = opt.from_us + opt.cell_us * i;
      const qint64 hi = std::min(lo + opt.cell_us, judged_to);
      if (lo >= judged_to) {
        row.cells.push_back(Cell::Future);
        continue;
      }
      qint64 covered = 0, cursor = lo;
      for (const auto& [b, e] : spans) {
        const qint64 cb = std::max(b, cursor), ce = std::min(e, hi);
        if (ce > cb) {
          covered += ce - cb;
          cursor = ce;
        }
      }
      const qint64 gap = (hi - lo) - covered;
      const bool is_gap = gap > opt.tolerance_us;
      const bool low = std::any_of(untrusted.begin(), untrusted.end(),
                                   [&](const auto& u) { return u.first < hi && u.second > lo; });
      row.cells.push_back(is_gap ? Cell::Gap : low ? Cell::Untrusted : Cell::Ok);
      if (is_gap) row.gap_us += gap;
    }
    // 마지막 구간이 판정 끝보다 일찍 끝났으면 공백이 지금도 이어진다
    row.ongoing = spans.back().second + opt.tolerance_us < judged_to;
    (row.problem() ? problems : fine).push_back(std::move(row));
  }
  // 지금 이어지는 공백이 먼저, 그다음 공백이 큰 순
  std::stable_sort(problems.begin(), problems.end(), [](const IntegrityRow& a, const IntegrityRow& b) {
    if (a.ongoing != b.ongoing) return a.ongoing;
    return a.gap_us > b.gap_us;
  });
  problems.insert(problems.end(), std::make_move_iterator(fine.begin()), std::make_move_iterator(fine.end()));
  return problems;
}

QString gapText(qint64 gap_us, bool ongoing) {
  const double s = gap_us / 1e6;
  QString t;
  if (s < 60) t = s < 10 && s > 0 ? QStringLiteral("%1초").arg(s, 0, 'f', 1) : QStringLiteral("%1초").arg(std::lround(s));
  else t = QStringLiteral("%1분").arg(std::lround(s / 60));
  return ongoing ? t + QStringLiteral("+") : t;
}

namespace {

bool noRecording(const IntegrityRow& r) {
  return std::all_of(r.cells.begin(), r.cells.end(), [](Cell c) { return c == Cell::NoRecording || c == Cell::Future; });
}

void sortRows(std::vector<IntegrityRow>& rows) {
  std::stable_sort(rows.begin(), rows.end(), [](const IntegrityRow& a, const IntegrityRow& b) {
    if (a.problem() != b.problem()) return a.problem();
    if (!a.problem()) return false;
    if (a.ongoing != b.ongoing) return a.ongoing;
    return a.gap_us > b.gap_us;
  });
}

}  // namespace

void applyCryptoStop(std::vector<IntegrityRow>& rows, const IntegrityOptions& opt, qint64 since_us) {
  if (opt.cell_us <= 0) return;
  const qint64 idx = (opt.now_us - opt.from_us) / opt.cell_us;
  const qint64 stopped = std::max<qint64>(0, opt.now_us - since_us);
  for (IntegrityRow& r : rows) {
    if (noRecording(r)) continue;
    if (idx >= 0 && idx < static_cast<qint64>(r.cells.size())) r.cells[idx] = Cell::Gap;
    if (!r.ongoing) r.gap_us += std::max<qint64>(stopped, 1);
    r.ongoing = true;
  }
  sortRows(rows);
}

int recordingRows(const std::vector<IntegrityRow>& rows) {
  return static_cast<int>(std::count_if(rows.begin(), rows.end(), [](const IntegrityRow& r) { return !noRecording(r); }));
}

// ---------------------------------------------------------------- 이중화

QString shortNodeName(const QString& name) {
  static const QRegularExpression re(QStringLiteral("^node[-_ ]?(.+)$"), QRegularExpression::CaseInsensitiveOption);
  const auto m = re.match(name);
  return m.hasMatch() ? m.captured(1) : name;
}

namespace {

QString roleWord(const QString& role) {
  if (role == QLatin1String("active")) return QStringLiteral("Active");
  if (role == QLatin1String("standby")) return QStringLiteral("Standby");
  if (role.isEmpty()) return QStringLiteral("?");
  return role.left(1).toUpper() + role.mid(1);
}

QString nodeName(const json& n) {
  QString name = str(n, "name");
  if (name.isEmpty()) name = str(n, "node");
  return name;
}

QString nodeLabel(const json& n) { return shortNodeName(nodeName(n)); }

}  // namespace

ClusterBrief clusterBrief(const json& status, qint64 now_us) {
  ClusterBrief b;
  if (!status.is_object() || str(status, "role").isEmpty()) return b;
  b.valid = true;
  b.self_node = nodeName(status);
  QStringList nodes{QStringLiteral("%1 %2").arg(nodeLabel(status), roleWord(str(status, "role")))};
  bool peer_late = false;
  if (status.contains("peers") && status["peers"].is_array())
    for (const json& p : status["peers"]) {
      if (!p.is_object()) continue;
      if (b.peer_node.isEmpty()) b.peer_node = nodeName(p);
      nodes << QStringLiteral("%1 %2").arg(nodeLabel(p), roleWord(str(p, "role")));
      const qint64 ok = num<qint64>(p, "last_ok_us").value_or(0);
      const bool late = ok > 0 && now_us - ok > 3'000'000;
      peer_late = peer_late || late;
      const bool promotable = !(p.contains("can_promote") && p["can_promote"].is_boolean() && !p["can_promote"].get<bool>());
      if (str(p, "role") == QLatin1String("standby") && !late && promotable && !b.standby_ready) {
        b.standby_ready = true;
        b.standby_name = nodeLabel(p);
        b.peer_node = nodeName(p);
      }
    }
  b.value = nodes.join(QStringLiteral(" · "));
  QStringList d;
  const json repl = status.contains("replication") && status["replication"].is_object() ? status["replication"] : json();
  // replication{lag_seq, error} 는 이 노드가 Active 를 따라 복제하는 상태 — Standby · syncing 에서만 뜻이 있다(Active 에서는 0 이거나
  // 승격 전 낡은 값). Active 에서는 oplog_seq − peers[].acked_seq(가장 뒤처진 Standby)로 본다(U-046 S18 · t183 a392 리뷰 M1).
  const bool active = str(status, "role") == QLatin1String("active");
  if (const auto lag = num<double>(repl, "lag_ms")) {
    d << QStringLiteral("복제 지연 %1초").arg(*lag / 1000.0, 0, 'f', 1);
    b.warn = b.warn || *lag > 10'000;
  } else if (nodes.size() < 2) {
    d << QStringLiteral("대기 노드 없음");
  } else if (active) {
    std::optional<qint64> worst;
    const auto head = num<qint64>(status, "oplog_seq");
    if (head && status.contains("peers") && status["peers"].is_array())
      for (const json& p : status["peers"])
        // acked_seq < 0 = 그 피어가 아직 롱 폴링하지 않았다(서버 −1) — 셀 수 없다(큰 거짓 지연 수를 보이지 않게)
        if (const auto acked = num<qint64>(p, "acked_seq"); acked && *acked >= 0 && str(p, "role") != QLatin1String("active"))
          worst = std::max(worst.value_or(0), *head - *acked);
    if (worst) {
      d << QStringLiteral("Standby 복제 지연 %1건").arg(*worst);
      b.warn = b.warn || *worst > 1000;
    } else {
      d << QStringLiteral("지연 정보 없음");
    }
  } else {
    if (const auto seq = num<qint64>(repl, "lag_seq")) {
      d << QStringLiteral("복제 지연 %1건").arg(*seq);
      b.warn = b.warn || *seq > 1000;
    } else {
      d << QStringLiteral("지연 정보 없음");
    }
    if (const QString err = str(repl, "error"); !err.isEmpty()) {
      d << QStringLiteral("복제 오류 ") + err;
      b.warn = true;
    }
  }
  if (status.contains("witness_reach") && status["witness_reach"].is_object()) {
    bool all = true;
    for (const auto& el : status["witness_reach"].items()) all = all && el.value().is_boolean() && el.value().get<bool>();
    d << (all ? QStringLiteral("증인 정상") : QStringLiteral("증인 닿지 않음"));
    b.warn = b.warn || !all;
  } else if (str(status, "witness").isEmpty()) {
    d << QStringLiteral("증인 없음");
  }
  if (peer_late) {
    d << QStringLiteral("상대 응답 늦음");
    b.warn = true;
  }
  b.detail = d.join(QStringLiteral(" · "));
  return b;
}

// ---------------------------------------------------------------- 카메라 연결 · 시계

CameraLink cameraLink(const QString& camera, const CameraDiag& d, qint64 day_start_us) {
  CameraLink l;
  l.camera = camera;
  l.state = d.record.state;
  l.skew_ms = d.record.clock_skew_ms;
  const auto& at = d.record.attempts;
  for (size_t i = 0; i < at.size(); ++i) {
    const AttemptRow r = summarizeAttempt(at[i], i + 1 == at.size());
    if (r.at_us >= day_start_us && isBad(r.result)) ++l.drops_today;
    if (r.result != AttemptResult::Failed && isFastPath(at[i]) && r.first_keyframe_ms >= 0) l.fast_ms.push_back(r.first_keyframe_ms);
  }
  return l;
}

LinkSummary summarizeLinks(const std::vector<CameraLink>& links) {
  LinkSummary s;
  double sum = 0;
  int n = 0;
  for (const auto& l : links) {
    ++s.total;
    if (l.state == QLatin1String("streaming")) ++s.connected;
    s.drops_today += l.drops_today;
    for (qint64 ms : l.fast_ms) {
      sum += double(ms);
      s.fast_max_ms = std::max(s.fast_max_ms, double(ms));
      ++n;
    }
  }
  if (n > 0) s.fast_avg_ms = sum / n;
  return s;
}

QString expectedSwitchGap(const LinkSummary& s) {
  if (s.fast_avg_ms < 0) return {};
  const double lo = 0.3 + s.fast_avg_ms / 1000.0, hi = 1.0 + std::max(s.fast_avg_ms, s.fast_max_ms) / 1000.0;
  return QStringLiteral("예상 공백 약 %1~%2초").arg(lo, 0, 'f', 1).arg(hi, 0, 'f', 1);
}

bool skewAlert(qint64 skew_ms) { return std::llabs(skew_ms) > kSkewWarnMs; }

}  // namespace nvr::client::screens::health
