#pragma once
// S5 · S23 시험용 가짜 exports 서버(PRD R16 계약) — FakeHttpServer(127.0.0.1, listen(0) = OS 가 고른 포트) 위에 작업 표를 둔다.
// 작업 상태는 시험이 직접 옮긴다(setState · makeReady) — 시각 · 타이머에 기대지 않으므로 시험은 조건 대기로만 확인한다.
#include <QCryptographicHash>
#include <QMap>
#include <QString>
#include <nlohmann/json.hpp>

#include "common/json_util.h"
#include "support/fake_http_server.h"

namespace nvr::client::test {

class FakeExports {
 public:
  using json = nlohmann::json;
  using Request = FakeHttpServer::Request;
  using Response = FakeHttpServer::Response;

  FakeHttpServer http;
  json cameras = json::array();
  json regions = json::array();
  QMap<QString, json> jobs;  // id → GET /exports/{id} 응답
  QList<json> created;       // POST /exports 본문
  QByteArray file = QByteArray(200 * 1024, 'v');  // 모든 파일의 내용
  QString initial_state = QStringLiteral("queued");
  int create_status = 202;
  int estimate_status = 200;
  int file_delay_ms = 0;  // 다음 파일 응답 하나를 늦춘다(받는 중 상태를 만들려고)
  bool corrupt = false;   // 목록의 sha256 을 틀리게 준다
  int next = 1;

  bool start() {
    using nvr::client::ss;
    // 나중에 더한 라우트가 먼저 맞춰진다 — 앞부분 일치(/exports/…)를 먼저 넣어 /exports/estimate 가 이기게 한다
    // /api/v1/exports/{id}[/files/{n} | /approve | /reject | /close]
    auto split = [](const Request& req) { return req.path.mid(QStringLiteral("/api/v1/exports/").size()).split(QLatin1Char('/')); };
    http.route("GET", "/api/v1/exports/", [this, split](const Request& req) {
      const QStringList p = split(req);
      if (!jobs.contains(p[0])) return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없음"));
      if (p.size() == 1) return Response::json(200, jobs[p[0]]);
      return serveFile(req);
    }, true);
    http.route("DELETE", "/api/v1/exports/", [this, split](const Request& req) {
      const QString id = split(req)[0];
      if (jobs.contains(id)) jobs[id]["state"] = "cancelled";
      return Response::json(200, json::object());
    }, true);
    http.route("POST", "/api/v1/exports/", [this, split](const Request& req) {
      const QStringList p = split(req);
      if (!jobs.contains(p[0]) || p.size() < 2) return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없음"));
      json& j = jobs[p[0]];
      if (p[1] == QLatin1String("approve")) j["state"] = "queued";
      if (p[1] == QLatin1String("reject")) j["state"] = "rejected";
      if (p[1] == QLatin1String("close")) j["ledger_state"] = "closed";
      return Response::json(200, j);
    }, true);
    http.route("GET", "/api/v1/cameras", [this](const Request&) { return Response::json(200, cameras); });
    http.route("GET", "/api/v1/regions", [this](const Request&) { return Response::json(200, regions); });
    http.route("GET", "/api/v1/exports", [this](const Request&) {
      json arr = json::array();
      for (const json& j : jobs) arr.push_back(j);
      return Response::json(200, arr);
    });
    http.route("POST", "/api/v1/exports/estimate", [this](const Request& req) {
      if (estimate_status != 200) return Response::error(estimate_status, QStringLiteral("x"), QStringLiteral("x"));
      const json b = req.json();
      json out = json::array();
      const qint64 from = b.value("from_us", qint64(0)), to = b.value("to_us", qint64(0));
      int i = 0;
      for (const json& c : b.value("cameras", json::array())) {
        json e = {{"camera", c}, {"recorded_us", to - from}, {"bytes", 1024 * 1024}, {"files", 1},
                  {"gaps", json::array()}, {"forbidden", json::array()}, {"other_node", json::array()}};
        if (i++ == 1) {  // 두 번째 카메라는 공백 하나(10초)
          e["gaps"] = json::array({json::array({from + 60'000'000, from + 70'000'000})});
          e["recorded_us"] = to - from - 10'000'000;
          e["files"] = 2;
        }
        out.push_back(e);
      }
      return Response::json(200, {{"cameras", out}});
    });
    http.route("POST", "/api/v1/exports", [this](const Request& req) {
      created << req.json();
      if (create_status != 202) return Response::error(create_status, QStringLiteral("unsupported"), QStringLiteral("거절"));
      const QString id = QStringLiteral("ex%1").arg(next++);
      json j = req.json();
      j.erase("password");
      j["id"] = ss(id);
      j["state"] = ss(initial_state);
      j["progress"] = 0.0;
      j["created_by"] = "op1";
      j["files"] = json::array();
      jobs[id] = j;
      return Response::json(202, {{"id", ss(id)}});
    });
    return http.listen(0);
  }

  QString sha() const { return QString::fromLatin1(QCryptographicHash::hash(file, QCryptographicHash::Sha256).toHex()); }

  void setState(const QString& id, const char* state, double progress = 0) {
    jobs[id]["state"] = state;
    jobs[id]["progress"] = progress;
  }

  // 파일 n 개를 만들어 ready 로
  void makeReady(const QString& id, int n = 1, const char* state = "ready") {
    json files = json::array();
    for (int i = 0; i < n; ++i)
      files.push_back({{"n", i},
                       {"name", nvr::client::ss(QStringLiteral("cam1_20261023_140000-140500_%1.mp4").arg(i))},
                       {"camera", "cam1"},
                       {"bytes", file.size()},
                       {"sha256", nvr::client::ss(corrupt ? QString(64, QLatin1Char('0')) : sha())},
                       {"ready", true}});
    jobs[id]["files"] = files;
    jobs[id]["state"] = state;
    jobs[id]["progress"] = 1.0;
    jobs[id]["ledger_state"] = "open";
  }

  QList<Request> fileRequests() const {
    QList<Request> out;
    for (const Request& r : http.requests())
      if (r.method == "GET" && r.path.contains(QLatin1String("/files/"))) out << r;
    return out;
  }

 private:
  Response serveFile(const Request& req) {
    Response r;
    const QByteArray range = req.header("range");
    qint64 from = 0;
    if (range.startsWith("bytes=")) from = range.mid(6, range.indexOf('-') - 6).toLongLong();
    const QByteArray etag = "\"" + sha().toLatin1() + "\"";
    const bool honour = from > 0 && (req.header("if-range").isEmpty() || req.header("if-range") == etag);
    r.status = honour ? 206 : 200;
    r.body = honour ? file.mid(from) : file;
    r.headers << qMakePair(QByteArray("Content-Type"), QByteArray("application/octet-stream")) << qMakePair(QByteArray("ETag"), etag);
    if (honour)
      r.headers << qMakePair(QByteArray("Content-Range"),
                             "bytes " + QByteArray::number(from) + "-" + QByteArray::number(file.size() - 1) + "/" +
                                 QByteArray::number(file.size()));
    r.delay_ms = file_delay_ms;
    file_delay_ms = 0;
    return r;
  }
};

}  // namespace nvr::client::test
