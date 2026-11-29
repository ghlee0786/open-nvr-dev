#include "screens/playback/playback_logic.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QHash>
#include <QRegularExpression>

#include "common/json_util.h"

namespace nvr::client::screens::playback {

using nlohmann::json;

namespace {

constexpr qint64 kUsPerMs = 1000;
constexpr qint64 kUsPerSec = 1'000'000;

// 같은 배속인가(단추 값은 0.1 · 0.25 같은 소수라 == 대신 쓴다)
bool same(double a, double b) { return std::abs(a - b) < 1e-6; }

int indexOf(double speed) {
  const auto& s = speedSteps();
  for (int i = 0; i < s.size(); ++i)
    if (same(s[i], speed)) return i;
  return -1;
}

// 단추에 없는 값이면 그보다 작은 것 중 가장 큰 단추(없으면 0번)
int floorIndex(double speed) {
  const auto& s = speedSteps();
  int best = 0;
  for (int i = 0; i < s.size(); ++i)
    if (s[i] <= speed + 1e-9) best = i;
  return best;
}

qint64 toUs(const QDateTime& dt) { return dt.toMSecsSinceEpoch() * kUsPerMs; }

// "HH:MM[:SS[.mmm]]" → 그날 0시부터의 ms
std::optional<int> clockMs(const QString& text) {
  static const QRegularExpression re(QStringLiteral(R"(^(\d{1,2}):(\d{2})(?::(\d{2})(?:\.(\d{1,3}))?)?$)"));
  const auto m = re.match(text);
  if (!m.hasMatch()) return std::nullopt;
  const int h = m.captured(1).toInt(), mi = m.captured(2).toInt(), s = m.captured(3).toInt();
  QString frac = m.captured(4);
  const int ms = frac.isEmpty() ? 0 : frac.leftJustified(3, QLatin1Char('0')).toInt();
  if (h > 23 || mi > 59 || s > 59) return std::nullopt;
  return ((h * 60 + mi) * 60 + s) * 1000 + ms;
}

std::optional<qint64> atDay(QDate day, int ms, const QTimeZone& zone) {
  if (!day.isValid()) return std::nullopt;
  const QDateTime dt(day, QTime::fromMSecsSinceStartOfDay(ms), zone);
  if (!dt.isValid()) return std::nullopt;
  return toUs(dt);
}

}  // namespace

const QList<double>& speedSteps() {
  static const QList<double> steps{-8, -4, -1, 0.1, 0.5, 1, 2, 4, 6, 8, 16, 32};
  return steps;
}

QString speedLabel(double speed) {
  const QString n = QString::number(std::abs(speed), 'g', 3);
  return speed < 0 ? QStringLiteral("◀%1×").arg(n) : QStringLiteral("%1×").arg(n);
}

QString modeBadge(double speed) {
  if (speed < 0) return QStringLiteral("역재생 · I-frame");
  if (speed >= 6) return QStringLiteral("I-frame 전용 · 최대 15장/초");
  if (speed < 1) return QStringLiteral("슬로 모션");
  return QStringLiteral("전체 프레임");
}

bool keyframeOnly(double speed) { return speed < 0 || speed >= 6; }

double speedDown(double speed) {
  const int i = indexOf(speed);
  const int at = i >= 0 ? i : floorIndex(speed) + 1;
  return speedSteps()[std::max(at - 1, 0)];
}

double speedUp(double speed) {
  const auto& s = speedSteps();
  const int i = indexOf(speed);
  const int at = i >= 0 ? i : floorIndex(speed);
  return s[std::min(at + 1, static_cast<int>(s.size()) - 1)];
}

double jklForward(double speed, bool playing) {
  if (!playing || speed <= 0) return 1;
  // 1 보다 느리면 1 로, 그 위는 단추 순서로 한 단계
  return speed < 1 ? 1 : speedUp(speed);
}

double jklReverse(double speed, bool playing) {
  if (!playing || speed > 0) return -1;
  return speedDown(speed);
}

std::optional<qint64> parseGotoTime(const QString& input, qint64 now_us, QDate day, const QTimeZone& zone) {
  const QString text = input.simplified();
  if (text.isEmpty()) return std::nullopt;

  // 상대: -15m · +30s · -2h · -1d (여럿 이어 쓰기 -1h30m)
  static const QRegularExpression rel(QStringLiteral(R"(^([+-])((?:\d+[smhd])+)$)"));
  if (const auto m = rel.match(text); m.hasMatch()) {
    static const QRegularExpression part(QStringLiteral(R"((\d+)([smhd]))"));
    qint64 total = 0;
    for (auto it = part.globalMatch(m.captured(2)); it.hasNext();) {
      const auto p = it.next();
      const qint64 n = p.captured(1).toLongLong();
      const QChar u = p.captured(2).at(0);
      total += n * (u == u's' ? 1 : u == u'm' ? 60 : u == u'h' ? 3600 : 86400) * kUsPerSec;
    }
    return m.captured(1) == QLatin1String("-") ? now_us - total : now_us + total;
  }

  const QDate today = dayOf(now_us, zone);
  const QStringList words = text.split(QLatin1Char(' '));
  if (words.size() == 2) {
    QDate d;
    if (words[0] == QStringLiteral("오늘")) d = today;
    else if (words[0] == QStringLiteral("어제")) d = today.addDays(-1);
    else if (words[0] == QStringLiteral("그제") || words[0] == QStringLiteral("그저께")) d = today.addDays(-2);
    else d = QDate::fromString(words[0], QStringLiteral("yyyy-MM-dd"));
    const auto ms = clockMs(words[1]);
    if (!d.isValid() || !ms) return std::nullopt;
    return atDay(d, *ms, zone);
  }
  if (words.size() == 1) {
    if (const auto ms = clockMs(words[0])) return atDay(day.isValid() ? day : today, *ms, zone);
  }
  return std::nullopt;
}

timeline::Window dayWindow(QDate day, const QTimeZone& zone) {
  const QDateTime from = day.startOfDay(zone), to = day.addDays(1).startOfDay(zone);
  return {toUs(from), toUs(to)};
}

QDate dayOf(qint64 utc_us, const QTimeZone& zone) {
  return QDateTime::fromMSecsSinceEpoch(utc_us / kUsPerMs, zone).date();
}

QMap<QDate, CalendarDay> calendarDays(const json& body) {
  QMap<QDate, CalendarDay> out;
  if (!body.is_object()) return out;
  auto days = body.find("days");
  if (days == body.end() || !days->is_object()) return out;
  for (auto it = days->begin(); it != days->end(); ++it) {
    const QDate d = QDate::fromString(qs(it.key()), QStringLiteral("yyyy-MM-dd"));
    if (!d.isValid() || !it->is_object()) continue;
    CalendarDay v;
    if (auto r = it->find("rec"); r != it->end() && r->is_boolean()) v.rec = r->get<bool>();
    if (auto e = it->find("events"); e != it->end() && e->is_number_integer()) v.events = e->get<int>();
    if (auto a = it->find("allowed"); a != it->end() && a->is_boolean()) v.allowed = a->get<bool>();
    if (auto p = it->find("purged"); p != it->end() && p->is_boolean()) v.purged = p->get<bool>();
    out.insert(d, v);
  }
  return out;
}

void mergeCalendar(QMap<QDate, CalendarDay>& into, const QMap<QDate, CalendarDay>& from) {
  for (auto it = from.begin(); it != from.end(); ++it) {
    if (!into.contains(it.key())) {
      into.insert(it.key(), *it);
      continue;
    }
    CalendarDay& d = into[it.key()];
    d.rec = d.rec || it->rec;
    d.events += it->events;
    d.allowed = d.allowed || it->allowed;
    d.purged = d.purged && it->purged;
  }
}

std::optional<qint64> eventTarget(const QList<timeline::Flag>& flags, qint64 pos_us, bool next) {
  // 방금 이동한 이벤트를 다시 고르지 않게 목표가 지금 위치에서 0.5초 넘게 떨어진 것만 본다.
  constexpr qint64 kSlackUs = 500'000;
  std::optional<qint64> best;
  for (const timeline::Flag& f : flags) {
    const qint64 t = f.at_us - kEventLeadUs;
    if (next ? t > pos_us + kSlackUs && (!best || t < *best) : t < pos_us - kSlackUs && (!best || t > *best))
      best = t;
  }
  return best;
}

QList<timeline::Bookmark> bookmarksFromJson(const json& body, const QStringList& cameras) {
  QList<timeline::Bookmark> out;
  if (!body.is_object()) return out;
  auto list = body.find("bookmarks");
  if (list == body.end() || !list->is_array()) return out;
  for (const json& b : *list) {
    if (!b.is_object()) continue;
    auto at = b.find("at_us");
    if (at == b.end() || !at->is_number_integer()) continue;
    const QString camera = b.contains("camera") && b["camera"].is_string() ? qs(b["camera"].get<std::string>()) : QString();
    if (!cameras.isEmpty() && !cameras.contains(camera)) continue;
    timeline::Bookmark m;
    m.s = at->get<qint64>();
    m.e = b.contains("end_us") && b["end_us"].is_number_integer() ? b["end_us"].get<qint64>() : m.s;
    m.name = b.contains("name") && b["name"].is_string() ? qs(b["name"].get<std::string>()) : QString();
    out.push_back(m);
  }
  return out;
}

namespace {

// 이벤트 type 분류 — 부분 일치가 아니라 이름 그대로. camera.offline · storage.volume_offline 이 "line" 을 품어 라인 통과로
// 보이던 결함(서버 type 은 점으로 나눈 이름이라 부분 일치가 엉뚱한 것을 잡는다).
//   서버가 저장하는 type: PullPoint eventKind = motion · input · relay · other(nvr-server onvif/pullpoint.cpp eventKind),
//   카메라 상태 camera.offline(ingest/camera_session_manager.cpp), 규칙 트리거 이름 camera.motion · camera.intrusion ·
//   camera.line · camera.tamper · camera.io(api/routes_event_rules.cpp kTriggers, rule_engine.cpp canonical 이 input → camera.io).
//   짧은 이름(intrusion · line · line_crossing · io · tamper)은 트리거 이름에서 앞 "camera." 을 뗀 꼴로 함께 받는다.
enum class EventKind { Other, Motion, Intrusion, Line, Io, Tamper, Offline };

EventKind eventKind(const QString& type) {
  static const QHash<QString, EventKind> kinds = {
      {QStringLiteral("motion"), EventKind::Motion},       {QStringLiteral("camera.motion"), EventKind::Motion},
      {QStringLiteral("intrusion"), EventKind::Intrusion}, {QStringLiteral("camera.intrusion"), EventKind::Intrusion},
      {QStringLiteral("line"), EventKind::Line},           {QStringLiteral("line_crossing"), EventKind::Line},
      {QStringLiteral("camera.line"), EventKind::Line},    {QStringLiteral("input"), EventKind::Io},
      {QStringLiteral("io"), EventKind::Io},               {QStringLiteral("camera.io"), EventKind::Io},
      {QStringLiteral("tamper"), EventKind::Tamper},       {QStringLiteral("camera.tamper"), EventKind::Tamper},
      {QStringLiteral("camera.offline"), EventKind::Offline}};
  return kinds.value(type.toLower(), EventKind::Other);
}

}  // namespace

QString eventTypeLabel(const QString& type) {
  switch (eventKind(type)) {
    case EventKind::Intrusion: return QStringLiteral("침입 감지");
    case EventKind::Line: return QStringLiteral("라인 통과");
    case EventKind::Motion: return QStringLiteral("모션 감지");
    case EventKind::Io: return QStringLiteral("IO 입력");
    case EventKind::Tamper: return QStringLiteral("영상 가림");
    case EventKind::Offline: return QStringLiteral("연결 끊김");
    case EventKind::Other: break;
  }
  return type.isEmpty() ? QStringLiteral("이벤트") : type;
}

bool passesFilter(const QString& type, EventFilter filter) {
  switch (filter) {
    case EventFilter::All: return true;
    case EventFilter::Motion: return eventKind(type) == EventKind::Motion;
    case EventFilter::Intrusion: return eventKind(type) == EventKind::Intrusion;
    case EventFilter::Line: return eventKind(type) == EventKind::Line;
  }
  return true;
}

QString cipherLabel(const QString& suite) {
  if (suite.compare(QLatin1String("ARIA256-GCM"), Qt::CaseInsensitive) == 0) return QStringLiteral("ARIA-256-GCM");
  if (suite.compare(QLatin1String("AES256-GCM"), Qt::CaseInsensitive) == 0) return QStringLiteral("AES-256-GCM");
  return suite;
}

QString segmentInfo(const json& camera) {
  const QString none = QStringLiteral("—");
  QString seg = none, gop = none, cipher = none;
  if (camera.is_object()) {
    if (auto rec = camera.find("recording"); rec != camera.end() && rec->is_object()) {
      if (auto s = rec->find("segment_seconds"); s != rec->end() && s->is_number() && s->get<double>() > 0)
        seg = QStringLiteral("%1초").arg(s->get<double>());
      if (auto c = rec->find("cipher_suite"); c != rec->end() && c->is_string() && !c->get<std::string>().empty())
        cipher = cipherLabel(qs(c->get<std::string>()));
    }
    const std::string want = camera.contains("record_profile") && camera["record_profile"].is_string()
                                 ? camera["record_profile"].get<std::string>()
                                 : std::string();
    if (auto ps = camera.find("media_profiles"); ps != camera.end() && ps->is_array()) {
      for (const json& p : *ps) {
        if (!p.is_object()) continue;
        if (!want.empty() && p.value("token", std::string()) != want) continue;
        const double fps = p.contains("fps") && p["fps"].is_number() ? p["fps"].get<double>() : 0;
        const double gov = p.contains("gov") && p["gov"].is_number() ? p["gov"].get<double>() : 0;
        if (fps > 0 && gov > 0) gop = QStringLiteral("%1초").arg(QString::number(gov / fps, 'g', 2));
        break;
      }
    }
  }
  return QStringLiteral("세그먼트 %1 · GOP %2 · %3").arg(seg, gop, cipher);
}

}  // namespace nvr::client::screens::playback
