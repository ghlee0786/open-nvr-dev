#pragma once
// 감사(S20) 시험 공통 — 캔버스(Audit.dc.html) 처음 상태의 감사 로그 11행을 서버 감사 행 꼴(GET /api/v1/audit)로 만들고,
// 대장 탭용 행(열람 · 반출 · 파기)과 마지막 자동 검증 행을 더한 가짜 서버를 띄운다.
#include <algorithm>

#include <QCryptographicHash>
#include <QDateTime>
#include <QStringList>
#include <QTimeZone>
#include <QUrlQuery>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "support/fake_http_server.h"

namespace nvr::client::test::audit {

using nlohmann::json;
using Response = FakeHttpServer::Response;

inline QTimeZone seoul() { return QTimeZone(QByteArrayLiteral("Asia/Seoul")); }

inline qint64 kst(int y, int mo, int d, int h, int mi, int s = 0) {
  return QDateTime(QDate(y, mo, d), QTime(h, mi, s), seoul()).toMSecsSinceEpoch() * 1000;
}

// 시각 고정: 2026-10-23 15:00 KST
inline qint64 nowUs() { return kst(2026, 10, 23, 15, 0); }

inline std::string hexOf(qint64 seq) {
  // 행 번호에서 만든 가짜 HMAC(64 hex) — 줄임 표시 "abcd…ef" 를 시험한다
  std::string out;
  quint64 x = static_cast<quint64>(seq) * 2654435761ULL + 40503ULL;
  static const char* digits = "0123456789abcdef";
  for (int i = 0; i < 64; ++i) {
    x = x * 6364136223846793005ULL + 1442695040888963407ULL;
    out += digits[(x >> 60) & 0xF];
  }
  return out;
}

inline json row(qint64 seq, qint64 ts, const std::string& user, const std::string& ip, const std::string& category,
                const std::string& action, const std::string& target, const std::string& result,
                const std::string& reason, json detail = nullptr) {
  return {{"seq", seq},
          {"node_id", "NODE-A"},
          {"epoch", 7},
          {"ts_us", ts},
          {"user_id", user == "system" ? json(nullptr) : json("u-" + user)},
          {"username", user},
          {"ip", ip.empty() ? json(nullptr) : json(ip)},
          {"action", action},
          {"target", target.empty() ? json(nullptr) : json(target)},
          {"result", result},
          {"reason", reason.empty() ? json(nullptr) : json(reason)},
          {"detail", std::move(detail)},
          {"category", category},
          {"chain", hexOf(seq)}};
}

// 캔버스 감사 로그 11행(최근 것부터, seq 48213 → 48203)
inline json canvasLog() {
  return json::array({
      row(48213, kst(2026, 10, 23, 14, 31, 2), "park.op", "10.0.1.23", "view", "playback.view",
          "BulletCam1 · 10-23 09:00–09:20", "denied", "권한 없음 · 101호 재생 거부 규칙",
          {{"camera_name", "BulletCam1"}, {"from_us", kst(2026, 10, 23, 9, 0)}, {"to_us", kst(2026, 10, 23, 9, 20)}}),
      row(48212, kst(2026, 10, 23, 14, 28, 40), "kim.operator", "10.0.1.22", "export", "export.create",
          "정문 PTZ-01 외 1 · 14:03–14:08", "ok", "수사 협조 공문 2026-1023-17호 · SHA-256 9f2c…a1",
          {{"job", "EX-1023-03"},
           {"purpose", "수사 협조"},
           {"format", "nvb"},
           {"cameras", {"정문 PTZ-01", "정문 PTZ-02"}},
           {"from_us", kst(2026, 10, 23, 14, 3)},
           {"to_us", kst(2026, 10, 23, 14, 8)}}),
      row(48211, kst(2026, 10, 23, 14, 20, 13), "admin", "10.0.1.10", "config", "camera.update", "정문 PTZ-01", "ok", "",
          {{"segment_seconds", {4, 6}}}),
      row(48210, kst(2026, 10, 23, 14, 2, 55), "choi.op", "10.0.1.24", "auth", "auth.login", "", "failed",
          "5회째 → 계정 10분 잠금"),
      row(48209, kst(2026, 10, 23, 13, 47, 10), "admin", "10.0.1.10", "perm", "role.update", "정문 관제요원", "ok",
          "101호 재생 거부 추가 · 세션 1개 끊김"),
      row(48208, kst(2026, 10, 23, 11, 15, 31), "kim.operator", "10.0.1.22", "security", "ptz.session", "정문 PTZ-01", "ok",
          "프리셋 2 · 우선순위 60"),
      row(48207, kst(2026, 10, 23, 9, 0, 1), "system", "", "security", "crypto.selftest", "kcrypto 1.0.0", "ok",
          "KAT 14 · 무결성 일치"),
      row(48206, kst(2026, 10, 23, 0, 5, 0), "system", "", "retention", "crypto.shred", "2026-09-22 · 48대", "ok",
          "retention", {{"day", "2026-09-22"}, {"camera", "cam-01"}}),
      row(48205, kst(2026, 10, 22, 23, 58, 12), "lee.sec", "10.0.1.11", "auth", "auth.unlock_account", "choi.op", "ok",
          "본인 확인 후"),
      row(48204, kst(2026, 10, 22, 18, 2, 40), "admin", "10.0.1.10", "config", "audio.policy", "로비 DomeCam1", "failed",
          "사유 미입력"),
      row(48203, kst(2026, 10, 11, 3, 12, 44), "system", "", "config", "cluster.failover", "epoch 6", "ok",
          "하트비트 3회 실패 + 증인 확인"),
  });
}

// 대장 탭에만 보이는 행(감사 로그 탭의 11행 밖 — 가짜 서버는 분류 조회에서만 더한다)
inline json ledgerExtra() {
  return json::array({
      row(48190, kst(2026, 10, 23, 14, 5, 20), "kim.operator", "10.0.1.22", "view", "playback.view", "정문 PTZ-01", "ok", "",
          {{"camera_name", "정문 PTZ-01"},
           {"from_us", kst(2026, 10, 23, 14, 3)},
           {"to_us", kst(2026, 10, 23, 14, 8)},
           {"watched_s", 400},
           {"via", "event"}}),
      row(48189, kst(2026, 10, 23, 10, 0, 0), "kim.operator", "10.0.1.22", "view", "live.view", "정문 PTZ-01", "ok", ""),
      row(48188, kst(2026, 10, 23, 14, 40, 0), "kim.operator", "10.0.1.22", "export", "export.download", "EX-1023-03", "ok",
          "", {{"job", "EX-1023-03"}, {"sha256", "9f2c00000000000000000000000000000000000000000000000000000000a1"}}),
      row(48187, kst(2026, 10, 23, 14, 30, 0), "admin", "10.0.1.10", "export", "export.approve", "EX-1023-03", "ok", "",
          {{"job", "EX-1023-03"}}),
      row(48186, kst(2026, 10, 22, 9, 40, 15), "lee.sec", "10.0.1.11", "export", "export.create", "EX-1022-02", "ok",
          "정보주체 열람 요구",
          {{"job", "EX-1022-02"},
           {"kind", "subject_request"},
           {"approval_required", true},
           {"due_us", kst(2026, 10, 31, 9, 40)},
           {"mask", true},
           {"camera_name", "로비 DomeCam1"},
           {"from_us", kst(2026, 10, 21, 18, 0)},
           {"to_us", kst(2026, 10, 21, 18, 10)}}),
      row(48185, kst(2026, 10, 15, 11, 30, 0), "admin", "10.0.1.10", "export", "export.reject", "EX-1015-01", "ok",
          "공문 미첨부", {{"job", "EX-1015-01"}}),
      row(48184, kst(2026, 10, 15, 11, 20, 7), "kim.operator", "10.0.1.22", "export", "export.create", "EX-1015-01", "ok",
          "수사 협조", {{"job", "EX-1015-01"}, {"purpose", "수사 협조"}, {"camera_name", "주차 BulletCam6"}}),
      row(48183, kst(2026, 10, 23, 0, 5, 1), "system", "", "retention", "crypto.shred", "cam-02 · 2026-09-22", "ok",
          "retention", {{"day", "2026-09-22"}, {"camera", "cam-02"}}),
      row(48182, kst(2026, 10, 23, 0, 4, 59), "system", "", "retention", "rec.delete", "cam-01", "ok", "retention",
          {{"day", "2026-09-22"}, {"camera", "cam-01"}, {"files", 24}}),
      row(48181, kst(2026, 10, 23, 0, 4, 58), "system", "", "retention", "rec.delete", "cam-02", "ok", "retention",
          {{"day", "2026-09-22"}, {"camera", "cam-02"}, {"files", 24}}),
      row(48170, kst(2026, 10, 22, 0, 5, 0), "system", "", "retention", "crypto.shred", "cam-01 · 2026-09-21", "failed",
          "retention", {{"day", "2026-09-21"}, {"camera", "cam-01"}}),
  });
}

// 서버의 마지막 체인 검증 행(매시 자동 검증) — 캔버스 "✓ 체인 검증 통과 · 48,213행 · 14:30 검증"
inline json lastVerifyRow() {
  return row(48214, kst(2026, 10, 23, 14, 30, 0), "system", "", "audit", "audit.verify", "0-", "ok", "",
             {{"ok", true},
              {"empty", false},
              {"rows", 48213},
              {"first_seq", 1},
              {"last_seq", 48213},
              {"first_bad_seq", nullptr},
              {"anchor", {{"seq", 48000}, {"ok", true}, {"source", "peer"}}}});
}

// 가짜 감사 서버 — 조회 조건(category · user · action)을 서버처럼 거른다.
struct AuditServer {
  FakeHttpServer http;
  json log = canvasLog();
  json extra = ledgerExtra();
  json verify_row = lastVerifyRow();
  int list_status = 200;
  json verify_body = {{"ok", true}, {"empty", false}, {"rows", 48215}, {"first_seq", 1}, {"last_seq", 48215},
                      {"first_bad_seq", nullptr}, {"anchor", {{"seq", 48000}, {"ok", true}, {"source", "peer"}}}};
  int verify_status = 200;
  int verify_delay_ms = 0;
  QByteArray csv = QByteArrayLiteral("seq,node_id,ts_us\r\n48213,NODE-A,1\r\n48212,NODE-A,2\r\n");
  QByteArray csv_sha;  // 비면 맞는 값
  int csv_status = 200;

  bool start(net::RestClient* rest) {
    if (!http.listen()) return false;
    http.route("GET", QStringLiteral("/api/v1/audit"), [this](const FakeHttpServer::Request& req) {
      if (list_status != 200) return Response::error(list_status, QStringLiteral("x"), QStringLiteral("목록 실패"));
      const QString action = req.query.queryItemValue(QStringLiteral("action"));
      if (action == QLatin1String("audit.verify")) return Response::json(200, json::array({verify_row}));
      const std::string category = req.query.queryItemValue(QStringLiteral("category")).toStdString();
      const std::string user = req.query.queryItemValue(QStringLiteral("user"), QUrl::FullyDecoded).toStdString();
      json out = json::array();
      auto take = [&](const json& rows) {
        for (const json& r : rows) {
          if (!category.empty() && r["category"] != category) continue;
          if (!user.empty() && r["username"] != user) continue;
          out.push_back(r);
        }
      };
      take(log);
      if (!category.empty()) take(extra);
      std::sort(out.begin(), out.end(), [](const json& a, const json& b) { return a["seq"] > b["seq"]; });
      return Response::json(200, out);
    });
    http.route("POST", QStringLiteral("/api/v1/audit/verify"), [this](const FakeHttpServer::Request&) {
      Response r = verify_status == 200 ? Response::json(200, verify_body)
                                        : Response::error(verify_status, QStringLiteral("x"), QStringLiteral("검증 실패"));
      r.delay_ms = verify_delay_ms;
      return r;
    });
    http.route("GET", QStringLiteral("/api/v1/audit/export"), [this](const FakeHttpServer::Request&) {
      if (csv_status != 200) return Response::error(csv_status, QStringLiteral("x"), QStringLiteral("내보내기 실패"));
      Response r;
      r.status = 200;
      r.body = csv;
      r.headers << qMakePair(QByteArrayLiteral("Content-Type"), QByteArrayLiteral("text/csv; charset=utf-8"));
      const QByteArray sha =
          csv_sha.isEmpty() ? QCryptographicHash::hash(csv, QCryptographicHash::Sha256).toHex() : csv_sha;
      r.headers << qMakePair(QByteArrayLiteral("X-Content-SHA256"), sha);
      r.headers << qMakePair(QByteArrayLiteral("X-NVR-Audit-Checkpoint"),
                             QByteArrayLiteral(R"({"node_id":"NODE-A","seq":48000,"rows":48000,"chain_head":"ab"})"));
      return r;
    });
    rest->setBaseUrl(http.url());
    rest->setToken(QStringLiteral("tok-aud"));
    return true;
  }
};

}  // namespace nvr::client::test::audit
