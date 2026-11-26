// systemd-creds KWK 공급자(PRD R1.5, Linux): 노드마다 자격 nvr-kwk-<node_id> 를 따로 둔다 — 같은 호스트에서 노드를 새로
// 만들어도 이미 있던 노드의 KEK 가 풀린다. kdf 에 cred 가 없는 옛 KEK 파일은 옛 자격 nvr-kwk 로 푼다.
// 실제 systemd-creds 와 /etc/credstore.encrypted(root)를 쓴다 — 서버 프로세스를 띄우는 통합 시험과 같은 조건이다.
#ifndef _WIN32

#include <sqlite3.h>
#include <stdlib.h>

#include <fstream>
#include <iterator>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "nvrcore/uuid.h"
#include "nvrstore/keys.h"
#include "test_util.h"

namespace nvr::store::test {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

const fs::path kCredDir = "/etc/credstore.encrypted";

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// <data>/keys 의 kek-*.bin 하나(활성 KEK)
fs::path kekFile(const fs::path& data) {
  for (const auto& e : fs::directory_iterator(data / "keys"))
    if (e.path().filename().string().rfind("kek-", 0) == 0) return e.path();
  return {};
}

class SystemdKwk : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK) << kc_last_error(); }
  // 시험이 만든 자격(nvr-kwk-<node>)은 끝에 지운다. 옛 공용 nvr-kwk 는 건드리지 않는다.
  void TearDown() override {
    for (const auto& n : nodes_) fs::remove(kCredDir / ("nvr-kwk-" + n));
    if (had_env_) unsetenv("CREDENTIALS_DIRECTORY");
  }
  std::string newNode() { return nodes_.emplace_back(nvr::Uuid::generate().str()); }

  std::vector<std::string> nodes_;
  bool had_env_ = false;
};

TEST_F(SystemdKwk, EachNodeKeepsItsOwnCredential) {
  const std::string legacy_before = readAll(kCredDir / "nvr-kwk");
  nvr::test::TempDir a_dir, b_dir;
  auto provider = makeSystemdKwkProvider();
  const std::string a = newNode(), b = newNode();
  std::string a_kek;
  {
    auto ks = KeyStore::open(a_dir.path(), *provider, a);
    a_kek = ks->kekId();
  }
  { auto ks = KeyStore::open(b_dir.path(), *provider, b); }

  EXPECT_TRUE(fs::exists(kCredDir / ("nvr-kwk-" + a)));
  EXPECT_TRUE(fs::exists(kCredDir / ("nvr-kwk-" + b)));
  const auto j = json::parse(readAll(kekFile(a_dir.path())));
  EXPECT_EQ(j["kdf"], json({{"cred", "nvr-kwk-" + a}}));
  EXPECT_EQ(readAll(kCredDir / "nvr-kwk"), legacy_before);  // 옛 공용 자격은 그대로

  // 두 번째 노드를 만든 뒤에도 첫 노드의 KEK 가 풀린다.
  auto again = KeyStore::open(a_dir.path(), *provider, a);
  EXPECT_EQ(again->kekId(), a_kek);
}

TEST_F(SystemdKwk, LegacyKekFileWithoutCredUsesNvrKwk) {
  nvr::test::TempDir data, creds;
  auto provider = makeSystemdKwkProvider();
  const std::string node = newNode();
  { auto ks = KeyStore::open(data.path(), *provider, node); }

  // 노드별 자격의 KWK 를 옛 이름 nvr-kwk 로 옮긴 옛 설치를 만든다: 서비스 유닛이 풀어 준 자리($CREDENTIALS_DIRECTORY/nvr-kwk)
  // 에 KWK 를 두고, kek-<id>.bin 의 kdf 와 keys.db 의 kwk_kdf 를 비우고, 노드별 자격 파일은 지운다.
  const std::string cred_kdf = json({{"cred", "nvr-kwk-" + node}}).dump();
  const auto kwk = provider->load(KwkScope{data.path() / "keys", node}, cred_kdf);
  std::ofstream(creds.path() / "nvr-kwk", std::ios::binary).write(reinterpret_cast<const char*>(kwk.data()), kwk.size());
  ASSERT_EQ(setenv("CREDENTIALS_DIRECTORY", creds.path().c_str(), 1), 0);
  had_env_ = true;

  const fs::path kek = kekFile(data.path());
  auto j = json::parse(readAll(kek));
  j["kdf"] = nullptr;
  std::ofstream(kek, std::ios::binary | std::ios::trunc) << j.dump();
  sqlite3* db = nullptr;
  ASSERT_EQ(sqlite3_open((data.path() / "keys" / "keys.db").c_str(), &db), SQLITE_OK);
  ASSERT_EQ(sqlite3_exec(db, "UPDATE meta SET v='' WHERE k='kwk_kdf'", nullptr, nullptr, nullptr), SQLITE_OK);
  sqlite3_close(db);
  fs::remove(kCredDir / ("nvr-kwk-" + node));

  auto ks = KeyStore::open(data.path(), *provider, node);
  EXPECT_FALSE(ks->kekId().empty());
}

TEST_F(SystemdKwk, RefusesNodeIdThatIsNotACredentialName) {
  nvr::test::TempDir data;
  auto provider = makeSystemdKwkProvider();
  std::string kdf;
  EXPECT_THROW(provider->create(KwkScope{data.path(), "a b;touch x"}, kdf), std::runtime_error);
  EXPECT_THROW(provider->load(KwkScope{data.path(), "n"}, R"({"cred":"../x"})"), std::runtime_error);
}

}  // namespace
}  // namespace nvr::store::test

#endif  // !_WIN32
