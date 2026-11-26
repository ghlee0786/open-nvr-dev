// 반동기 확인이 시간 안에 끝나지 않은 쓰기(PRD R7.4)는 504 replication_pending · details.seq 로 알린다(U-019 H2 C2).
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "api/api_server.h"
#include "auth/auth_service.h"
#include "db/database.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

TEST(ReplicationPending, ApiAnswers504WithSeq) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir dir;
  auto db = db::Database::open(dir.path() / "nvr.db");
  auth::AuthOptions opts;
  opts.password_iterations = 1000;
  opts.background = false;
  auth::AuthService auth(*db, opts);
  api::ApiServer api(auth);
  api.publicRoute("POST", "/api/v1/test/pending",
                  [](const httplib::Request&, httplib::Response&) { throw db::ReplicationPending(42); });
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  httplib::Client cli("127.0.0.1", api.port());
  auto r = cli.Post("/api/v1/test/pending", "{}", "application/json");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 504);
  const json body = json::parse(r->body);
  EXPECT_EQ(body["error"]["code"], "replication_pending");
  EXPECT_EQ(body["error"]["details"]["seq"], 42);
  api.stop();
}
