// 노드 키 이전 · 카메라 비밀번호 봉투(PRD R1.5 · 작업 목록 A1): 1판이 KEK 로 직접 감싸 따로 두던 감사 키(keys/audit.key) ·
// 미디어 티켓 키(cluster_state "media.ticket_key") · 카메라 비밀번호(AAD "nvr-cred|<id>")를 node_keys · CK 봉투로 옮긴다.
// 1판의 값은 1판 서버와 같은 방법(KeyStore::wrap + 옛 용도 문자열)으로 만든다. KWK 는 시험용 메모리 공급자다.
#if defined(_MSC_VER)
#pragma warning(disable : 4996)  // 1판이 쓰던 옛 감사 API(AuditLog(Database&, key))로 1판 체인을 만든다
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <fstream>
#include <string>
#include <vector>

#include "app/node_keys.h"
#include "auth/audit_log.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/uuid.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using namespace nvr::server;
using nvr::store::NodeKeyKind;

namespace {

// KWK 를 메모리에만 두는 공급자. 이름은 keys.db 의 CHECK 가 받는 운영 공급자 이름을 빌린다.
class MemoryKwk : public nvr::store::IKwkProvider {
 public:
  std::string name() const override { return "systemd-creds"; }
  kcrypto::SecretBytes create(const nvr::store::KwkScope&, std::string& kdf) override {
    kdf.clear();
    kc_random(kwk_.data(), kwk_.size());
    return kcrypto::SecretBytes(kwk_.data(), kwk_.size());
  }
  kcrypto::SecretBytes load(const nvr::store::KwkScope&, const std::string&) override {
    return kcrypto::SecretBytes(kwk_.data(), kwk_.size());
  }
  void destroy(const nvr::store::KwkScope&) override {}

 private:
  std::vector<uint8_t> kwk_ = std::vector<uint8_t>(32);
};

std::vector<uint8_t> randomKey() {
  std::vector<uint8_t> k(32);
  kc_random(k.data(), k.size());
  return k;
}

std::vector<uint8_t> bytes(const std::string& s) { return {s.begin(), s.end()}; }

class NodeKeysTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    node_uuid_ = nvr::Uuid::generate().str();
    keys_ = nvr::store::KeyStore::open(dir_.path(), kwk_, node_uuid_);
  }

  nvr::test::TempDir dir_;
  MemoryKwk kwk_;
  std::unique_ptr<db::Database> db_;
  std::string node_uuid_;
  std::unique_ptr<nvr::store::KeyStore> keys_;
};

}  // namespace

TEST_F(NodeKeysTest, LegacyAuditKeyFileMovesToNodeKeysAndOldChainStillVerifies) {
  // 1판: 감사 키를 KEK 로 감싸 keys/audit.key 에 두고 그 키로 체인을 썼다.
  auto legacy = randomKey();
  {
    auth::AuditLog audit(*db_, legacy);
    for (int i = 0; i < 3; ++i) audit.write("u1", "admin", "camera.update", "cam-" + std::to_string(i), "", "127.0.0.1");
  }
  const fs::path file = dir_.path() / "keys" / "audit.key";
  {
    const auto sealed = keys_->wrap("nvr-audit-key", legacy);
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(sealed.data()),
                                                static_cast<std::streamsize>(sealed.size()));
  }

  EXPECT_TRUE(app::migrateAuditKeyFile(*keys_, dir_.path()));
  EXPECT_FALSE(fs::exists(file));
  const auto k = keys_->nodeKey(NodeKeyKind::Audit);
  ASSERT_EQ(k.key.size(), legacy.size());
  EXPECT_TRUE(std::equal(legacy.begin(), legacy.end(), k.key.data()));

  // 새 키(node_keys.audit)로 연 감사 로그가 1판 체인을 검증하고 이어 쓴다.
  auth::AuditLog audit(*db_, std::vector<uint8_t>(k.key.data(), k.key.data() + k.key.size()));
  EXPECT_TRUE(audit.verifyChain());
  audit.write("u1", "admin", "camera.update", "cam-9", "", "127.0.0.1");
  EXPECT_TRUE(audit.verifyChain());

  // 두 번째 시작은 할 일이 없다.
  EXPECT_FALSE(app::migrateAuditKeyFile(*keys_, dir_.path()));
}

TEST_F(NodeKeysTest, AuditKeyMigrationResumesWithoutAddingAnotherVersion) {
  // 옮긴 뒤 파일을 지우기 전에 멈춘 경우 — 다시 옮겨도 활성 버전이 늘지 않는다.
  auto legacy = randomKey();
  const auto sealed = keys_->wrap("nvr-audit-key", legacy);
  const fs::path file = dir_.path() / "keys" / "audit.key";
  for (int i = 0; i < 2; ++i) {
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(sealed.data()),
                                                static_cast<std::streamsize>(sealed.size()));
    EXPECT_TRUE(app::migrateAuditKeyFile(*keys_, dir_.path()));
  }
  EXPECT_EQ(keys_->nodeKey(NodeKeyKind::Audit).version, 1);
}

TEST_F(NodeKeysTest, UnreadableAuditKeyFileIsKept) {
  const fs::path file = dir_.path() / "keys" / "audit.key";
  std::ofstream(file, std::ios::binary) << std::string(60, 'x');
  EXPECT_THROW(app::migrateAuditKeyFile(*keys_, dir_.path()), std::runtime_error);
  EXPECT_TRUE(fs::exists(file));
}

TEST_F(NodeKeysTest, LegacyTicketRowMovesToNodeKeys) {
  auto legacy = randomKey();
  db_->localSet("media.ticket_key", nvr::base64Encode(keys_->wrap("nvr-ticket-key", legacy)));

  EXPECT_TRUE(app::migrateLegacyTicketKey(*db_, *keys_, "node-a"));
  EXPECT_EQ(db_->localGet("media.ticket_key"), "");
  app::NodeTicketKeys tickets(*keys_, "node-a");
  EXPECT_EQ(tickets.current(), legacy);
  EXPECT_FALSE(app::migrateLegacyTicketKey(*db_, *keys_, "node-a"));
}

TEST_F(NodeKeysTest, TicketKeyIsCreatedPerAudienceWhenThereIsNoLegacyRow) {
  EXPECT_FALSE(app::migrateLegacyTicketKey(*db_, *keys_, "node-a"));
  app::NodeTicketKeys a(*keys_, "node-a"), b(*keys_, "node-b");
  EXPECT_EQ(a.current().size(), 32u);
  EXPECT_EQ(a.current(), app::NodeTicketKeys(*keys_, "node-a").current());
  EXPECT_NE(a.current(), b.current());
}

TEST_F(NodeKeysTest, LegacyCameraPasswordIsRewrappedUnderConfigKey) {
  const std::string pw = "Cam!pass-2026";
  nvr::dto::Camera cam;
  cam.id = nvr::Uuid::generate().str();
  cam.name = "1판 카메라";
  cam.host = "127.0.0.1";
  db::CameraRepo repo(*db_);
  repo.put(cam, keys_->wrap("nvr-cred|" + cam.id, bytes(pw)));

  app::ConfigSecretBox box(*keys_);
  // 다시 감싸기 전에도 옛 값을 푼다(카메라가 그대로 붙는다).
  EXPECT_EQ(box.open("nvr-cred|" + cam.id, *repo.passwordEnc(cam.id)), bytes(pw));

  EXPECT_EQ(app::rewrapCameraSecrets(*db_, *keys_, box), 1);
  const auto enc = *repo.passwordEnc(cam.id);
  EXPECT_EQ(enc[0], 2);  // CK 봉투 형식
  EXPECT_EQ(box.open("nvr-cred|" + cam.id, enc), bytes(pw));
  // KEK 로는 더 풀리지 않고(옛 값이 남지 않았다), 다른 카메라 id 로도 풀리지 않는다(AAD "nvr-cred/2/<id>").
  EXPECT_FALSE(keys_->unwrap("nvr-cred|" + cam.id, enc));
  EXPECT_FALSE(box.open("nvr-cred|" + nvr::Uuid::generate().str(), enc));
  EXPECT_EQ(app::ConfigSecretBox::credAad("nvr-cred|" + cam.id), "nvr-cred/2/" + cam.id);

  EXPECT_EQ(app::rewrapCameraSecrets(*db_, *keys_, box), 0);
}

TEST_F(NodeKeysTest, NewCameraPasswordUsesConfigKeyEnvelope) {
  app::ConfigSecretBox box(*keys_);
  const auto sealed = box.seal("nvr-cred|cam-1", bytes("pw"));
  EXPECT_EQ(sealed[0], 2);
  EXPECT_EQ(box.open("nvr-cred|cam-1", sealed), bytes("pw"));
  EXPECT_FALSE(box.open("nvr-cred|cam-2", sealed));
}

TEST_F(NodeKeysTest, KeyStoreNodeUuidFollowsLegacyKeysDbOnlyWithOldKekFile) {
  // keys.db 의 node_id 는 SetUp 의 node_uuid_ 다. nvr.db 쪽 UUID 가 달라도 1판의 kek.bin 이 없으면 그대로 돌려준다.
  const std::string other = nvr::Uuid::generate().str();
  EXPECT_EQ(app::keyStoreNodeUuid(dir_.path(), node_uuid_), node_uuid_);
  EXPECT_EQ(app::keyStoreNodeUuid(dir_.path(), other), other);
  std::ofstream(dir_.path() / "keys" / "kek.bin") << "{}";
  EXPECT_EQ(app::keyStoreNodeUuid(dir_.path(), other), node_uuid_);
  // keys.db 가 없는 새 데이터 폴더
  nvr::test::TempDir empty;
  EXPECT_EQ(app::keyStoreNodeUuid(empty.path(), other), other);
}
