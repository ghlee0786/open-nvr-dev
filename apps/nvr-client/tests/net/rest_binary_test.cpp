// V7a: REST 응답이 application/octet-stream 이면 바이트 그대로와 Content-Disposition 의 파일 이름을 돌려준다(설정 백업 파일).
// 오류는 지금처럼 {"error":{code,message}} 를 읽는다.
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using Response = FakeHttpServer::Response;

TEST(RestBinary, OctetStreamKeepsBytesAndFilename) {
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  const QByteArray file("NCB\x00\x01\xff binary", 14);
  http.route("POST", QStringLiteral("/api/v1/system/config-backup"), [&](const FakeHttpServer::Request& req) {
    if (req.json().value("password", "") != "Backup#Pass12") return Response::error(400, QStringLiteral("weak_password"), QStringLiteral("약한 비밀번호"));
    Response r;
    r.status = 200;
    r.headers = {{"Content-Type", "application/octet-stream"},
                 {"Content-Disposition", "attachment; filename=\"nvr-config-A-20261126T000000Z.ncb\""}};
    r.body = file;
    return r;
  });
  net::RestClient rest;
  rest.setBaseUrl(http.url());
  std::optional<net::ApiResult> got;
  rest.post(QStringLiteral("/api/v1/system/config-backup"), {{"password", "Backup#Pass12"}}, [&](net::ApiResult r) { got = r; });
  ASSERT_TRUE(waitFor([&] { return got.has_value(); }));
  EXPECT_TRUE(got->ok);
  EXPECT_EQ(got->bytes, file);
  EXPECT_EQ(got->filename, QStringLiteral("nvr-config-A-20261126T000000Z.ncb"));
  EXPECT_TRUE(got->error.code.isEmpty());

  got.reset();
  rest.post(QStringLiteral("/api/v1/system/config-backup"), {{"password", "x"}}, [&](net::ApiResult r) { got = r; });
  ASSERT_TRUE(waitFor([&] { return got.has_value(); }));
  EXPECT_FALSE(got->ok);
  EXPECT_EQ(got->error.code, QStringLiteral("weak_password"));
  EXPECT_TRUE(got->bytes.isEmpty());
}

// U-054 K2 ④: 진단 패키지는 비밀번호가 없으면 application/zip 으로 온다(서버 app/diagnostics.cpp:113) — 그것도 파일 응답
TEST(RestBinary, ZipKeepsBytesAndFilename) {
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  const QByteArray file("PK\x03\x04\x00\xff zip", 10);
  http.route("POST", QStringLiteral("/api/v1/system/diagnostics"), [&](const FakeHttpServer::Request&) {
    Response r;
    r.status = 200;
    r.headers = {{"Content-Type", "application/zip"},
                 {"Content-Disposition", "attachment; filename=\"diagnostics-20261129T010203Z.zip\""}};
    r.body = file;
    return r;
  });
  net::RestClient rest;
  rest.setBaseUrl(http.url());
  std::optional<net::ApiResult> got;
  rest.post(QStringLiteral("/api/v1/system/diagnostics"), nlohmann::json::object(), [&](net::ApiResult r) { got = r; });
  ASSERT_TRUE(waitFor([&] { return got.has_value(); }));
  EXPECT_TRUE(got->ok);
  EXPECT_EQ(got->bytes, file);
  EXPECT_EQ(got->filename, QStringLiteral("diagnostics-20261129T010203Z.zip"));
}

// V7b: 본문을 그대로 보내기(multipart) — Content-Type 과 바이트가 그대로 가고, 응답은 post 와 같이 읽는다
TEST(RestBinary, PostRawSendsBodyAndContentType) {
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  QByteArray got_type, got_body;
  http.route("POST", QStringLiteral("/api/v1/system/config-restore"), [&](const FakeHttpServer::Request& req) {
    got_type = req.header("content-type");
    got_body = req.body;
    return Response::json(200, {{"ok", true}});
  });
  net::RestClient rest;
  rest.setBaseUrl(http.url());
  const QByteArray body("--b\r\nContent-Disposition: form-data; name=\"x\"\r\n\r\n1\r\n--b--\r\n");
  std::optional<net::ApiResult> got;
  rest.postRaw(QStringLiteral("/api/v1/system/config-restore"), body, "multipart/form-data; boundary=b", [&](net::ApiResult r) { got = r; });
  ASSERT_TRUE(waitFor([&] { return got.has_value(); }));
  EXPECT_TRUE(got->ok);
  EXPECT_EQ(got->body["ok"], true);
  EXPECT_EQ(got_type, QByteArray("multipart/form-data; boundary=b"));
  EXPECT_EQ(got_body, body);
}
