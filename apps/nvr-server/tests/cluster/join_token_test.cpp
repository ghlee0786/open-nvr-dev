// 이중화 일회용 조인 토큰(PRD R17.4 예외 · Q51 「가」 · R22.13 창 7) — 첫 노드가 발급하고, 7444 의 인증서 없는 등록 경로가
// 확인한다. 저장은 비밀의 해시만, 한 번 쓰면 끝, 1시간 뒤 만료. 합류 쪽은 토큰 안 클러스터 CA 지문으로 첫 노드를 확인한다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <chrono>

#include "cluster/join_token.h"
#include "db/database.h"
#include "nvrtls/cert_store.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using namespace nvr::server;
using cluster::JoinCheck;
using namespace std::chrono_literals;

namespace {

struct NoWrap : nvr::tls::IKeyWrap {
  std::vector<uint8_t> wrap(std::span<const uint8_t> p) override { return {p.begin(), p.end()}; }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> w) override { return {w.data(), w.size()}; }
};

}  // namespace

TEST(JoinToken, EncodeDecodeRoundTripAndRejectsGarbage) {
  cluster::JoinToken t{"https://nvr-a:7444", std::string(64, 'a'), "c2VjcmV0", 1'800'000'000'000'000};
  const std::string s = cluster::encodeJoinToken(t);
  EXPECT_EQ(s.rfind("nvrj1.", 0), 0u);
  const auto back = cluster::decodeJoinToken(s);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->url, t.url);
  EXPECT_EQ(back->ca_fp, t.ca_fp);
  EXPECT_EQ(back->secret, t.secret);
  EXPECT_EQ(back->exp_us, t.exp_us);
  for (const char* bad : {"", "nvrj1.", "nvrj1.!!!", "nvrj2.e30", "hello"}) EXPECT_FALSE(cluster::decodeJoinToken(bad)) << bad;
}

// 한 번만 · 1시간 · 모르는 · 빈 비밀은 거부. 저장(nvr.db 로컬 값)에는 비밀이 없다. 살아 있는 토큰이 있을 때만 등록 문을 연다.
TEST(JoinToken, StoreIsOneShotExpiresAndKeepsOnlyHashes) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir tmp;
  auto db = db::Database::open(tmp.path() / "nvr.db");
  int64_t now = 1'800'000'000'000'000;
  cluster::JoinTokenStore store(*db, [&] { return now; });
  EXPECT_FALSE(store.anyLive());
  // 만료는 짧은 값(설정 cluster.join_token_ttl_s = 3600)으로 본다. 기본(설정 없음)은 시험용 1년(U-051).
  const auto a = store.issue("https://nvr-a:7444", std::string(64, 'f'), std::chrono::hours(1));
  const auto b = store.issue("https://nvr-a:7444", std::string(64, 'f'), std::chrono::hours(1));
  EXPECT_NE(a.secret, b.secret);
  EXPECT_EQ(a.exp_us, now + 3600LL * 1'000'000);
  EXPECT_EQ(store.issue("https://nvr-a:7444", "fp").exp_us, now + 365LL * 86'400 * 1'000'000);
  EXPECT_TRUE(store.anyLive());
  const std::string saved = db->localGet(cluster::kJoinTokensKey);
  EXPECT_EQ(saved.find(a.secret), std::string::npos) << "비밀을 그대로 저장했다";
  EXPECT_EQ(saved.find(b.secret), std::string::npos);

  EXPECT_EQ(store.consume(""), JoinCheck::Missing);
  EXPECT_EQ(store.consume("bm90LWlzc3VlZA"), JoinCheck::Unknown);
  EXPECT_EQ(store.consume(a.secret), JoinCheck::Ok);
  EXPECT_EQ(store.consume(a.secret), JoinCheck::Used);  // 재사용
  now += 3601LL * 1'000'000;
  EXPECT_EQ(store.consume(b.secret), JoinCheck::Expired);
  EXPECT_TRUE(store.anyLive());  // 1년짜리 하나가 아직 살아 있다
  now += 366LL * 86'400 * 1'000'000;
  EXPECT_FALSE(store.anyLive());

  // 다시 연 저장소도 같은 판정(로컬 값에 남는다)
  cluster::JoinTokenStore again(*db, [&] { return now; });
  EXPECT_EQ(again.consume(a.secret), JoinCheck::Used);
}

// 합류 쪽 확인: 첫 노드가 낸 인증서 체인의 클러스터 CA 지문이 토큰의 것과 같아야 한다 — 다른 CA 는 거부.
TEST(JoinToken, CaFingerprintPinsTheFirstNode) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir tmp;
  NoWrap w;
  nvr::tls::CertStore a(tmp.path() / "a", w), other(tmp.path() / "b", w);
  a.createClusterCa("cluster-a");
  other.createClusterCa("cluster-b");
  const std::string fp = cluster::caFingerprint(a.clusterCaPem());
  ASSERT_EQ(fp.size(), 64u);
  EXPECT_TRUE(cluster::caFingerprintMatches(a.clusterCaPem(), fp));
  EXPECT_FALSE(cluster::caFingerprintMatches(other.clusterCaPem(), fp));
  EXPECT_FALSE(cluster::caFingerprintMatches("not a pem", fp));
}
