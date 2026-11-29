#include "screens/audit/audit_logic.h"

#include <algorithm>
#include <map>
#include <set>

#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QUrl>

#include "common/json_util.h"

namespace nvr::client::screens::audit {

using nlohmann::json;

namespace {

const QString kDash = QStringLiteral("—");

QString jstr(const json& j, const char* key) {
  if (!j.is_object() || !j.contains(key)) return {};
  const json& v = j.at(key);
  if (v.is_string()) return qs(v.get<std::string>());
  if (v.is_number_integer()) return QString::number(v.get<qint64>());
  return {};
}

qint64 jnum(const json& j, const char* key, qint64 def = 0) {
  if (!j.is_object() || !j.contains(key)) return def;
  const json& v = j.at(key);
  if (v.is_number_integer()) return v.get<qint64>();
  if (v.is_number()) return static_cast<qint64>(v.get<double>());
  return def;
}

bool jtrue(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j.at(key).is_boolean() && j.at(key).get<bool>();
}

// 첫 번째로 있는 키의 문자열
QString first(const json& j, std::initializer_list<const char*> keys) {
  for (const char* k : keys) {
    const QString v = jstr(j, k);
    if (!v.isEmpty()) return v;
  }
  return {};
}

QDateTime at(qint64 us, const QTimeZone& zone) { return QDateTime::fromMSecsSinceEpoch(us / 1000, zone); }

// 표 시각 "10-23 14:31:02"(캔버스) · 상세 시각 "2026-10-23 14:31:02"(공통 규칙)
QString shortTime(qint64 us, const QTimeZone& zone) {
  return us > 0 ? at(us, zone).toString(QStringLiteral("MM-dd HH:mm:ss")) : kDash;
}
QString fullTime(qint64 us, const QTimeZone& zone) {
  return us > 0 ? at(us, zone).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : kDash;
}

// 구간 "10-23 09:00–09:20"(같은 날) · "10-22 23:50–10-23 00:10"
QString range(qint64 from_us, qint64 to_us, const QTimeZone& zone, bool with_date = true) {
  if (from_us <= 0) return kDash;
  const QDateTime a = at(from_us, zone);
  QString out = a.toString(with_date ? QStringLiteral("MM-dd HH:mm") : QStringLiteral("HH:mm"));
  if (to_us > from_us) {
    const QDateTime b = at(to_us, zone);
    out += QStringLiteral("–") + b.toString(a.date() == b.date() ? QStringLiteral("HH:mm") : QStringLiteral("MM-dd HH:mm"));
  }
  return out;
}

// 시청 시간 "0초" · "6분 40초" · "1시간 05분"
QString duration(qint64 s) {
  if (s < 60) return QStringLiteral("%1초").arg(std::max<qint64>(s, 0));
  if (s < 3600) return QStringLiteral("%1분 %2초").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
  return QStringLiteral("%1시간 %2분").arg(s / 3600).arg((s % 3600) / 60, 2, 10, QLatin1Char('0'));
}

QString who(const AuditRow& r) {
  const QString name = !r.username.isEmpty() ? r.username : !r.user_id.isEmpty() ? r.user_id : QStringLiteral("system");
  return r.ip.isEmpty() ? name : name + QStringLiteral(" · ") + r.ip;
}

QString compactDetail(const json& d) {
  if (d.is_null()) return {};
  if (d.is_string()) return qs(d.get<std::string>());
  if (d.is_object() && d.empty()) return {};
  QString s = qs(d.dump());
  if (s.size() > 400) s = s.left(400) + QStringLiteral("…");
  return s;
}

bool anyFail(const QStringList& cells) {
  return std::any_of(cells.begin(), cells.end(), [](const QString& c) { return c.startsWith(QStringLiteral("✕")); });
}

// 상세 = 캔버스 DCLogic 처럼 열 이름 · 칸 값 그대로(D.cols.map((k, i) => ({k, v: selRow[i] || '—'})))
LedgerRow finish(Tab tab, QStringList cells, const QList<const AuditRow*>& src) {
  LedgerRow out;
  const QStringList cols = tabColumns(tab);
  for (int i = 0; i < cols.size(); ++i) {
    if (i >= cells.size()) cells << QString();
    out.detail << qMakePair(cols[i], cells[i].isEmpty() ? kDash : cells[i]);
    out.detail_tips << QString();
  }
  out.cells = cells;
  for (const AuditRow* r : src) out.seqs << r->seq;
  if (!src.isEmpty()) {
    out.seq = src.front()->seq;
    out.chain = src.front()->chain;
  }
  out.fail = anyFail(cells);
  return out;
}

// ---------------------------------------------------------------- 탭별

LedgerRow logRow(const AuditRow& r, const QTimeZone& zone) {
  QStringList cells{shortTime(r.ts_us, zone),
                    who(r),
                    categoryLabel(r.category),
                    logActionText(r),
                    r.target.isEmpty() ? kDash : r.target,
                    resultLabel(r.result),
                    logReasonText(r)};
  LedgerRow out = finish(Tab::Log, cells, {&r});
  // 상세 값은 표와 같은 글(캔버스) — 전체 시각 · 행위 코드 · detail 원문은 툴팁으로만
  out.detail_tips[0] = fullTime(r.ts_us, zone);
  out.detail_tips[3] = r.action;
  out.detail_tips[6] = compactDetail(r.detail);
  return out;
}

// 바뀐 필드 이름 · 단위(camera.update · retention.change 의 detail.field)
struct FieldName {
  const char* code;
  const char* label;
  const char* unit;
};
const FieldName kFields[] = {{"segment_seconds", "세그먼트 길이", "초"},
                             {"retention_days", "보존 기간", "일"},
                             {"fps", "프레임률", "fps"},
                             {"bitrate_kbps", "비트레이트", "kbps"},
                             {"gop", "GOP", ""}};

QString viaLabel(const QString& via) {
  if (via == QLatin1String("instant_replay")) return QStringLiteral("인스턴트 리플레이(S1)");
  if (via == QLatin1String("alarm")) return QStringLiteral("알람 재생(S16)");
  if (via == QLatin1String("event")) return QStringLiteral("이벤트 재생(S4)");
  if (via == QLatin1String("event_search")) return QStringLiteral("이벤트 검색(S6)");
  if (via == QLatin1String("download_preview")) return QStringLiteral("녹화 다운로드 미리보기(S23)");
  if (via.isEmpty() || via == QLatin1String("normal")) return QStringLiteral("재생(S4)");
  return via;
}

bool viewLedgerAction(const QString& a) { return a == QLatin1String("playback.view") || a == QLatin1String("access.denied"); }

LedgerRow viewRow(const AuditRow& r, const QTimeZone& zone) {
  const json& d = r.detail;
  QString camera = first(d, {"camera_name", "camera", "camera_id"});
  if (camera.isEmpty()) camera = r.target.isEmpty() ? kDash : r.target;
  const qint64 from = jnum(d, "from_us", jnum(d, "start_us")), to = jnum(d, "to_us", jnum(d, "end_us"));
  qint64 watched = jnum(d, "watched_s", jnum(d, "duration_s", -1));
  if (watched < 0 && jnum(d, "watched_ms", -1) >= 0) watched = jnum(d, "watched_ms") / 1000;
  const bool denied = r.result != QLatin1String("ok");
  QString result = r.result == QLatin1String("ok") ? QStringLiteral("✓ 완료")
                   : r.result == QLatin1String("denied") ? QStringLiteral("✕ 거부")
                                                         : QStringLiteral("✕ 실패");
  QStringList cells{shortTime(r.ts_us, zone), who(r), camera, range(from, to, zone),
                    denied ? QStringLiteral("0초") : watched >= 0 ? duration(watched) : kDash,
                    viaLabel(jstr(d, "via")), result};
  LedgerRow out = finish(Tab::View, cells, {&r});
  out.detail_tips[6] = reasonLabel(r.reason);
  return out;
}

QString exportKey(const AuditRow& r) {
  const QString k = first(r.detail, {"job", "export_id", "id"});
  return k.isEmpty() ? r.target : k;
}

QString kindLabel(const json& d) {
  const QString kind = jstr(d, "kind");
  if (kind == QLatin1String("subject_request")) return QStringLiteral("정보주체 열람 요구");
  if (kind == QLatin1String("download")) return QStringLiteral("녹화 다운로드");
  const QString purpose = jstr(d, "purpose");
  return purpose.isEmpty() ? QStringLiteral("내보내기") : purpose;
}

QString camerasOf(const json& d) {
  QStringList names;
  for (const char* key : {"camera_names", "cameras"}) {
    if (d.is_object() && d.contains(key) && d.at(key).is_array()) {
      for (const json& c : d.at(key)) {
        if (c.is_string()) names << qs(c.get<std::string>());
        else if (c.is_object()) names << first(c, {"name", "id"});
      }
      if (!names.isEmpty()) break;
    }
  }
  if (names.isEmpty()) {
    const QString one = first(d, {"camera_name", "camera"});
    if (!one.isEmpty()) names << one;
  }
  if (names.isEmpty()) return {};
  return names.size() == 1 ? names.front() : QStringLiteral("%1 외 %2").arg(names.front()).arg(names.size() - 1);
}

QString formatLabel(const QString& f) {
  if (f == QLatin1String("nvb") || f == QLatin1String("nvb_player") || f == QLatin1String("encrypted"))
    return QStringLiteral("암호화 원본");
  if (f == QLatin1String("mp4")) return QStringLiteral("MP4");
  return f;
}

LedgerRow exportRow(const QList<const AuditRow*>& group, const QTimeZone& zone, qint64 now_us) {
  // group 은 최근 것부터
  const AuditRow* create = nullptr;
  const AuditRow *approve = nullptr, *reject = nullptr, *download = nullptr, *close = nullptr, *cancel = nullptr,
                 *expire = nullptr;
  for (const AuditRow* r : group) {
    const QString& a = r->action;
    if (a == QLatin1String("export.create")) create = r;
    else if (a == QLatin1String("export.approve") && !approve) approve = r;
    else if (a == QLatin1String("export.reject") && !reject) reject = r;
    else if (a == QLatin1String("export.download") && !download) download = r;
    else if (a == QLatin1String("export.close") && !close) close = r;
    else if (a == QLatin1String("export.cancel") && !cancel) cancel = r;
    else if (a == QLatin1String("export.expire") && !expire) expire = r;
  }
  const AuditRow* base = create ? create : group.back();
  const json& d = base->detail;

  QString who_text = base->username.isEmpty() ? QStringLiteral("system") : base->username;
  if (reject) who_text += QStringLiteral(" · 반려 ") + reject->username;
  else if (approve) who_text += QStringLiteral(" · 승인 ") + approve->username;

  QString state;
  if (reject) state = QStringLiteral("✕ 반려");
  else if (base->result == QLatin1String("denied")) state = QStringLiteral("✕ 거부");
  else if (base->result == QLatin1String("failed")) state = QStringLiteral("✕ 실패");
  else if (close) state = QStringLiteral("✓ 종결");
  else if (download) state = QStringLiteral("✓ 제공됨");
  else if (cancel) state = QStringLiteral("○ 취소");
  else if (expire) state = QStringLiteral("○ 만료");
  else if (approve) state = QStringLiteral("✓ 승인");
  else if (jtrue(d, "approval_required")) {
    state = QStringLiteral("! 결재 대기");
    who_text += QStringLiteral(" · 결재 대기");
    const qint64 due = jnum(d, "due_us");
    if (due > 0) {
      const qint64 now = now_us > 0 ? now_us : QDateTime::currentMSecsSinceEpoch() * 1000;
      const qint64 days = at(now, zone).date().daysTo(at(due, zone).date());
      state += QStringLiteral(" · D-%1").arg(std::max<qint64>(days, 0));
    }
  } else {
    state = QStringLiteral("◔ 준비");
  }

  QString target = camerasOf(d);
  const qint64 from = jnum(d, "from_us"), to = jnum(d, "to_us");
  if (from > 0) {
    const bool same_day = at(from, zone).date() == at(base->ts_us, zone).date();
    const QString r = range(from, to, zone, !same_day);
    target = target.isEmpty() ? r : target + QStringLiteral(" · ") + r;
  }
  if (target.isEmpty()) target = base->target.isEmpty() ? kDash : base->target;

  QStringList note;
  const QString sha = download ? first(download->detail, {"sha256"}) : QString();
  if (!sha.isEmpty()) note << QStringLiteral("SHA-256 ") + shortHash(sha);
  const QString fmt = formatLabel(jstr(d, "format"));
  if (!fmt.isEmpty()) note << fmt;
  if (jtrue(d, "mask")) note << QStringLiteral("마스킹");
  if (reject && !reject->reason.isEmpty()) note << reject->reason;

  QString number = first(d, {"number"});
  if (number.isEmpty()) number = exportKey(*base);
  QStringList cells{shortTime(base->ts_us, zone), number, kindLabel(d), who_text, target, state, note.join(QStringLiteral(" · "))};
  LedgerRow out = finish(Tab::Export, cells, group);
  if (!base->reason.isEmpty()) out.detail_tips[2] = QStringLiteral("반출 사유: ") + base->reason;
  return out;
}

LedgerRow snapshotRow(const AuditRow& r, const QTimeZone& zone) {
  QString state = r.result == QLatin1String("ok") ? QStringLiteral("✓ 저장됨") : resultLabel(r.result);
  QString camera = first(r.detail, {"camera_name", "camera"});
  if (camera.isEmpty()) camera = r.target.isEmpty() ? kDash : r.target;
  QStringList cells{shortTime(r.ts_us, zone), QString::number(r.seq), QStringLiteral("스냅샷 저장"),
                    r.username.isEmpty() ? QStringLiteral("system") : r.username, camera, state, r.reason};
  return finish(Tab::Export, cells, {&r});
}

QString destroyDay(const AuditRow& r, const QTimeZone& zone) {
  QString day = jstr(r.detail, "day");
  if (day.isEmpty()) {
    const qint64 start = jnum(r.detail, "start_us");
    if (start > 0) day = at(start, zone).date().toString(QStringLiteral("yyyy-MM-dd"));
  }
  if (day.isEmpty()) {
    static const QRegularExpression re(QStringLiteral("(\\d{4}-\\d{2}-\\d{2})"));
    const auto m = re.match(r.target);
    if (m.hasMatch()) day = m.captured(1);
  }
  return day.isEmpty() ? kDash : day;
}

QString destroyReason(const QString& code) {
  if (code == QLatin1String("capacity") || code == QLatin1String("volume_full")) return QStringLiteral("용량 부족 선삭제");
  if (code == QLatin1String("manual")) return QStringLiteral("수동 삭제");
  if (code == QLatin1String("camera_deleted")) return QStringLiteral("카메라 삭제");
  return {};
}

LedgerRow destroyRow(const QString& day, const QList<const AuditRow*>& group, const QTimeZone& zone) {
  std::set<QString> cameras;
  qint64 files = 0, deks = 0, failed = 0, excluded = 0, first_us = 0;
  // 잠금 제외 수는 「그 카메라의 지금 수」(서버가 바뀔 때만 냄) — 더하지 않고 카메라마다 그날 마지막 값(t17t K9 MINOR)
  std::map<QString, std::pair<qint64, qint64>> locked;  // 카메라 → (ts_us, n)
  QStringList notes;
  for (const AuditRow* r : group) {
    const QString cam = first(r->detail, {"camera", "cam", "camera_id"});
    if (!cam.isEmpty()) cameras.insert(cam);
    if (r->result != QLatin1String("ok")) ++failed;
    if (r->action == QLatin1String("rec.delete")) files += std::max<qint64>(jnum(r->detail, "files", 1), 0);
    if (r->action == QLatin1String("crypto.shred") && r->result == QLatin1String("ok")) ++deks;
    if (r->detail.is_object() && (r->detail.contains("excluded_locked") || r->detail.contains("excluded"))) {
      auto& [ts, n] = locked[cam];
      if (ts == 0 || r->ts_us >= ts) {
        ts = r->ts_us;
        n = jnum(r->detail, "excluded_locked", jnum(r->detail, "excluded"));
      }
    }
    if (first_us == 0 || r->ts_us < first_us) first_us = r->ts_us;
    const QString why = destroyReason(r->reason);
    if (!why.isEmpty() && !notes.contains(why)) notes << why;
  }
  for (const auto& [cam, v] : locked) excluded += v.second;
  if (excluded > 0) notes.prepend(QStringLiteral("보존 잠금 %1건 제외").arg(excluded));
  const QString result = failed ? QStringLiteral("✕ 실패 %1건").arg(failed) : QStringLiteral("✓ 완료");
  QStringList cells{shortTime(first_us, zone), day,
                    cameras.empty() ? kDash : QStringLiteral("%1대").arg(cameras.size()),
                    groupNumber(files), groupNumber(deks), result, notes.join(QStringLiteral(" · "))};
  return finish(Tab::Destroy, cells, group);
}

}  // namespace

// ---------------------------------------------------------------- 탭

QString tabId(Tab t) {
  switch (t) {
    case Tab::View: return QStringLiteral("view");
    case Tab::Export: return QStringLiteral("exp");
    case Tab::Destroy: return QStringLiteral("del");
    case Tab::Log: break;
  }
  return QStringLiteral("log");
}

QString tabLabel(Tab t) {
  switch (t) {
    case Tab::View: return QStringLiteral("열람 대장");
    case Tab::Export: return QStringLiteral("반출 대장");
    case Tab::Destroy: return QStringLiteral("파기 대장");
    case Tab::Log: break;
  }
  return QStringLiteral("감사 로그");
}

QStringList tabColumns(Tab t) {
  switch (t) {
    case Tab::View:
      return {QStringLiteral("시작"), QStringLiteral("사용자 · 위치"), QStringLiteral("카메라"), QStringLiteral("본 구간"),
              QStringLiteral("시청 시간"), QStringLiteral("경로"), QStringLiteral("결과")};
    case Tab::Export:
      return {QStringLiteral("요청 시각"), QStringLiteral("번호"), QStringLiteral("유형"), QStringLiteral("요청 · 승인"),
              QStringLiteral("대상"), QStringLiteral("상태"), QStringLiteral("해시 · 비고")};
    case Tab::Destroy:
      return {QStringLiteral("실행 시각"), QStringLiteral("대상 날짜"), QStringLiteral("카메라"), QStringLiteral("파일"),
              QStringLiteral("DEK 삭제"), QStringLiteral("결과"), QStringLiteral("비고")};
    case Tab::Log: break;
  }
  return {QStringLiteral("시각"), QStringLiteral("사용자 · 위치"), QStringLiteral("분류"), QStringLiteral("행위"),
          QStringLiteral("대상"), QStringLiteral("결과"), QStringLiteral("사유 · 세부")};
}

int resultColumn(Tab t) { return t == Tab::View ? 6 : 5; }

// ---------------------------------------------------------------- 행

AuditRow parseRow(const json& j) {
  AuditRow r;
  if (!j.is_object()) return r;
  r.seq = jnum(j, "seq");
  r.node_id = jstr(j, "node_id");
  r.epoch = jnum(j, "epoch");
  r.ts_us = jnum(j, "ts_us");
  r.user_id = jstr(j, "user_id");
  r.username = jstr(j, "username");
  r.ip = jstr(j, "ip");
  r.action = jstr(j, "action");
  r.target = jstr(j, "target");
  r.result = jstr(j, "result");
  r.reason = jstr(j, "reason");
  r.category = jstr(j, "category");
  r.chain = jstr(j, "chain");
  if (j.contains("detail")) r.detail = j.at("detail");
  return r;
}

QList<AuditRow> parseRows(const json& body) {
  QList<AuditRow> out;
  if (!body.is_array()) return out;
  for (const json& j : body) out << parseRow(j);
  return out;
}

namespace {
struct CategoryName {
  const char* code;
  const char* label;
};
// 필터 콤보 순서(캔버스) — 열람 요구 · 감사 분류는 표에만 보인다
const CategoryName kCategories[] = {{"auth", "인증"},     {"perm", "권한"},      {"config", "설정"},
                                    {"view", "영상"},     {"export", "반출"},    {"retention", "파기"},
                                    {"security", "시스템"}, {"request", "열람 요구"}, {"audit", "감사"}};
constexpr int kFilterCategories = 7;
}  // namespace

QStringList categoryLabels() {
  QStringList out{QStringLiteral("전체")};
  for (int i = 0; i < kFilterCategories; ++i) out << QString::fromUtf8(kCategories[i].label);
  return out;
}

QString categoryCode(const QString& label) {
  for (const auto& c : kCategories)
    if (label == QString::fromUtf8(c.label)) return QString::fromLatin1(c.code);
  return {};
}

QString categoryLabel(const QString& code) {
  for (const auto& c : kCategories)
    if (code == QLatin1String(c.code)) return QString::fromUtf8(c.label);
  return code.isEmpty() ? kDash : code;
}

QString actionLabel(const QString& action) {
  static const std::map<QString, QString> names = {
      {QStringLiteral("auth.login"), QStringLiteral("로그인")},
      {QStringLiteral("auth.logout"), QStringLiteral("로그아웃")},
      {QStringLiteral("auth.lockout"), QStringLiteral("계정 잠김")},
      {QStringLiteral("auth.unlock_account"), QStringLiteral("사용자 잠금 해제")},
      {QStringLiteral("auth.password"), QStringLiteral("비밀번호 변경")},
      {QStringLiteral("auth.password_reset"), QStringLiteral("비밀번호 초기화")},
      {QStringLiteral("auth.resume"), QStringLiteral("세션 재개")},
      {QStringLiteral("session.lock"), QStringLiteral("잠금")},
      {QStringLiteral("session.unlock"), QStringLiteral("잠금 해제")},
      {QStringLiteral("session.timeout"), QStringLiteral("세션 만료")},
      {QStringLiteral("session.replace"), QStringLiteral("중복 로그인 대체")},
      {QStringLiteral("user.create"), QStringLiteral("사용자 추가")},
      {QStringLiteral("user.update"), QStringLiteral("사용자 변경")},
      {QStringLiteral("user.delete"), QStringLiteral("사용자 삭제")},
      {QStringLiteral("user.roles"), QStringLiteral("프로파일 지정")},
      {QStringLiteral("role.create"), QStringLiteral("프로파일 추가")},
      {QStringLiteral("role.update"), QStringLiteral("프로파일 변경")},
      {QStringLiteral("role.delete"), QStringLiteral("프로파일 삭제")},
      {QStringLiteral("perm.denied"), QStringLiteral("권한 변경 거부")},
      {QStringLiteral("perm.revoke"), QStringLiteral("권한 회수")},
      {QStringLiteral("policy.change"), QStringLiteral("보안 정책 변경")},
      {QStringLiteral("camera.move"), QStringLiteral("카메라 이동")},
      {QStringLiteral("region.move"), QStringLiteral("지역 이동")},
      {QStringLiteral("group.members"), QStringLiteral("그룹 구성 변경")},
      {QStringLiteral("live.view"), QStringLiteral("라이브 시청")},
      {QStringLiteral("playback.view"), QStringLiteral("재생")},
      {QStringLiteral("snapshot.view"), QStringLiteral("스냅샷 보기")},
      {QStringLiteral("audio.listen"), QStringLiteral("음성 듣기")},
      {QStringLiteral("access.denied"), QStringLiteral("접근 거부")},
      {QStringLiteral("snapshot.save"), QStringLiteral("스냅샷 저장")},
      {QStringLiteral("export.create"), QStringLiteral("내보내기")},
      {QStringLiteral("export.approve"), QStringLiteral("반출 승인")},
      {QStringLiteral("export.reject"), QStringLiteral("반출 반려")},
      {QStringLiteral("export.download"), QStringLiteral("반출 파일 받기")},
      {QStringLiteral("export.close"), QStringLiteral("반출 종결")},
      {QStringLiteral("export.cancel"), QStringLiteral("내보내기 취소")},
      {QStringLiteral("export.expire"), QStringLiteral("내보내기 만료")},
      {QStringLiteral("request.receive"), QStringLiteral("열람 요구 접수")},
      {QStringLiteral("request.decide"), QStringLiteral("열람 요구 결정")},
      {QStringLiteral("request.notify"), QStringLiteral("열람 요구 통지")},
      {QStringLiteral("request.provide"), QStringLiteral("열람 요구 제공")},
      {QStringLiteral("request.close"), QStringLiteral("열람 요구 종결")},
      {QStringLiteral("retention.change"), QStringLiteral("보존 기간 변경")},
      {QStringLiteral("bookmark.lock"), QStringLiteral("증거 잠금")},
      {QStringLiteral("bookmark.unlock"), QStringLiteral("증거 잠금 해제")},
      {QStringLiteral("bookmark.delete"), QStringLiteral("북마크 삭제")},
      {QStringLiteral("rec.delete"), QStringLiteral("보존기간 경과 삭제")},
      {QStringLiteral("crypto.shred"), QStringLiteral("키(DEK) 파기")},
      {QStringLiteral("rec.file_close"), QStringLiteral("녹화 파일 닫음")},
      {QStringLiteral("rec.recover"), QStringLiteral("녹화 파일 복구")},
      {QStringLiteral("camera.create"), QStringLiteral("카메라 추가")},
      {QStringLiteral("camera.update"), QStringLiteral("카메라 설정 변경")},
      {QStringLiteral("camera.delete"), QStringLiteral("카메라 삭제")},
      {QStringLiteral("camera.recording"), QStringLiteral("녹화 켜기 · 끄기")},
      {QStringLiteral("camera.credential"), QStringLiteral("카메라 자격 증명")},
      {QStringLiteral("audio.policy"), QStringLiteral("오디오 녹음 정책")},
      {QStringLiteral("discovery.scan"), QStringLiteral("카메라 검색")},
      {QStringLiteral("discovery.probe"), QStringLiteral("기능 조사")},
      {QStringLiteral("system.config"), QStringLiteral("시스템 설정")},
      {QStringLiteral("cluster.switchover"), QStringLiteral("수동 전환")},
      {QStringLiteral("cluster.failover"), QStringLiteral("장애 조치")},
      {QStringLiteral("cluster.force_active"), QStringLiteral("강제 활성")},
      {QStringLiteral("crypto.selftest"), QStringLiteral("암호 모듈 자가시험")},
      {QStringLiteral("crypto.state"), QStringLiteral("암호 모듈 상태")},
      {QStringLiteral("crypto.reinit"), QStringLiteral("암호 모듈 재초기화")},
      {QStringLiteral("crypto.kek_rotate"), QStringLiteral("KEK 교체")},
      {QStringLiteral("tls.activate"), QStringLiteral("인증서 적용")},
      {QStringLiteral("tls.renew"), QStringLiteral("인증서 갱신")},
      {QStringLiteral("ptz.session"), QStringLiteral("PTZ 제어")},
      {QStringLiteral("ptz.preset"), QStringLiteral("PTZ 프리셋")},
      {QStringLiteral("unmask"), QStringLiteral("마스크 해제")},
      {QStringLiteral("audit.view"), QStringLiteral("감사 조회")},
      {QStringLiteral("audit.export"), QStringLiteral("감사 내보내기")},
      {QStringLiteral("audit.verify"), QStringLiteral("체인 검증")},
      {QStringLiteral("audit.checkpoint"), QStringLiteral("체크포인트")},
      {QStringLiteral("audit.inspection"), QStringLiteral("정기 점검")},
      {QStringLiteral("audit.purge"), QStringLiteral("감사 정리")},
      {QStringLiteral("audit.capacity"), QStringLiteral("감사 용량")},
      {QStringLiteral("audit.full"), QStringLiteral("감사 용량 가득")},
  };
  auto it = names.find(action);
  return it != names.end() ? it->second : action;
}

QString resultLabel(const QString& result) {
  if (result == QLatin1String("ok")) return QStringLiteral("✓ 성공");
  if (result == QLatin1String("denied")) return QStringLiteral("✕ 거부");
  if (result == QLatin1String("failed")) return QStringLiteral("✕ 실패");
  return result.isEmpty() ? kDash : result;
}

QString reasonLabel(const QString& reason) {
  static const std::map<QString, QString> names = {
      {QStringLiteral("retention"), QStringLiteral("보존기간 경과")},
      {QStringLiteral("capacity"), QStringLiteral("용량 부족 선삭제")},
      {QStringLiteral("volume_full"), QStringLiteral("볼륨 가득 참")},
      {QStringLiteral("manual"), QStringLiteral("수동")},
      {QStringLiteral("camera_deleted"), QStringLiteral("카메라 삭제")},
      {QStringLiteral("invalid_credentials"), QStringLiteral("비밀번호 불일치")},
      {QStringLiteral("locked"), QStringLiteral("계정 잠김")},
      {QStringLiteral("disabled"), QStringLiteral("비활성 계정")},
      {QStringLiteral("expired"), QStringLiteral("만료된 계정")},
      {QStringLiteral("mgmt_ip"), QStringLiteral("관리 단말 아님")},
      {QStringLiteral("ip_not_allowed"), QStringLiteral("허용 IP 아님")},
      {QStringLiteral("session_exists"), QStringLiteral("다른 관제석에 로그인 중")},
      {QStringLiteral("rate_limited"), QStringLiteral("시도 횟수 제한")},
      {QStringLiteral("forbidden"), QStringLiteral("권한 없음")},
      {QStringLiteral("sod_conflict"), QStringLiteral("직무 분리 충돌")},
      {QStringLiteral("self_change"), QStringLiteral("자기 권한 변경")},
      {QStringLiteral("self_approval"), QStringLiteral("자기 승인")},
      {QStringLiteral("anchor_mismatch"), QStringLiteral("앵커 불일치")},
  };
  auto it = names.find(reason);
  return it != names.end() ? it->second : reason;
}

QString logActionText(const AuditRow& r) {
  const json& d = r.detail;
  const QString label = actionLabel(r.action);
  const bool ok = r.result.isEmpty() || r.result == QLatin1String("ok");
  // 바뀐 필드 하나(이전 → 이후) — 행위 대신 무엇이 어떻게 바뀌었는지
  const QString field = jstr(d, "field");
  if (!field.isEmpty() && d.contains("from") && d.contains("to")) {
    QString name = field, unit;
    for (const auto& f : kFields)
      if (field == QLatin1String(f.code)) {
        name = QString::fromUtf8(f.label);
        unit = QString::fromUtf8(f.unit);
      }
    return QStringLiteral("%1 %2→%3%4").arg(name, jstr(d, "from"), jstr(d, "to"), unit);
  }
  if (r.action == QLatin1String("policy.change") && d.is_object() && d.contains("before") && d.contains("after") &&
      !r.target.isEmpty()) {
    // 서버: target = 보안 정책 키, detail {before, after}(routes_security.cpp)
    const auto text = [](const json& v) { return v.is_string() ? QString::fromStdString(v.get<std::string>()) : QString::fromStdString(v.dump()); };
    return QStringLiteral("%1 · %2 %3→%4").arg(label, r.target, text(d["before"]), text(d["after"]));
  }
  if (r.action == QLatin1String("audio.policy")) {
    // 서버: {before:{site_type, audio_policy, audio_basis}, after:{…}}(ingest/audio_policy.cpp) — 옛 꼴 {from, to} 도 읽는다
    QString to = jstr(d, "to");
    if (to.isEmpty() && d.is_object() && d.contains("after")) {
      const json& a = d["after"];
      const json b = d.contains("before") ? d["before"] : json();
      to = jstr(a, "audio_policy");
      // 정책은 그대로고 장소 공개/비공개 · 근거만 바뀌었다 — 잠금/해제가 아니라 바뀐 것을 보인다(t183 MINOR)
      if (!to.isEmpty() && b.is_object() && jstr(b, "audio_policy") == to) {
        const auto place = [](const QString& v) {
          return v == QLatin1String("public") ? QStringLiteral("공개") : v == QLatin1String("non_public") ? QStringLiteral("비공개") : v;
        };
        QString text = label;
        const QString bs = jstr(b, "site_type"), as = jstr(a, "site_type");
        if (bs != as) text += QStringLiteral(" · 장소 %1→%2").arg(place(bs), place(as));
        if (b.value("audio_basis", json()) != a.value("audio_basis", json())) text += QStringLiteral(" · 근거 변경");
        return ok ? text : text + QStringLiteral(" 시도");
      }
    }
    if (to.isEmpty()) return label;
    const QString text = to == QLatin1String("disabled") ? QStringLiteral("오디오 녹음 잠금") : QStringLiteral("오디오 녹음 잠금 해제");
    return ok ? text : text + QStringLiteral(" 시도");
  }
  if (r.action.startsWith(QStringLiteral("cluster."))) {
    const QString a = first(d, {"from_node", "from"}), b = first(d, {"to_node", "to"});
    if (!a.isEmpty() && !b.isEmpty()) return label + QStringLiteral(" ") + a + QStringLiteral("→") + b;
  }
  if (r.action == QLatin1String("export.create")) {
    const QString fmt = formatLabel(jstr(d, "format"));
    if (!fmt.isEmpty()) return label + QStringLiteral(" · ") + fmt;
  }
  return label;
}

QString logReasonText(const AuditRow& r) {
  if (r.action == QLatin1String("rec.delete") && r.detail.is_object() && r.detail.contains("files")) {
    QString text = QStringLiteral("파일 ") + groupNumber(jnum(r.detail, "files"));
    if (r.detail.contains("deks")) text += QStringLiteral(" · DEK ") + groupNumber(jnum(r.detail, "deks"));
    text += QStringLiteral(" 삭제");
    // 행위 이름이 이미 "보존기간 경과" 다 — 다른 사유(용량 부족 등)만 앞에 붙인다
    if (!r.reason.isEmpty() && r.reason != QLatin1String("retention")) text = reasonLabel(r.reason) + QStringLiteral(" · ") + text;
    return text;
  }
  return reasonLabel(r.reason);
}

Mark markOf(const QString& text) {
  if (text.startsWith(QStringLiteral("✓"))) return Mark::Ok;
  if (text.startsWith(QStringLiteral("✕"))) return Mark::Bad;
  if (text.startsWith(QStringLiteral("!"))) return Mark::Warn;
  return Mark::Plain;
}

QList<LedgerRow> buildRows(Tab tab, const QList<AuditRow>& rows, const QTimeZone& zone, qint64 now_us) {
  QList<LedgerRow> out;
  switch (tab) {
    case Tab::Log:
      for (const AuditRow& r : rows) out << logRow(r, zone);
      break;
    case Tab::View:
      for (const AuditRow& r : rows)
        if (r.category == QLatin1String("view") && viewLedgerAction(r.action)) out << viewRow(r, zone);
      break;
    case Tab::Export: {
      // 작업별로 묶는다 — 순서는 묶음의 가장 최근 행
      QStringList order;
      std::map<QString, QList<const AuditRow*>> groups;
      for (const AuditRow& r : rows) {
        if (r.category != QLatin1String("export")) continue;
        QString key;
        if (r.action == QLatin1String("snapshot.save")) key = QStringLiteral("snapshot:") + QString::number(r.seq);
        else if (r.action.startsWith(QStringLiteral("export."))) key = QStringLiteral("job:") + exportKey(r);
        else continue;
        if (!groups.count(key)) order << key;
        groups[key] << &r;
      }
      for (const QString& key : order) {
        const auto& g = groups[key];
        out << (key.startsWith(QStringLiteral("snapshot:")) ? snapshotRow(*g.front(), zone) : exportRow(g, zone, now_us));
      }
      break;
    }
    case Tab::Destroy: {
      QStringList order;
      std::map<QString, QList<const AuditRow*>> groups;
      for (const AuditRow& r : rows) {
        if (r.action != QLatin1String("crypto.shred") && r.action != QLatin1String("rec.delete")) continue;
        const QString day = destroyDay(r, zone);
        if (!groups.count(day)) order << day;
        groups[day] << &r;
      }
      for (const QString& day : order) out << destroyRow(day, groups[day], zone);
      break;
    }
  }
  return out;
}

// ---------------------------------------------------------------- 기간 · 조회

bool parsePeriod(const QString& text, const QTimeZone& zone, qint64* from_us, qint64* to_us) {
  static const QRegularExpression re(QStringLiteral("^\\s*(\\d{4}-\\d{2}-\\d{2})\\s*~\\s*(\\d{4}-\\d{2}-\\d{2})\\s*$"));
  const auto m = re.match(text);
  if (!m.hasMatch()) return false;
  const QDate a = QDate::fromString(m.captured(1), QStringLiteral("yyyy-MM-dd"));
  const QDate b = QDate::fromString(m.captured(2), QStringLiteral("yyyy-MM-dd"));
  if (!a.isValid() || !b.isValid() || a > b) return false;
  if (from_us) *from_us = QDateTime(a, QTime(0, 0), zone).toMSecsSinceEpoch() * 1000;
  if (to_us) *to_us = QDateTime(b.addDays(1), QTime(0, 0), zone).toMSecsSinceEpoch() * 1000;
  return true;
}

QString formatPeriod(const QDate& from, const QDate& to) {
  return from.toString(QStringLiteral("yyyy-MM-dd")) + QStringLiteral(" ~ ") + to.toString(QStringLiteral("yyyy-MM-dd"));
}

namespace {
QStringList queryParts(const Query& q) {
  QStringList parts;
  if (q.from_us > 0) parts << QStringLiteral("from=%1").arg(q.from_us);
  if (q.to_us > 0) parts << QStringLiteral("to=%1").arg(q.to_us);
  if (!q.user.isEmpty()) parts << QStringLiteral("user=") + QString::fromLatin1(QUrl::toPercentEncoding(q.user));
  QString category;
  switch (q.tab) {
    case Tab::Log: category = q.category; break;
    case Tab::View: category = QStringLiteral("view"); break;
    case Tab::Export: category = QStringLiteral("export"); break;
    case Tab::Destroy: category = QStringLiteral("retention"); break;
  }
  if (!category.isEmpty()) parts << QStringLiteral("category=") + category;
  // V4 · R8.12 — 결과(쉼표 OR) · 조건 결합 · 정렬. 비면 서버 기본
  if (!q.results.isEmpty()) parts << QStringLiteral("result=") + q.results.join(QLatin1Char(','));
  if (!q.match.isEmpty()) parts << QStringLiteral("match=") + q.match;
  if (!q.sort.isEmpty()) parts << QStringLiteral("sort=") + q.sort;
  if (!q.order.isEmpty()) parts << QStringLiteral("order=") + q.order;
  return parts;
}
}  // namespace

QString sortKeyOf(Tab tab, int column) {
  if (tab != Tab::Log) return {};  // 대장 탭은 여러 행을 묶어 보이므로 서버 정렬을 쓰지 않는다
  switch (column) {  // 시각 · 사용자 · 위치 · 분류 · 행위 · 대상 · 결과 · 사유
    case 0: return QStringLiteral("ts");
    case 1: return QStringLiteral("user");
    case 2: return QStringLiteral("category");
    case 3: return QStringLiteral("action");
    case 5: return QStringLiteral("result");
    default: return {};
  }
}

QString queryPath(const Query& q) {
  QStringList parts = queryParts(q);
  parts << QStringLiteral("limit=%1").arg(q.limit);
  return QStringLiteral("/api/v1/audit?") + parts.join(QLatin1Char('&'));
}

QString exportPath(const Query& q) {
  const QStringList parts = queryParts(q);
  return QStringLiteral("/api/v1/audit/export") + (parts.isEmpty() ? QString() : QStringLiteral("?") + parts.join(QLatin1Char('&')));
}

// ---------------------------------------------------------------- 검증

Verify parseVerify(const json& body) {
  Verify v;
  if (!body.is_object()) {
    v.kind = Verify::Kind::Failed;
    v.error = QStringLiteral("서버 응답 형식이 다릅니다");
    return v;
  }
  v.rows = jnum(body, "rows");
  v.first_seq = jnum(body, "first_seq");
  v.last_seq = jnum(body, "last_seq");
  v.first_bad_seq = jnum(body, "first_bad_seq");
  const bool ok = !body.contains("ok") || !body.at("ok").is_boolean() || body.at("ok").get<bool>();
  const json anchor = body.value("anchor", json());
  if (anchor.is_object()) {
    v.anchor_seq = jnum(anchor, "seq");
    v.anchor_source = jstr(anchor, "source");
  }
  if (!ok) v.kind = Verify::Kind::Broken;
  else if (anchor.is_object() && anchor.contains("ok") && anchor.at("ok").is_boolean() && !anchor.at("ok").get<bool>())
    v.kind = Verify::Kind::AnchorBad;
  else v.kind = Verify::Kind::Ok;
  return v;
}

Verify verifyFromRow(const AuditRow& row, const QTimeZone& zone) {
  Verify v;
  if (row.action != QLatin1String("audit.verify")) return v;
  if (row.detail.is_object()) {
    v = parseVerify(row.detail);
  } else {
    v.kind = row.result == QLatin1String("ok") ? Verify::Kind::Ok : Verify::Kind::Broken;
  }
  if (v.kind == Verify::Kind::Ok && row.result != QLatin1String("ok")) {
    // detail 이 없고 사유만 있는 옛 행
    if (row.reason == QLatin1String("anchor_mismatch")) v.kind = Verify::Kind::AnchorBad;
    else v.kind = Verify::Kind::Broken;
  }
  if (v.kind == Verify::Kind::Broken && v.first_bad_seq == 0 && row.reason.startsWith(QStringLiteral("first_bad_seq=")))
    v.first_bad_seq = row.reason.mid(14).toLongLong();
  v.at = at(row.ts_us, zone).toString(QStringLiteral("HH:mm")) + QStringLiteral(" 검증");
  return v;
}

namespace {
// 검증 행 대상 "from-to"(to 비면 끝까지) → {from, to}. 꼴이 다르면 {-1, -1}.
QPair<qint64, qint64> verifyRange(const QString& target) {
  const int dash = target.indexOf(QLatin1Char('-'));
  if (dash <= 0) return {-1, -1};
  bool ok1 = false, ok2 = true;
  const qint64 from = target.left(dash).toLongLong(&ok1);
  const QString rest = target.mid(dash + 1);
  const qint64 to = rest.isEmpty() ? 0 : rest.toLongLong(&ok2);
  return ok1 && ok2 ? qMakePair(from, to) : qMakePair(qint64{-1}, qint64{-1});
}
}  // namespace

Verify verifyFromRows(const QList<AuditRow>& rows, const QTimeZone& zone) {
  if (rows.isEmpty()) return {};
  const auto [from0, to0] = verifyRange(rows.front().target);
  if (from0 > 0 && to0 == 0) {
    // 나눠 한 검증의 마지막 구간 — 앞 구간들을 거슬러 "0-b" 까지 이어 붙인다
    QList<const AuditRow*> chain{&rows.front()};
    qint64 need = from0 - 1;
    for (int i = 1; i < rows.size() && need >= 0; ++i) {
      const auto [f, t] = verifyRange(rows[i].target);
      if (t != need) break;
      chain.prepend(&rows[i]);
      if (f == 0) {
        Verify acc;
        for (const AuditRow* r : chain) acc = mergeVerify(acc, verifyFromRow(*r, zone));
        acc.at = verifyFromRow(rows.front(), zone).at;
        return acc;
      }
      need = f - 1;
    }
  }
  for (const AuditRow& r : rows)
    if (r.target == QLatin1String("0-")) return verifyFromRow(r, zone);
  return verifyFromRow(rows.front(), zone);
}

QList<QPair<qint64, qint64>> verifyChunks(qint64 head, qint64 chunk) {
  QList<QPair<qint64, qint64>> out;
  if (head <= 0 || chunk <= 0) return {{0, 0}};
  qint64 lo = 0, hi = chunk;
  while (hi < head) {
    out << qMakePair(lo, hi);
    lo = hi + 1;
    hi += chunk;
  }
  out << qMakePair(lo, qint64{0});
  return out;
}

Verify mergeVerify(const Verify& acc, const Verify& next) {
  if (acc.kind == Verify::Kind::None) return next;
  Verify out = next;
  out.rows = acc.rows + next.rows;
  out.first_seq = acc.first_seq > 0 ? acc.first_seq : next.first_seq;
  if (next.rows == 0) out.last_seq = acc.last_seq;
  // 앞 구간이 이미 끊겼으면 그 결과가 남는다
  if (acc.kind == Verify::Kind::Broken) {
    out.kind = Verify::Kind::Broken;
    out.first_bad_seq = acc.first_bad_seq;
  } else if (acc.kind == Verify::Kind::AnchorBad && next.kind == Verify::Kind::Ok) {
    out.kind = Verify::Kind::AnchorBad;
  }
  return out;
}

QPair<QString, QString> verifyTexts(const Verify& v) {
  switch (v.kind) {
    case Verify::Kind::Ok:
      return {QStringLiteral("✓ 체인 검증 통과"), QStringLiteral("%1행 · %2").arg(groupNumber(v.rows), v.at)};
    case Verify::Kind::Running:
      return {QStringLiteral("○ 검증 중…"),
              v.total > 0 ? QStringLiteral("%1 / %2").arg(groupNumber(v.done), groupNumber(std::max(v.total, v.done)))
                          : QString()};
    case Verify::Kind::Broken:
      return {QStringLiteral("✕ 체인 끊김"), QStringLiteral("처음 어긋난 행 #%1 · %2").arg(groupNumber(v.first_bad_seq), v.at)};
    case Verify::Kind::AnchorBad:
      return {QStringLiteral("✕ 앵커 불일치"),
              QStringLiteral("체크포인트 #%1 · %2 · %3").arg(groupNumber(v.anchor_seq), v.anchor_source, v.at)};
    case Verify::Kind::Failed:
      return {QStringLiteral("✕ 검증 요청 실패"), v.error};
    case Verify::Kind::None: break;
  }
  return {QStringLiteral("검증 기록 없음"), QStringLiteral("서버 매시 자동 검증")};
}

QPair<QString, Mark> chainMark(qint64 seq, const Verify& v) {
  const bool covered = seq > 0 && seq >= v.first_seq && (v.last_seq == 0 || seq <= v.last_seq);
  switch (v.kind) {
    case Verify::Kind::Ok:
    case Verify::Kind::AnchorBad:
      if (covered || v.last_seq == 0) return {QStringLiteral("✓ 일치"), Mark::Ok};
      break;
    case Verify::Kind::Broken:
      if (v.first_bad_seq > 0 && seq >= v.first_bad_seq) return {QStringLiteral("✕ 불일치 · 검증 끊김 뒤"), Mark::Bad};
      if (seq > 0 && seq >= v.first_seq) return {QStringLiteral("✓ 일치"), Mark::Ok};
      break;
    case Verify::Kind::Running: return {QStringLiteral("○ 검증 중…"), Mark::Plain};
    default: break;
  }
  return {QStringLiteral("— 검증 전"), Mark::Plain};
}

QString shortHash(const QString& hex) {
  if (hex.isEmpty()) return kDash;
  if (hex.size() <= 8) return hex;
  return hex.left(4) + QStringLiteral("…") + hex.right(2);
}

QString groupNumber(qint64 n) {
  QString digits = QString::number(n < 0 ? -n : n);
  for (int i = digits.size() - 3; i > 0; i -= 3) digits.insert(i, QLatin1Char(','));
  return n < 0 ? QStringLiteral("-") + digits : digits;
}

}  // namespace nvr::client::screens::audit
