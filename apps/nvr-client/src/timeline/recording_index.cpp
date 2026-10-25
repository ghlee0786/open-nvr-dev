#include "timeline/recording_index.h"

#include <algorithm>

#include <QDateTime>
#include <QPointer>
#include <QUrlQuery>

namespace nvr::client::timeline {

using nlohmann::json;

SpanKind spanKindFromServer(int kind) { return kind == 3 ? SpanKind::Event : SpanKind::Continuous; }

QString severityFromServer(int severity) {
  if (severity >= 3) return QStringLiteral("critical");
  if (severity == 2) return QStringLiteral("warning");
  return QStringLiteral("info");
}

namespace {

QString str(const json& j) { return j.is_string() ? QString::fromStdString(j.get<std::string>()) : QString(); }
qint64 num(const json& j) { return j.is_number() ? j.get<qint64>() : 0; }

const json* cameraEntry(const json& body, const QString& id) {
  if (!body.is_object() || !body.contains("cameras") || !body["cameras"].is_array()) return nullptr;
  for (const auto& c : body["cameras"])
    if (c.is_object() && c.contains("id") && str(c["id"]) == id) return &c;
  return nullptr;
}

}  // namespace

QList<Lane> lanesFromTimeline(const json& body, const QStringList& cameras, qint64 from_us, qint64 until_us) {
  QList<Lane> out;
  for (const auto& cam : cameras) {
    const json* c = cameraEntry(body, cam);
    if (!c) continue;
    QList<Span> rec;
    if (c->contains("spans") && (*c)["spans"].is_array())
      for (const auto& s : (*c)["spans"])
        if (s.is_array() && s.size() >= 3 && num(s[1]) > num(s[0]))
          rec.push_back({num(s[0]), num(s[1]), spanKindFromServer(static_cast<int>(num(s[2])))});
    std::sort(rec.begin(), rec.end(), [](const Span& a, const Span& b) { return a.s < b.s; });
    Lane lane{cam, {}, {}};
    qint64 cursor = from_us;
    for (const auto& s : rec) {
      if (s.s > cursor && cursor < until_us) lane.spans.push_back({cursor, std::min(s.s, until_us), SpanKind::Gap});
      lane.spans.push_back(s);
      cursor = std::max(cursor, s.e);
    }
    if (cursor < until_us) lane.spans.push_back({cursor, until_us, SpanKind::Gap});
    out.push_back(lane);
  }
  return out;
}

QList<Flag> flagsFromTimeline(const json& body) {
  QList<Flag> out;
  if (!body.is_object() || !body.contains("cameras") || !body["cameras"].is_array()) return out;
  for (const auto& c : body["cameras"]) {
    if (!c.is_object() || !c.contains("events") || !c["events"].is_array()) continue;
    const QString cam = str(c.value("id", json()));
    // [ts, type, id, severity]
    for (const auto& e : c["events"])
      if (e.is_array() && e.size() >= 4)
        out.push_back({num(e[0]), str(e[1]), severityFromServer(static_cast<int>(num(e[3]))), cam, str(e[2])});
  }
  return out;
}

RecordingIndexClient::RecordingIndexClient(net::RestClient* rest, QObject* parent) : QObject(parent), rest_(rest) {}

void RecordingIndexClient::fetch(const QStringList& cameras, qint64 from_us, qint64 to_us, qint64 res_ms, Done done) {
  QUrlQuery q;
  q.addQueryItem(QStringLiteral("cameras"), cameras.join(QLatin1Char(',')));
  q.addQueryItem(QStringLiteral("from"), QString::number(from_us));
  q.addQueryItem(QStringLiteral("to"), QString::number(to_us));
  q.addQueryItem(QStringLiteral("res_ms"), QString::number(std::max<qint64>(res_ms, 0)));
  QPointer<RecordingIndexClient> alive(this);
  rest_->get(QStringLiteral("/api/v1/recordings/timeline?") + q.toString(QUrl::FullyEncoded),
             [alive, cameras, from_us, to_us, done = std::move(done)](net::ApiResult r) {
               if (!alive) return;
               Result out;
               out.probe = ui::kit::classifyProbe(r);
               if (out.probe == ui::kit::Probe::Available) {
                 const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
                 out.lanes = lanesFromTimeline(r.body, cameras, from_us, std::min(to_us, now));
                 out.flags = flagsFromTimeline(r.body);
               }
               out.api = std::move(r);
               done(out);
             });
}

}  // namespace nvr::client::timeline
