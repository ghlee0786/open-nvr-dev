#include "screens/export/export_logic.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QLocale>

#include "common/json_util.h"
#include "nvrcore/dto.h"

namespace nvr::client::screens::exporting {

using nlohmann::json;

namespace {

QList<Range> rangesFromJson(const json& j) {
  QList<Range> out;
  if (!j.is_array()) return out;
  for (const json& r : j)
    if (r.is_array() && r.size() == 2 && r[0].is_number() && r[1].is_number())
      out << Range{r[0].get<qint64>(), r[1].get<qint64>()};
  return out;
}

qint64 total(const QList<Range>& rs) {
  qint64 t = 0;
  for (const Range& r : rs) t += std::max<qint64>(0, r.second - r.first);
  return t;
}

QString str(const json& j, const char* key) { return j.contains(key) && j[key].is_string() ? qs(j[key].get<std::string>()) : QString(); }
qint64 i64(const json& j, const char* key) { return j.contains(key) && j[key].is_number() ? j[key].get<qint64>() : 0; }

QStringList strings(const json& j) {
  QStringList out;
  if (j.is_array())
    for (const json& s : j)
      if (s.is_string()) out << qs(s.get<std::string>());
  return out;
}

qint64 variantUs(const QVariantMap& args, const char* a, const char* b) {
  const QString ka = QString::fromLatin1(a), kb = QString::fromLatin1(b);
  return args.contains(ka) ? args.value(ka).toLongLong() : args.value(kb).toLongLong();
}

}  // namespace

OpenArgs openArgsFromVariant(const QVariantMap& args) {
  OpenArgs o;
  o.cameras = args.value(QStringLiteral("cameras")).toStringList();
  if (o.cameras.isEmpty() && args.contains(QStringLiteral("camera"))) o.cameras << args.value(QStringLiteral("camera")).toString();
  o.cameras.removeAll(QString());
  o.cameras.removeDuplicates();
  o.from_us = variantUs(args, "from_us", "start_us");
  o.to_us = variantUs(args, "to_us", "end_us");
  if (o.to_us < o.from_us) std::swap(o.from_us, o.to_us);
  o.reason = args.value(QStringLiteral("reason")).toString();
  o.request = args.value(QStringLiteral("request")).toString();
  return o;
}

QList<CameraInfo> camerasFromJson(const json& j) {
  QList<CameraInfo> out;
  const json& arr = j.is_object() && j.contains("items") ? j["items"] : j;
  if (!arr.is_array()) return out;
  for (const json& c : arr) {
    if (!c.is_object()) continue;
    CameraInfo ci;
    ci.id = str(c, "id");
    if (ci.id.isEmpty()) continue;
    ci.name = str(c, "name");
    if (ci.name.isEmpty()) ci.name = ci.id;
    ci.region = str(c, "region_id");
    if (c.contains("effective_perms") && c["effective_perms"].is_number())
      ci.can_export = (static_cast<uint32_t>(c["effective_perms"].get<int64_t>()) & nvr::perm::EXPORT) != 0;
    ci.dual = c.contains("recording") && c["recording"].is_object() && c["recording"].value("dual_record", false);
    out << ci;
  }
  return out;
}

qint64 Estimate::bytes() const {
  qint64 b = 0;
  for (const CameraEstimate& c : cameras) b += c.bytes;
  return b;
}

int Estimate::files() const {
  int n = 0;
  for (const CameraEstimate& c : cameras) n += c.files;
  return n;
}

int Estimate::gapCount() const {
  int n = 0;
  for (const CameraEstimate& c : cameras) n += c.gaps.size();
  return n;
}

json estimateBody(const QStringList& cameras, qint64 from_us, qint64 to_us, const QString& stream) {
  json cams = json::array();
  for (const QString& c : cameras) cams.push_back(ss(c));
  return {{"cameras", cams}, {"from_us", from_us}, {"to_us", to_us}, {"stream", ss(stream)}};
}

Estimate estimateFromJson(const json& j) {
  Estimate e;
  // 계약은 "카메라별" — 서버가 {cameras:[{camera,…}]} 로도, {<id>: {…}} 로도 줄 수 있어 둘 다 읽는다
  auto one = [](const QString& id, const json& c) {
    CameraEstimate ce;
    ce.camera = id.isEmpty() ? str(c, "camera") : id;
    ce.recorded_us = i64(c, "recorded_us");
    ce.gaps = rangesFromJson(c.value("gaps", json()));
    ce.forbidden = rangesFromJson(c.value("forbidden", json()));
    ce.other_node = rangesFromJson(c.value("other_node", json()));
    ce.bytes = i64(c, "bytes");
    ce.files = static_cast<int>(i64(c, "files"));
    return ce;
  };
  if (j.is_object() && j.contains("cameras") && j["cameras"].is_array()) {
    for (const json& c : j["cameras"])
      if (c.is_object()) e.cameras << one({}, c);
  } else if (j.is_array()) {
    for (const json& c : j)
      if (c.is_object()) e.cameras << one({}, c);
  } else if (j.is_object()) {
    for (auto it = j.begin(); it != j.end(); ++it)
      if (it.value().is_object()) e.cameras << one(qs(it.key()), it.value());
  }
  return e;
}

QString laneSummary(const CameraEstimate& c) {
  QStringList parts{durationLabel(c.recorded_us)};
  if (!c.gaps.isEmpty()) parts << QStringLiteral("공백 %1").arg(c.gaps.size());
  if (!c.forbidden.isEmpty()) parts << QStringLiteral("권한 밖 %1").arg(durationLabel(total(c.forbidden)));
  if (!c.other_node.isEmpty()) parts << QStringLiteral("다른 노드 %1").arg(durationLabel(total(c.other_node)));
  if (c.gaps.isEmpty() && c.forbidden.isEmpty() && c.other_node.isEmpty()) parts << QStringLiteral("공백 없음");
  return parts.join(QStringLiteral(" · "));
}

QString estimateWarning(const Estimate& e) {
  int gaps = 0;
  qint64 forbidden = 0, other = 0;
  for (const CameraEstimate& c : e.cameras) {
    gaps += c.gaps.size();
    forbidden += total(c.forbidden);
    other += total(c.other_node);
  }
  QStringList parts;
  if (gaps) parts << QStringLiteral("공백 %1곳에서 파일이 나뉩니다").arg(gaps);
  if (forbidden) parts << QStringLiteral("권한 밖 %1 은 빠집니다").arg(durationLabel(forbidden));
  if (other) parts << QStringLiteral("다른 노드 %1 은 그 노드가 만듭니다").arg(durationLabel(other));
  return parts.join(QStringLiteral(" · "));
}

QString formatId(Format f) { return f == Format::NvbPlayer ? QStringLiteral("nvb_player") : QStringLiteral("mp4"); }

QString kindLabel(Kind k) {
  switch (k) {
    case Kind::Investigation: return QStringLiteral("수사기관 제공");
    case Kind::General: return QStringLiteral("일반 반출");
    case Kind::SubjectRequest: return QStringLiteral("정보주체 열람 요구");
  }
  return {};
}

bool needsReencode(const ExportRequest& r) {
  return r.format == Format::Mp4 && (r.mask || r.watermark == Watermark::BurnIn);
}

QString validate(const ExportRequest& r) {
  if (r.cameras.isEmpty()) return QStringLiteral("카메라를 하나 이상 고르세요");
  if (r.to_us <= r.from_us) return QStringLiteral("끝 시각이 시작보다 뒤여야 합니다");
  if (r.to_us - r.from_us > kMaxSpanUs) return QStringLiteral("한 작업은 최대 7일입니다 — 구간을 나눕니다");
  if (r.format == Format::NvbPlayer && r.password.size() < 9)
    return QStringLiteral("내보내기 비밀번호를 9자 이상 넣습니다(받는 쪽에 따로 전달)");
  if (r.reason.trimmed().isEmpty()) return QStringLiteral("반출 사유를 넣습니다(필수 · 반출 대장)");
  return {};
}

json requestBody(const ExportRequest& r) {
  json cams = json::array();
  for (const QString& c : r.cameras) cams.push_back(ss(c));
  static const char* kPurpose[] = {"investigation", "general", "subject_request"};
  json body = {{"kind", r.kind == Kind::SubjectRequest ? "subject_request" : "export"},
               {"origin", ss(r.origin)},
               {"cameras", cams},
               {"from_us", r.from_us},
               {"to_us", r.to_us},
               {"stream", ss(r.stream)},
               {"format", ss(formatId(r.format))},
               {"split_on_gap", r.split_on_gap},
               {"subtitles", r.subtitles},
               {"mask", r.format == Format::Mp4 && r.mask},
               {"purpose", kPurpose[static_cast<int>(r.kind)]},
               {"reason", ss(r.reason.trimmed())}};
  json split = json::object();
  if (r.split_minutes > 0) split["minutes"] = r.split_minutes;
  if (r.split_max_bytes > 0) split["max_bytes"] = r.split_max_bytes;
  body["split"] = split;
  // 원본 형식에는 워터마크 · 가림을 넣을 수 없다(설계 S5-04) — 자막 워터마크도 MP4 트랙이다
  const Watermark wm = r.format == Format::Mp4 ? r.watermark : Watermark::None;
  body["watermark"] = wm == Watermark::BurnIn ? "burn_in" : wm == Watermark::Subtitle ? "subtitle" : "none";
  if (r.format == Format::NvbPlayer) body["password"] = ss(r.password);
  if (r.kind == Kind::SubjectRequest && !r.subject.isEmpty()) body["subject"] = {{"request", ss(r.subject)}};
  return body;
}

int estimatedMinutes(const ExportRequest& r) {
  const double hours = static_cast<double>(std::max<qint64>(0, r.to_us - r.from_us)) / 3600e6 * std::max<qsizetype>(1, r.cameras.size());
  const double m = needsReencode(r) ? hours * 60 * 3 / 8 : hours * 0.6;
  return std::max(1, static_cast<int>(std::lround(m)));
}

QString processingLabel(const ExportRequest& r) {
  if (r.format == Format::NvbPlayer) return QStringLiteral("원본 묶음 · 반출 키로 다시 암호화");
  if (needsReencode(r))
    return QStringLiteral("▲ 재인코딩 필요 · 시간 약 %1분 · 화질 약간 저하").arg(estimatedMinutes(r));
  return QStringLiteral("✓ 리먹스 · 재인코딩 없음");
}

QString processingHead(const ExportRequest& r) {
  if (r.format == Format::NvbPlayer) return QStringLiteral("원본 묶음");
  return needsReencode(r) ? QStringLiteral("▲ 재인코딩 필요") : QStringLiteral("✓ 리먹스 · 재인코딩 없음");
}

QString processingSub(const ExportRequest& r) {
  if (r.format == Format::NvbPlayer) return QStringLiteral("가림 · 워터마크 없음");
  if (needsReencode(r)) return QStringLiteral("시간 약 %1분 · 화질 약간 저하").arg(estimatedMinutes(r));
  return QStringLiteral("원본 화질 · 약 %1분").arg(estimatedMinutes(r));
}

QString processingSummary(const ExportRequest& r) {
  if (r.format == Format::NvbPlayer) return QStringLiteral("원본 묶음");
  return QStringLiteral("%1 · 약 %2분").arg(needsReencode(r) ? QStringLiteral("재인코딩") : QStringLiteral("리먹스")).arg(estimatedMinutes(r));
}

QString fileNamePreview(const QString& camera_name, qint64 from_us, qint64 to_us, Format f, const QTimeZone& zone) {
  const QDateTime a = QDateTime::fromMSecsSinceEpoch(from_us / 1000, zone), b = QDateTime::fromMSecsSinceEpoch(to_us / 1000, zone);
  if (f == Format::NvbPlayer) return QStringLiteral("NVRExport_%1_xxxxxxxx.zip").arg(a.toString(QStringLiteral("yyyyMMdd")));
  QString name = camera_name;
  name.remove(QLatin1Char(' '));
  return QStringLiteral("%1_%2_%3-%4.mp4")
      .arg(name, a.toString(QStringLiteral("yyyyMMdd")), a.toString(QStringLiteral("HHmmss")), b.toString(QStringLiteral("HHmmss")));
}

ExportJob jobFromJson(const json& j) {
  ExportJob job;
  if (!j.is_object()) return job;
  job.id = str(j, "id");
  job.kind = str(j, "kind");
  job.origin = str(j, "origin");
  job.state = str(j, "state");
  job.progress = j.contains("progress") && j["progress"].is_number() ? std::clamp(j["progress"].get<double>(), 0.0, 1.0) : 0.0;
  job.created_by = str(j, "created_by");
  job.created_us = i64(j, "created_us");
  job.expires_us = i64(j, "expires_us");
  job.error = j.contains("error") && j["error"].is_object() ? str(j["error"], "message") : str(j, "error");
  job.ledger_state = str(j, "ledger_state");
  if (j.contains("excluded") && j["excluded"].is_array())
    for (const json& e : j["excluded"])
      if (e.is_object()) job.excluded << Excluded{str(e, "camera"), str(e, "why"), rangesFromJson(e.value("ranges", json()))};
  if (j.contains("files") && j["files"].is_array())
    for (const json& f : j["files"]) {
      if (!f.is_object()) continue;
      ExportFile ef;
      ef.n = static_cast<int>(i64(f, "n"));
      ef.name = str(f, "name");
      ef.camera = str(f, "camera");
      ef.from_us = i64(f, "from_us");
      ef.to_us = i64(f, "to_us");
      ef.bytes = i64(f, "bytes");
      ef.sha256 = str(f, "sha256").toLower();
      ef.ready = f.value("ready", false);
      job.files << ef;
    }
  job.cameras = strings(j.value("cameras", json()));
  job.from_us = i64(j, "from_us");
  job.to_us = i64(j, "to_us");
  job.format = str(j, "format");
  job.reason = str(j, "reason");
  job.due_us = i64(j, "due_us");
  if (!job.due_us && j.contains("subject") && j["subject"].is_object()) job.due_us = i64(j["subject"], "due_us");
  job.purpose = str(j, "purpose");
  job.watermark = str(j, "watermark");
  job.mask = j.contains("mask") && j["mask"].is_boolean() && j["mask"].get<bool>();
  job.approved_by = str(j, "approved_by");
  job.title = str(j, "title");
  job.downloaded_us = i64(j, "downloaded_us");
  if (!job.downloaded_us) job.downloaded_us = i64(j, "delivered_us");
  return job;
}

bool expectsApproval(const ExportRequest& r) { return r.format == Format::Mp4; }

QList<ExportJob> jobsFromJson(const json& j) {
  const json& arr = j.is_object() && j.contains("items") ? j["items"] : j;
  QList<ExportJob> out;
  if (arr.is_array())
    for (const json& e : arr)
      if (e.is_object()) out << jobFromJson(e);
  return out;
}

bool isFinal(const QString& s) {
  static const QStringList kFinal{QStringLiteral("ready"),     QStringLiteral("partial"),   QStringLiteral("failed"),
                                  QStringLiteral("rejected"),  QStringLiteral("cancelled"), QStringLiteral("expired")};
  return kFinal.contains(s);
}

bool isActive(const QString& s) {
  return s == QLatin1String("awaiting_approval") || s == QLatin1String("queued") || s == QLatin1String("preparing");
}

QString stateLabel(const QString& s, double progress) {
  if (s == QLatin1String("awaiting_approval")) return QStringLiteral("◔ 결재 대기");
  if (s == QLatin1String("queued")) return QStringLiteral("◔ 대기");
  if (s == QLatin1String("preparing")) return QStringLiteral("◔ 준비 %1%").arg(std::lround(progress * 100));
  if (s == QLatin1String("ready")) return QStringLiteral("✓ 준비됨");
  if (s == QLatin1String("partial")) return QStringLiteral("▲ 일부 준비됨");
  if (s == QLatin1String("failed")) return QStringLiteral("✕ 실패");
  if (s == QLatin1String("rejected")) return QStringLiteral("✕ 반려");
  if (s == QLatin1String("cancelled")) return QStringLiteral("✕ 취소됨");
  if (s == QLatin1String("expired")) return QStringLiteral("○ 만료(24시간)");
  return s.isEmpty() ? QStringLiteral("… 요청 중") : s;
}

QStringList stepNames(bool approval) {
  return approval ? QStringList{QStringLiteral("요청"), QStringLiteral("결재"), QStringLiteral("만들기"), QStringLiteral("받기 · 종결")}
                  : QStringList{QStringLiteral("만들기"), QStringLiteral("받기 · 종결")};
}

int currentStep(const ExportJob& j, bool approval, bool downloaded) {
  const int base = approval ? 2 : 0;  // 만들기 단계 번호
  if (j.state.isEmpty()) return 0;
  if (j.state == QLatin1String("awaiting_approval") || j.state == QLatin1String("rejected")) return approval ? 1 : 0;
  if (j.state == QLatin1String("queued") || j.state == QLatin1String("preparing") || j.state == QLatin1String("failed"))
    return base;
  return downloaded ? base + 2 : base + 1;
}

bool matches(const ExportJob& j, RequestFilter f) {
  switch (f) {
    case RequestFilter::All: return true;
    case RequestFilter::Waiting: return j.state == QLatin1String("awaiting_approval");
    case RequestFilter::Subject: return j.kind == QLatin1String("subject_request");
    case RequestFilter::Closed: return j.ledger_state == QLatin1String("closed");
  }
  return true;
}

QString dueLabel(qint64 due_us, qint64 now_us) {
  if (due_us <= 0) return {};
  const qint64 day = 86400LL * 1'000'000;
  // 남은 날을 올림으로 센다(기한 당일 = D-day)
  const qint64 diff = due_us - now_us;
  const qint64 days = diff >= 0 ? (diff + day - 1) / day : -((-diff) / day);
  if (days == 0) return QStringLiteral("D-day");
  return days > 0 ? QStringLiteral("D-%1").arg(days) : QStringLiteral("D+%1").arg(-days);
}

bool isSubject(const ExportJob& j) {
  return j.kind == QLatin1String("subject_request") || j.purpose == QLatin1String("subject_request");
}

QString purposeLabel(const ExportJob& j) {
  if (isSubject(j)) return QStringLiteral("열람 요구");
  if (j.purpose == QLatin1String("investigation")) return QStringLiteral("수사기관 제공");
  return QStringLiteral("일반 반출");
}

QString camerasSummary(const QStringList& names) {
  if (names.isEmpty()) return QStringLiteral("카메라 —");
  if (names.size() == 1) return names.first();
  return QStringLiteral("%1 외 %2").arg(names.first()).arg(names.size() - 1);
}

QString shortRange(qint64 from_us, qint64 to_us, const QTimeZone& zone) {
  if (from_us <= 0 || to_us <= 0) return QStringLiteral("—");
  const QDateTime a = QDateTime::fromMSecsSinceEpoch(from_us / 1000, zone), b = QDateTime::fromMSecsSinceEpoch(to_us / 1000, zone);
  return a.toString(QStringLiteral("MM-dd HH:mm")) + QStringLiteral(" – ") +
         b.toString(a.date() == b.date() ? QStringLiteral("HH:mm") : QStringLiteral("MM-dd HH:mm"));
}

QString jobFormatLabel(const ExportJob& j) {
  if (j.format == QLatin1String("nvb_player")) return QStringLiteral("원본 + 재생기");
  QStringList parts{QStringLiteral("MP4")};
  if (j.mask) parts << QStringLiteral("가림");
  if (j.watermark == QLatin1String("burn_in")) parts << QStringLiteral("워터마크");
  parts << (j.mask || j.watermark == QLatin1String("burn_in") ? QStringLiteral("재인코딩") : QStringLiteral("리먹스"));
  return parts.join(QStringLiteral(" · "));
}

QString requestStateLabel(const ExportJob& j, const QString& approved_here) {
  if (j.ledger_state == QLatin1String("closed")) return QStringLiteral("■ 종결");
  if (j.state == QLatin1String("awaiting_approval")) return QStringLiteral("◔ 결재 대기");
  if (j.state == QLatin1String("rejected")) return QStringLiteral("✕ 반려");
  const QString by = j.approved_by.isEmpty() ? approved_here : j.approved_by;
  const bool alive = j.state == QLatin1String("queued") || j.state == QLatin1String("preparing") || j.state == QLatin1String("ready") ||
                     j.state == QLatin1String("partial");
  if (alive && !by.isEmpty()) return QStringLiteral("✓ 승인 · %1").arg(by);
  return stateLabel(j.state, j.progress);
}

QString jobTitle(const ExportJob& j, const QString& first_camera_name, const QTimeZone& zone) {
  if (!j.title.isEmpty()) return j.title;
  const QString when = j.from_us > 0 ? QDateTime::fromMSecsSinceEpoch(j.from_us / 1000, zone).toString(QStringLiteral("MM-dd HH:mm")) : QString();
  QString fmt = j.format == QLatin1String("nvb_player") ? QStringLiteral("원본") : j.mask ? QStringLiteral("가림 MP4") : QStringLiteral("MP4");
  QString cam = first_camera_name.isEmpty() ? QStringLiteral("카메라") : first_camera_name;
  if (j.cameras.size() > 1) cam += QStringLiteral(" 외 %1").arg(j.cameras.size() - 1);
  return QStringLiteral("%1 %2 · %3").arg(cam, when, fmt).simplified();
}

QString sizeLabel(qint64 bytes) {
  if (bytes <= 0) return QStringLiteral("—");
  return QLocale(QLocale::C).formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

QString durationLabel(qint64 us) {
  const qint64 s = std::max<qint64>(0, us / 1'000'000);
  const qint64 d = s / 86400, h = (s % 86400) / 3600, m = (s % 3600) / 60, sec = s % 60;
  QStringList parts;
  if (d) parts << QStringLiteral("%1일").arg(d);
  if (h) parts << QStringLiteral("%1시간").arg(h);
  if (m) parts << QStringLiteral("%1분").arg(m);
  if (sec && !d && !h) parts << QStringLiteral("%1초").arg(sec);
  return parts.isEmpty() ? QStringLiteral("0초") : parts.join(QLatin1Char(' '));
}

QString speedLabel(double bps) {
  if (bps <= 0) return QStringLiteral("—");
  return QLocale(QLocale::C).formattedDataSize(static_cast<qint64>(bps), 1, QLocale::DataSizeTraditionalFormat) +
         QStringLiteral("/s");
}

QString rangeLabel(qint64 from_us, qint64 to_us, const QTimeZone& zone) {
  if (from_us <= 0 || to_us <= 0) return QStringLiteral("—");
  const QDateTime a = QDateTime::fromMSecsSinceEpoch(from_us / 1000, zone), b = QDateTime::fromMSecsSinceEpoch(to_us / 1000, zone);
  const QString fmt = QStringLiteral("yyyy-MM-dd HH:mm:ss");
  return a.toString(fmt) + QStringLiteral(" ~ ") + b.toString(a.date() == b.date() ? QStringLiteral("HH:mm:ss") : fmt);
}

}  // namespace nvr::client::screens::exporting
