#include "screens/camera_settings/camera_settings_logic.h"

#include <algorithm>
#include <cmath>

#include <QLocale>
#include <QRegularExpression>

#include "common/json_util.h"

namespace nvr::client::screens::camera_settings {

using nlohmann::json;

namespace {

json valueOf(const json& j, const char* key) {
  return j.is_object() && j.contains(key) ? j.at(key) : json();
}

QString str(const json& j, const char* key) {
  const json v = valueOf(j, key);
  return v.is_string() ? qs(v.get<std::string>()) : QString();
}

double num(const json& j, const char* key) {
  const json v = valueOf(j, key);
  return v.is_number() ? v.get<double>() : 0.0;
}

QPointF clamp01(QPointF p) { return {std::clamp(p.x(), 0.0, 1.0), std::clamp(p.y(), 0.0, 1.0)}; }

}  // namespace

Schedule scheduleFromJson(const json& j) {
  Schedule s;
  if (!j.is_object()) return s;
  if (const QString tz = str(j, "tz"); !tz.isEmpty()) s.tz = tz;
  const json week = valueOf(j, "week");
  if (!week.is_array()) return s;
  for (int d = 0; d < kDays && d < static_cast<int>(week.size()); ++d) {
    if (!week[d].is_string()) continue;
    const std::string row = week[d].get<std::string>();
    for (int h = 0; h < kHours && h < static_cast<int>(row.size()); ++h) {
      const char c = row[h];
      s.cells[d * kHours + h] = c == kEvent || c == kNone ? c : kContinuous;
    }
  }
  return s;
}

json scheduleToJson(const Schedule& s) {
  json week = json::array();
  for (int d = 0; d < kDays; ++d) week.push_back(std::string(s.cells.begin() + d * kHours, s.cells.begin() + (d + 1) * kHours));
  return {{"tz", ss(s.tz)}, {"week", week}};
}

QString profileLabel(const json& p) {
  QStringList parts;
  const QString name = str(p, "token");
  parts << (name.isEmpty() ? str(p, "name") : name);
  QString video = str(p, "codec");
  if (num(p, "width") > 0) video += QStringLiteral(" %1×%2").arg(num(p, "width")).arg(num(p, "height"));
  if (!video.trimmed().isEmpty()) parts << video.trimmed();
  if (num(p, "fps") > 0) parts << QStringLiteral("%1fps").arg(num(p, "fps"));
  if (num(p, "bitrate_kbps") > 0)
    parts << QStringLiteral("%1 kbps").arg(QLocale(QLocale::English).toString(static_cast<qlonglong>(num(p, "bitrate_kbps"))));
  if (num(p, "gov") > 0) parts << QStringLiteral("GOP %1").arg(num(p, "gov"));
  return parts.join(QStringLiteral(" · "));
}

const json* findProfile(const json& camera, const QString& token) {
  const json* list = camera.is_object() && camera.contains("media_profiles") ? &camera.at("media_profiles") : nullptr;
  if (!list || !list->is_array() || token.isEmpty()) return nullptr;
  for (const json& p : *list)
    if (str(p, "token") == token) return &p;
  return nullptr;
}

double gopSeconds(const json* profile) {
  if (!profile) return 1.0;
  const double gov = num(*profile, "gov"), fps = num(*profile, "fps");
  return gov > 0 && fps > 0 ? gov / fps : 1.0;
}

SegmentStats segmentStats(int seconds, double gop_s) {
  SegmentStats s;
  s.actual_min = seconds;
  s.actual_max = seconds + gop_s;
  // 평균 길이 = 목표 + GOP 의 절반(다음 I-frame 까지 기다리는 평균)
  s.per_day = static_cast<int>(std::lround(86400.0 / (seconds + gop_s / 2) / 100.0) * 100);
  s.index_mb = s.per_day * 70 / 1e6;
  return s;
}

QString bytesText(double gb) {
  if (gb >= 1000) return QStringLiteral("%1 TB").arg(gb / 1000, 0, 'f', 2);
  return QStringLiteral("%1 GB").arg(gb, 0, 'f', 1);
}

namespace {
double gbPerDay(double kbps) { return kbps * 1000 / 8 * 86400 / 1e9; }
}  // namespace

QString usagePerNode(double kbps, int days) {
  if (kbps <= 0) return QStringLiteral("— · 실측 비트레이트 없음");
  return QStringLiteral("%1/일 · %2일 %3").arg(bytesText(gbPerDay(kbps))).arg(days).arg(bytesText(gbPerDay(kbps) * days));
}

QString usageTotal(double kbps, int days, bool dual) {
  if (kbps <= 0) return QStringLiteral("—");
  const QString total = bytesText(gbPerDay(kbps) * days * (dual ? 2 : 1));
  return dual ? total + QStringLiteral(" · 이중 녹화 ×2") : total;
}

const QStringList& cameraKeys() {
  static const QStringList k = {QStringLiteral("name"),          QStringLiteral("host"),         QStringLiteral("http_port"),
                                QStringLiteral("username"),      QStringLiteral("password"),     QStringLiteral("record_profile"),
                                QStringLiteral("live_profile"),  QStringLiteral("rtsp_transport"), QStringLiteral("allow_basic_auth"),
                                QStringLiteral("fast_start"),    QStringLiteral("ladder_large_record")};
  return k;
}

const QStringList& recordingKeys() {
  static const QStringList k = {QStringLiteral("mode"),         QStringLiteral("schedule"),     QStringLiteral("segment_seconds"),
                                QStringLiteral("pre_event_s"),  QStringLiteral("post_event_s"), QStringLiteral("retention_days"),
                                QStringLiteral("cipher_suite"), QStringLiteral("dual_record"),  QStringLiteral("event_storage")};
  return k;
}

QStringList changedKeys(const json& base, const json& draft) {
  QStringList out;
  for (const QString& k : cameraKeys()) {
    const std::string key = ss(k);
    const json b = valueOf(base, key.c_str()), d = valueOf(draft, key.c_str());
    if (k == QLatin1String("password")) {
      if (d.is_string() && !d.get<std::string>().empty()) out << k;
    } else if (b != d) {
      out << k;
    }
  }
  const json br = valueOf(base, "recording"), dr = valueOf(draft, "recording");
  for (const QString& k : recordingKeys()) {
    const std::string key = ss(k);
    if (valueOf(br, key.c_str()) != valueOf(dr, key.c_str())) out << QStringLiteral("recording.") + k;
  }
  return out;
}

json savePatch(const json& base, const json& draft) {
  json out = json::object();
  bool recording = false;
  for (const QString& k : changedKeys(base, draft)) {
    if (k.startsWith(QLatin1String("recording."))) {
      recording = true;
      continue;
    }
    const std::string key = ss(k);
    out[key] = draft.at(key);
  }
  // 서버는 본문의 최상위 키로 덮으므로 recording 은 통째로 보낸다
  if (recording) out["recording"] = draft.at("recording");
  return out;
}

QString maskKindName(Mask::Kind k) { return k == Mask::Kind::Rect ? QStringLiteral("사각형") : QStringLiteral("다각형"); }

Mask rectMask(const QString& id, const QString& name, QPointF a, QPointF b) {
  a = clamp01(a);
  b = clamp01(b);
  const double l = std::min(a.x(), b.x()), r = std::max(a.x(), b.x());
  const double t = std::min(a.y(), b.y()), btm = std::max(a.y(), b.y());
  return {id, name, Mask::Kind::Rect, {{l, t}, {r, t}, {r, btm}, {l, btm}}};
}

int nextMaskNumber(const std::vector<Mask>& masks) {
  static const QRegularExpression re(QStringLiteral("^마스크 (\\d+)"));
  int n = 0;
  for (const Mask& m : masks)
    if (const auto hit = re.match(m.name); hit.hasMatch()) n = std::max(n, hit.captured(1).toInt());
  return n + 1;
}

json privacyToJson(const PrivacyDraft& d) {
  json masks = json::array();
  for (const Mask& m : d.masks) {
    json pts = json::array();
    for (const QPointF& p : m.points) pts.push_back({p.x(), p.y()});
    masks.push_back({{"id", ss(m.id)}, {"name", ss(m.name)}, {"kind", m.kind == Mask::Kind::Rect ? "rect" : "polygon"},
                     {"points", pts}});
  }
  json out = {{"masks", masks},
              {"scopes", {{"live", d.live}, {"playback", d.playback}, {"export", d.exporting}}},
              {"burn_in", d.burn_in},
              {"live_unmask", d.live_unmask},
              {"resolution_review", nullptr}};
  if (!d.review_from.isEmpty() || !d.review_to.isEmpty())
    out["resolution_review"] = {{"from", ss(d.review_from)}, {"to", ss(d.review_to)}};
  if (!d.preset.isEmpty()) out["preset"] = ss(d.preset);
  return out;
}

PrivacyDraft privacyFromJson(const json& j) {
  PrivacyDraft d;
  if (!j.is_object()) return d;
  const json masks = valueOf(j, "masks");
  if (masks.is_array())
    for (const json& m : masks) {
      Mask mask;
      mask.id = str(m, "id");
      mask.name = str(m, "name");
      mask.kind = str(m, "kind") == QLatin1String("rect") ? Mask::Kind::Rect : Mask::Kind::Polygon;
      const json pts = valueOf(m, "points");
      if (pts.is_array())
        for (const json& p : pts)
          if (p.is_array() && p.size() == 2 && p[0].is_number() && p[1].is_number())
            mask.points.push_back(clamp01({p[0].get<double>(), p[1].get<double>()}));
      if (mask.points.size() >= 3) d.masks.push_back(std::move(mask));
    }
  const json sc = valueOf(j, "scopes");
  auto flag = [&](const char* key, bool def) {
    const json v = valueOf(sc, key);
    return v.is_boolean() ? v.get<bool>() : def;
  };
  d.live = flag("live", d.live);
  d.playback = flag("playback", d.playback);
  d.exporting = flag("export", d.exporting);
  const json burn = valueOf(j, "burn_in");
  d.burn_in = burn.is_boolean() && burn.get<bool>();
  const json lu = valueOf(j, "live_unmask");
  d.live_unmask = lu.is_boolean() && lu.get<bool>();
  const json review = valueOf(j, "resolution_review");
  d.review_from = str(review, "from");
  d.review_to = str(review, "to");
  d.preset = str(j, "preset");
  return d;
}

json ptzToJson(const PtzLimits& p) {
  json presets = json::array();
  for (const QString& t : p.presets) presets.push_back(ss(t));
  json out = {{"pan", {p.pan_min, p.pan_max}}, {"tilt", {p.tilt_min, p.tilt_max}}, {"home_return_s", p.home_return_s},
              {"presets", p.restrict_presets ? presets : json()}};
  if (!p.home_preset.isEmpty()) out["home_preset"] = ss(p.home_preset);
  return out;
}

PtzLimits ptzFromJson(const json& j) {
  PtzLimits p;
  if (!j.is_object()) return p;
  auto range = [&](const char* key, int* lo, int* hi) {
    const json v = valueOf(j, key);
    if (v.is_array() && v.size() == 2 && v[0].is_number() && v[1].is_number()) {
      *lo = v[0].get<int>();
      *hi = v[1].get<int>();
    }
  };
  range("pan", &p.pan_min, &p.pan_max);
  range("tilt", &p.tilt_min, &p.tilt_max);
  p.home_return_s = static_cast<int>(num(j, "home_return_s"));
  p.home_preset = str(j, "home_preset");
  const json presets = valueOf(j, "presets");
  p.restrict_presets = presets.is_array();
  if (presets.is_array())
    for (const json& t : presets)
      if (t.is_string()) p.presets << qs(t.get<std::string>());
  return p;
}

}  // namespace nvr::client::screens::camera_settings
