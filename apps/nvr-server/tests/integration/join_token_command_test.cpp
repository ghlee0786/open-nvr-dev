// nvr-server cluster join-token(PRD R22.13 창 7 · R17.4 예외 · Q51 「가」) — 첫 노드 설치 끝에 설치판이 부른다. 클러스터 CA 가
// 없으면 만들고, 일회용 · 1시간 토큰을 표준 출력 한 줄로 낸다. 감사 cluster.join_token 은 남되 토큰 값은 어디에도(감사 · 로그 ·
// nvr.db) 남지 않는다.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "nvrcore/encoding.h"
#include "server_env.h"

using namespace itest;
namespace fs = std::filesystem;

namespace {

std::string slurpFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

}  // namespace

TEST(JoinTokenCommand, PrintsOneShotTokenAuditsWithoutTheValue) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  srv.start();  // 데이터 폴더 · 키 · 감사 체인을 만든다
  srv.kill();
  ASSERT_EQ(srv.command({"cluster", "join-token"}, "join-token.out"), 0) << slurpFile(tmp.path() / "srv" / "join-token.out");
  const std::string out = slurpFile(tmp.path() / "srv" / "join-token.out");
  const auto at = out.find("nvrj1.");
  ASSERT_NE(at, std::string::npos) << out;
  const std::string token = out.substr(at, out.find_first_of("\r\n", at) - at);
  // 형식(PRD R17.4): "nvrj1." + base64(JSON {url, ca_fp, secret, exp_us})
  const auto raw = nvr::base64Decode(token.substr(6));
  ASSERT_TRUE(raw) << token;
  const json t = json::parse(std::string(raw->begin(), raw->end()), nullptr, false);
  ASSERT_TRUE(t.is_object()) << token;
  EXPECT_EQ(t.value("ca_fp", "").size(), 64u);
  EXPECT_GT(t.value("exp_us", int64_t{0}), 0);
  EXPECT_NE(out.find("만료(UTC): "), std::string::npos) << "만료 시각을 보여야 한다(U-051)";
  EXPECT_EQ(t.value("node_fp", "").size(), 64u) << "첫 노드 노드 인증서 지문(J3 — 합류 쪽 고정 확인)";
  const std::string secret = t.value("secret", "");
  ASSERT_FALSE(secret.empty());

  // 토큰 값(비밀)은 감사 · 로그 · nvr.db 어디에도 없다. 감사 행은 있다.
  bool audited = false;
  for (const auto& e : fs::recursive_directory_iterator(srv.dataDir())) {
    if (!e.is_regular_file()) continue;
    const std::string body = slurpFile(e.path());
    EXPECT_EQ(body.find(secret), std::string::npos) << nvr::test::utf8Path(e.path()) << " 에 토큰 비밀이 있다";
    if (e.path().filename().string().rfind("audit", 0) == 0 && body.find("cluster.join_token") != std::string::npos)
      audited = true;
  }
  EXPECT_TRUE(audited) << "감사 cluster.join_token 이 없다";
}
