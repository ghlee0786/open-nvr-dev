// 키 계층(PRD R1.5 · R2.6): keys.db · KeyStore(KWK 공급자 · KCV · 교체 · 에스크로 · 백업 · 복원) · KeyRing(LRU · 파기) ·
// 옛 어댑터(KeyRing(RecIndex&, KeyStore&)) · recFilePath. 작업 목록 S3 의 완료 기준.
// 강제 종료 시험은 이 실행 파일을 자식으로 띄워(KeysChild.DISABLED_*) 자식이 스스로 TerminateProcess/SIGKILL 하게 한다.
#if defined(_MSC_VER)
#pragma warning(disable : 4996)  // 옛 어댑터([[deprecated]])도 시험한다
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iterator>
#include <sstream>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrstore/keys.h"
#include "test_util.h"

namespace nvr::store {
// KeyRing 의 private 캐시 메모리를 들여다본다(LRU 축출 · 유휴 · clear 때 제로화 확인).
struct KeyRingTestPeer {
  static std::vector<uint8_t> slab(KeyRing& r) {
    std::lock_guard lk(r.mu_);
    return {r.slab_.data(), r.slab_.data() + r.slab_.size()};
  }
};
}  // namespace nvr::store

namespace nvr::store::test {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

constexpr uint32_t kIter = 1000;  // 시험은 PBKDF2 반복 수를 작게
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kNode = "3f2a9c01-5b6d-4e7f-8a9b-0c1d2e3f4a5b";
const std::string kRecovery = "복구 패스프레이즈는 스무 자를 넘겨야 한다";

std::vector<uint8_t> bytes(std::string_view s) { return {s.begin(), s.end()}; }
std::vector<uint8_t> vec(const kcrypto::SecretBytes& s) { return {s.data(), s.data() + s.size()}; }

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool contains(const std::string& hay, const std::vector<uint8_t>& needle) {
  return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                     [](char a, uint8_t b) { return static_cast<uint8_t>(a) == b; }) != hay.end();
}

// 시험용 KWK 공급자: KWK 를 keys 폴더의 파일에 평문으로 둔다. 이름은 운영 공급자 이름 중 하나를 빌린다
// (keys.db CHECK) — "test-passphrase" 는 운영 빌드가 거부하므로 쓰지 않는다.
class FileKwk : public IKwkProvider {
 public:
  explicit FileKwk(std::string name = "systemd-creds", std::string file = "fake.kwk")
      : name_(std::move(name)), file_(std::move(file)) {}
  std::string name() const override { return name_; }
  kcrypto::SecretBytes create(const KwkScope& s, std::string& kdf) override {
    kdf.clear();
    kcrypto::SecretBytes k(32);
    EXPECT_EQ(kc_random(k.data(), k.size()), KC_OK);
    fs::create_directories(s.keys_dir);
    std::ofstream(s.keys_dir / file_, std::ios::binary).write(reinterpret_cast<const char*>(k.data()), 32);
    return k;
  }
  kcrypto::SecretBytes load(const KwkScope& s, const std::string&) override {
    const auto data = readAll(s.keys_dir / file_);
    if (data.size() != 32) throw std::runtime_error("FileKwk: KWK 파일이 없다");
    return kcrypto::SecretBytes(reinterpret_cast<const uint8_t*>(data.data()), data.size());
  }
  void destroy(const KwkScope& s) override { fs::remove(s.keys_dir / file_); }

 private:
  std::string name_, file_;
};

// 같은 실행 파일을 자식으로 띄운다(Process 는 test_support 의 Job 객체 기반).
int runChild(const char* name, const fs::path& dir, const fs::path& log) {
  nvr::test::Process p(nvr::test::currentExecutable(),
                       {"--gtest_also_run_disabled_tests", std::string("--gtest_filter=KeysChild.") + name}, log,
                       {{"NVR_KEYS_DIR", nvr::test::utf8Path(dir)}});
  const auto rc = p.wait(180000);
  return rc.value_or(-1);
}

// 정리 없이 곧바로 끝낸다(소멸자 · atexit · SQLite 닫기 없음) — 강제 종료 흉내. 종료 코드 9.
[[noreturn]] void hardKill() {
#ifdef _WIN32
  TerminateProcess(GetCurrentProcess(), 9);
#endif
  ::_exit(9);
}

// 부모가 넘긴 data 폴더(UTF-8 로 넘긴 경로를 그대로 되살린다)
fs::path childDir() {
#ifdef _WIN32
  const wchar_t* e = _wgetenv(L"NVR_KEYS_DIR");
  return e ? fs::path(e) : fs::path();
#else
  const char* e = std::getenv("NVR_KEYS_DIR");
  return e ? fs::path(e) : fs::path();
#endif
}

void sqlExec(const fs::path& db_path, const std::string& sql) {
  sqlite3* db = nullptr;
  ASSERT_EQ(sqlite3_open(nvr::test::utf8Path(db_path).c_str(), &db), SQLITE_OK);
  char* err = nullptr;
  const int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &err);
  EXPECT_EQ(rc, SQLITE_OK) << (err ? err : "");
  sqlite3_free(err);
  sqlite3_close(db);
}

std::vector<uint8_t> sqlBlob(const fs::path& db_path, const std::string& sql) {
  sqlite3* db = nullptr;
  sqlite3_open(nvr::test::utf8Path(db_path).c_str(), &db);
  sqlite3_stmt* st = nullptr;
  std::vector<uint8_t> out;
  if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
    const auto* p = static_cast<const uint8_t*>(sqlite3_column_blob(st, 0));
    out.assign(p, p + sqlite3_column_bytes(st, 0));
  }
  sqlite3_finalize(st);
  sqlite3_close(db);
  return out;
}

std::string sqlText(const fs::path& db_path, const std::string& sql) {
  sqlite3* db = nullptr;
  sqlite3_open(nvr::test::utf8Path(db_path).c_str(), &db);
  sqlite3_stmt* st = nullptr;
  std::string out;
  if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
    const auto* p = sqlite3_column_text(st, 0);
    if (p) out = reinterpret_cast<const char*>(p);
  }
  sqlite3_finalize(st);
  sqlite3_close(db);
  return out;
}

// ---------------------------------------------------------------- keys.db · KeyStore

TEST_F(StoreTest, KeysDbSchemaKekFileAndReopen) {
  FileKwk kwk;
  const fs::path keys = tmp_.path() / "keys";
  std::string kek_id;
  std::vector<uint8_t> sealed;
  {
    auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
    kek_id = ks->kekId();
    EXPECT_EQ(kek_id, "kek-3f2a9c01-1");  // kek-<node 8hex>-<n>, 키 값의 해시가 아니다
    EXPECT_EQ(ks->nodeId(), kNode);
    sealed = ks->wrap("nvr-cred/2/" + kCam, bytes("camera-password"));
    EXPECT_EQ(sealed.size(), 12 + 15 + 16u);
  }
  // kek-<id>.bin(R1.5)
  const auto j = json::parse(readAll(keys / (kek_id + ".bin")));
  EXPECT_EQ(j["v"], 2);
  EXPECT_EQ(j["kek_id"].get<std::string>(), kek_id);
  EXPECT_EQ(j["node_id"].get<std::string>(), kNode);
  EXPECT_EQ(j["kwk_provider"], "systemd-creds");
  EXPECT_EQ(nvr::base64Decode(j["nonce"].get<std::string>())->size(), 12u);
  EXPECT_EQ(nvr::base64Decode(j["wrapped"].get<std::string>())->size(), 48u);
  EXPECT_EQ(nvr::base64Decode(j["kcv"].get<std::string>())->size(), 16u);
  EXPECT_TRUE(j["kdf"].is_null());
  // keys.db: WAL · 스키마(node_keys.aud) · kek 행이 파일과 같은 값
  const fs::path db = keys / "keys.db";
  EXPECT_EQ(sqlText(db, "PRAGMA journal_mode"), "wal");
  EXPECT_EQ(sqlText(db, "SELECT name FROM pragma_table_info('node_keys') WHERE name='aud'"), "aud");
  EXPECT_EQ(sqlText(db, "SELECT name FROM sqlite_master WHERE name='dek_shredded'"), "dek_shredded");
  EXPECT_EQ(sqlText(db, "SELECT v FROM meta WHERE k='kek_seq'"), "1");
  EXPECT_EQ(sqlText(db, "SELECT state FROM kek WHERE id='" + kek_id + "'"), "active");
  EXPECT_EQ(sqlBlob(db, "SELECT wrapped FROM kek"), *nvr::base64Decode(j["wrapped"].get<std::string>()));

  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  EXPECT_EQ(ks->kekId(), kek_id);
  EXPECT_EQ(ks->unwrap("nvr-cred/2/" + kCam, sealed), bytes("camera-password"));
  EXPECT_FALSE(ks->unwrap("nvr-cred/2/other", sealed));
  ks.reset();
  // 다른 노드의 keys.db 로는 열지 않는다
  EXPECT_THROW(KeyStore::open(tmp_.path(), kwk, "11111111-2222-4333-8444-555555555555"), std::runtime_error);
  EXPECT_THROW(KeyStore::open(tmp_.path(), kwk, "not-a-uuid"), std::invalid_argument);
  // KWK 가 없으면(다른 PC) 풀 수 없다
  fs::remove(keys / "fake.kwk");
  EXPECT_THROW(KeyStore::open(tmp_.path(), kwk, kNode), std::runtime_error);
}

TEST_F(StoreTest, KcvMismatchRefusesStart) {
  FileKwk kwk;
  std::string id;
  { id = KeyStore::open(tmp_.path(), kwk, kNode)->kekId(); }
  const fs::path keys = tmp_.path() / "keys";
  // kek-<id>.bin 이 깨져도 keys.db 행으로 풀고 파일을 다시 쓴다(둘 중 하나가 깨져도 푼다).
  const std::string good = readAll(keys / (id + ".bin"));
  std::ofstream(keys / (id + ".bin"), std::ios::binary | std::ios::trunc) << "{broken";
  EXPECT_EQ(KeyStore::open(tmp_.path(), kwk, kNode)->kekId(), id);
  EXPECT_EQ(readAll(keys / (id + ".bin")), good);

  // KCV 가 다르면 시작을 거부한다.
  sqlExec(keys / "keys.db", "UPDATE kek SET kcv=zeroblob(16)");
  try {
    KeyStore::open(tmp_.path(), kwk, kNode);
    FAIL() << "KCV 불일치인데 열렸다";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("KCV"), std::string::npos) << e.what();
  }
}

#ifndef NVR_INSECURE_DEV
TEST_F(StoreTest, TestPassphraseProviderRefusedInProductionBuild) {
  FileKwk test_named("test-passphrase");
  EXPECT_THROW(KeyStore::open(tmp_.path(), test_named, kNode), std::runtime_error);
  EXPECT_FALSE(fs::exists(tmp_.path() / "keys" / "keys.db"));  // 아무것도 만들지 않는다
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  EXPECT_THROW(ks->rotateKwk(test_named), std::runtime_error);
}
#endif

TEST_F(StoreTest, RotateKwkRewrapsKekFilesAndDestroysOldProvider) {
  FileKwk a("systemd-creds", "a.kwk"), b("dpapi-machine", "b.kwk");
  const fs::path keys = tmp_.path() / "keys";
  std::vector<uint8_t> sealed;
  {
    auto ks = KeyStore::open(tmp_.path(), a, kNode);
    sealed = ks->wrap("x", bytes("secret"));
    ks->rotateKwk(b);
    EXPECT_FALSE(fs::exists(keys / "a.kwk"));
    EXPECT_EQ(ks->unwrap("x", sealed), bytes("secret"));
  }
  EXPECT_EQ(json::parse(readAll(keys / "kek-3f2a9c01-1.bin"))["kwk_provider"], "dpapi-machine");
  EXPECT_EQ(sqlText(keys / "keys.db", "SELECT kwk_provider FROM kek"), "dpapi-machine");
  EXPECT_THROW(KeyStore::open(tmp_.path(), a, kNode), std::runtime_error);
  EXPECT_EQ(KeyStore::open(tmp_.path(), b, kNode)->unwrap("x", sealed), bytes("secret"));
}

// 다른 노드에서 받은 노드 키(CK — PRD R1.5 합류 배포)는 보낸 쪽의 버전 번호 그대로 둔다 — CK 봉투가 버전을 싣기 때문
// (H2 C10). 같은 버전이 있으면 바꾸고, active 로 넣으면 이전 active 는 verify_only.
TEST_F(StoreTest, PutNodeKeyVersionKeepsTheSenderVersion) {
  FileKwk kwk;
  const std::vector<uint8_t> v1(32, 0x11), v2(32, 0x22);
  {
    auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
    EXPECT_NE(vec(ks->nodeKey(NodeKeyKind::Config).key), v1);  // 이 노드가 만든 자기 CK
    ks->putNodeKeyVersion(NodeKeyKind::Config, "", 1, v1, "active");
    EXPECT_EQ(ks->nodeKey(NodeKeyKind::Config).version, 1);
    EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Config).key), v1);  // 받은 값으로 바뀜
    ks->putNodeKeyVersion(NodeKeyKind::Config, "", 2, v2, "active");
    EXPECT_EQ(ks->nodeKey(NodeKeyKind::Config).version, 2);
    const auto old = ks->nodeKey(NodeKeyKind::Config, "", 1);
    ASSERT_TRUE(old);
    EXPECT_EQ(old->state, "verify_only");
    EXPECT_EQ(vec(old->key), v1);
    EXPECT_THROW(ks->putNodeKeyVersion(NodeKeyKind::Config, "", 3, std::vector<uint8_t>(16, 1), "active"), std::invalid_argument);
    EXPECT_THROW(ks->putNodeKeyVersion(NodeKeyKind::Config, "", 0, v1, "active"), std::invalid_argument);
    EXPECT_THROW(ks->putNodeKeyVersion(NodeKeyKind::Config, "", 3, v1, "retired"), std::invalid_argument);
  }
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);  // 다시 열어도(자기 KEK 로 감싸 둠)
  EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Config).key), v2);
}

TEST_F(StoreTest, NodeKeysVersionsAndAud) {
  FileKwk kwk;
  std::vector<uint8_t> audit, ticket_a1, ck;
  {
    auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
    const auto a = ks->nodeKey(NodeKeyKind::Audit);
    EXPECT_EQ(a.version, 1);
    EXPECT_EQ(a.state, "active");
    EXPECT_EQ(a.key.size(), 32u);
    audit = vec(a.key);
    EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Audit).key), audit);  // 두 번째는 만들지 않는다
    EXPECT_THROW(ks->nodeKey(NodeKeyKind::Ticket), std::invalid_argument);       // ticket 은 aud 가 있어야 한다
    EXPECT_THROW(ks->nodeKey(NodeKeyKind::Audit, "node-b"), std::invalid_argument);

    ticket_a1 = vec(ks->nodeKey(NodeKeyKind::Ticket, "node-a").key);
    EXPECT_NE(vec(ks->nodeKey(NodeKeyKind::Ticket, "node-b").key), ticket_a1);  // aud 마다 따로
    const auto v2 = ks->addNodeKeyVersion(NodeKeyKind::Ticket, "node-a");
    EXPECT_EQ(v2.version, 2);
    EXPECT_EQ(ks->nodeKey(NodeKeyKind::Ticket, "node-a").version, 2);
    auto v1 = ks->nodeKey(NodeKeyKind::Ticket, "node-a", 1);
    ASSERT_TRUE(v1);
    EXPECT_EQ(v1->state, "verify_only");
    EXPECT_EQ(vec(v1->key), ticket_a1);
    ks->retireNodeKey(NodeKeyKind::Ticket, "node-a", 1);
    EXPECT_FALSE(ks->nodeKey(NodeKeyKind::Ticket, "node-a", 1));

    // 다른 노드에서 받은 CK 를 그 값 그대로 넣는다.
    ck.assign(32, 0x5a);
    EXPECT_EQ(vec(ks->addNodeKeyVersion(NodeKeyKind::Config, "", ck).key), ck);
    EXPECT_THROW(ks->addNodeKeyVersion(NodeKeyKind::ConfigMac, "", bytes("short")), std::invalid_argument);
  }
  // 노드 키는 AAD "nvr-node-key/2/<name>/<aud>/<version>" 으로 KEK 아래 keys.db 에만 있다.
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Audit).key), audit);
  EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Config).key), ck);
  const auto wrapped = sqlBlob(tmp_.path() / "keys" / "keys.db", "SELECT wrapped FROM node_keys WHERE name='audit'");
  EXPECT_EQ(ks->unwrap("nvr-node-key/2/audit//1", wrapped), audit);
  EXPECT_EQ(sqlBlob(tmp_.path() / "keys" / "keys.db",
                    "SELECT wrapped FROM node_keys WHERE name='ticket' AND aud='node-a' AND version=1")
                .size(),
            0u);  // retired 는 감싼 값도 지운다
}

// ---------------------------------------------------------------- KeyRing

TEST_F(StoreTest, KeyRingGetOrCreateUsesKeysDbAndSlashAad) {
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRing ring(*ks);
  const auto a = ring.getOrCreate(DekScope::Rec, kCam, "20261005", KC_SUITE_ARIA256_GCM);
  const auto b = ring.getOrCreate(DekScope::Rec, kCam, "20261005", KC_SUITE_LEA256_GCM);  // 이미 있으면 그 suite
  EXPECT_EQ(a.key_id, b.key_id);
  EXPECT_EQ(b.suite, KC_SUITE_ARIA256_GCM);
  EXPECT_EQ(vec(a.dek), vec(b.dek));
  EXPECT_EQ(a.dek.size(), 32u);
  EXPECT_FALSE(a.aead);  // 새 생성자는 옛 컨텍스트를 만들지 않는다
  const auto c = ring.getOrCreate(DekScope::Rec, kCam, "20261006", KC_SUITE_LEA256_GCM);
  EXPECT_NE(c.key_id, a.key_id);
  EXPECT_EQ(c.suite, KC_SUITE_LEA256_GCM);
  const auto clip = ring.getOrCreate(DekScope::Clip, kCam, "20261005", KC_SUITE_ARIA256_GCM, "ev-1");
  EXPECT_NE(clip.key_id, a.key_id);
  EXPECT_THROW(ring.getOrCreate(DekScope::Rec, kCam, "20261007", 7), std::invalid_argument);
  EXPECT_THROW(ring.getOrCreate(DekScope::Clip, kCam, "20261007", 1), std::invalid_argument);  // clip 은 ref 필요
  EXPECT_THROW(ring.getOrCreate(DekScope::Rec, kCam, "2026-10-07", 1), std::invalid_argument);

  // DEK 는 keys.db 에 AAD "nvr-dek/2/<scope>/<camera>/<day>/<ref>/<suite>" 로 감싸져 있다.
  const fs::path db = tmp_.path() / "keys" / "keys.db";
  const auto wrapped = sqlBlob(db, "SELECT wrapped FROM dek WHERE id=" + std::to_string(a.key_id));
  EXPECT_EQ(wrapped.size(), 12 + 32 + 16u);
  EXPECT_EQ(ks->unwrap("nvr-dek/2/rec/" + kCam + "/20261005//1", wrapped), vec(a.dek));
  EXPECT_FALSE(ks->unwrap("nvr-dek/2/rec/" + kCam + "/20261005//2", wrapped));
  EXPECT_EQ(sqlText(db, "SELECT kek_id FROM dek WHERE id=" + std::to_string(a.key_id)), ks->kekId());
  const auto cw = sqlBlob(db, "SELECT wrapped FROM dek WHERE id=" + std::to_string(clip.key_id));
  EXPECT_EQ(ks->unwrap("nvr-dek/2/clip/" + kCam + "/20261005/ev-1/1", cw), vec(clip.dek));

  // 새 KeyRing(캐시 없음)도 keys.db 에서 같은 키를 푼다.
  KeyRing fresh(*ks);
  auto again = fresh.byId(a.key_id);
  ASSERT_TRUE(again);
  EXPECT_EQ(vec(again->dek), vec(a.dek));
  EXPECT_EQ(again->camera_id, kCam);
  EXPECT_EQ(again->day, "20261005");
  EXPECT_FALSE(fresh.byId(9999));
}

TEST_F(StoreTest, ShredRemovesWrappedDekFromKeysDbAndWal) {
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRing ring(*ks);
  const fs::path db = tmp_.path() / "keys" / "keys.db";
  ring.getOrCreate(DekScope::Rec, kCam, "20261004", 1);
  const auto victim = ring.getOrCreate(DekScope::Rec, kCam, "20261005", 1);
  const auto wrapped = sqlBlob(db, "SELECT wrapped FROM dek WHERE id=" + std::to_string(victim.key_id));
  ASSERT_EQ(wrapped.size(), 60u);
  ASSERT_TRUE(contains(readAll(db) + readAll(fs::path(db.string() + "-wal")), wrapped));

  EXPECT_EQ(ring.shred(DekScope::Rec, kCam, "20261005", "", ShredReason::Retention), victim.key_id);
  EXPECT_FALSE(ring.shred(DekScope::Rec, kCam, "20261005", "", ShredReason::Retention));  // 두 번째는 없음
  EXPECT_FALSE(ring.byId(victim.key_id));
  KeyRing fresh(*ks);
  EXPECT_FALSE(fresh.byId(victim.key_id));

  // keys.db 와 -wal 바이트 어디에도 그 감싼 DEK(또는 그 암호문 부분)가 없다.
  const std::string files = readAll(db) + readAll(fs::path(db.string() + "-wal"));
  EXPECT_FALSE(contains(files, wrapped));
  EXPECT_FALSE(contains(files, std::vector<uint8_t>(wrapped.begin() + 12, wrapped.begin() + 44)));
  EXPECT_EQ(sqlText(db, "SELECT reason FROM dek_shredded WHERE id=" + std::to_string(victim.key_id)), "retention");

  // 새 DEK 의 id 는 지운 id 를 다시 쓰지 않는다(AUTOINCREMENT — 지운 것이 가장 큰 id 였다).
  const auto next = ring.getOrCreate(DekScope::Rec, kCam, "20261005", 1);
  EXPECT_GT(next.key_id, victim.key_id);
  EXPECT_NE(vec(next.dek), vec(victim.dek));
}

TEST_F(StoreTest, LruEvictionIdleAndClearZeroizeCache) {
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRingOptions opts;
  opts.capacity = 3;
  KeyRing ring(*ks, opts);
  std::vector<std::vector<uint8_t>> deks;
  for (int d = 1; d <= 4; ++d) deks.push_back(vec(ring.getOrCreate(DekScope::Rec, kCam, "2026100" + std::to_string(d), 1).dek));
  // 네 번째가 들어오며 가장 오래 안 쓴 첫 번째가 나갔다 — 캐시 메모리 어디에도 그 평문이 없다.
  EXPECT_EQ(ring.cachedCount(), 3u);
  auto slab = KeyRingTestPeer::slab(ring);
  std::string s(slab.begin(), slab.end());
  EXPECT_FALSE(contains(s, deks[0]));
  for (int i = 1; i < 4; ++i) EXPECT_TRUE(contains(s, deks[i])) << i;
  // 나간 키도 keys.db 에서 다시 풀린다.
  EXPECT_EQ(vec(ring.getOrCreate(DekScope::Rec, kCam, "20261001", 1).dek), deks[0]);
  slab = KeyRingTestPeer::slab(ring);
  EXPECT_FALSE(contains(std::string(slab.begin(), slab.end()), deks[1]));  // 이번엔 두 번째가 가장 오래 안 썼다

  ring.clear();
  EXPECT_EQ(ring.cachedCount(), 0u);
  slab = KeyRingTestPeer::slab(ring);
  EXPECT_TRUE(std::all_of(slab.begin(), slab.end(), [](uint8_t b) { return b == 0; }));

  KeyRingOptions quick;
  quick.idle = std::chrono::milliseconds(1);
  KeyRing idle(*ks, quick);
  idle.getOrCreate(DekScope::Rec, kCam, "20261001", 1);
  EXPECT_TRUE(nvr::test::waitUntil([&] {
    idle.expireIdle();
    return idle.cachedCount() == 0;
  }));
  slab = KeyRingTestPeer::slab(idle);
  EXPECT_TRUE(std::all_of(slab.begin(), slab.end(), [](uint8_t b) { return b == 0; }));
}

// ---------------------------------------------------------------- 강제 종료(자식 프로세스)

TEST(KeysChild, DISABLED_NewDekThenKill) {
  ASSERT_EQ(kc_init(), KC_OK);
  const fs::path dir = childDir();
  FileKwk kwk;
  auto ks = KeyStore::open(dir, kwk, kNode);
  KeyRing ring(*ks);
  const auto k = ring.getOrCreate(DekScope::Rec, kCam, "20261005", 1);
  {
    std::ofstream out(dir / "child.out", std::ios::binary);
    out << k.key_id << " " << nvr::hexEncode(k.dek.span());
  }
  hardKill();
}

TEST_F(StoreTest, NewDekSurvivesHardKillRightAfterGetOrCreate) {
  ASSERT_EQ(runChild("DISABLED_NewDekThenKill", tmp_.path(), tmp_.path() / "child.log"), 9)
      << readAll(tmp_.path() / "child.log");
  std::istringstream in(readAll(tmp_.path() / "child.out"));
  int64_t id = 0;
  std::string hex;
  in >> id >> hex;
  ASSERT_GT(id, 0) << readAll(tmp_.path() / "child.log");
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRing ring(*ks);
  auto k = ring.byId(id);
  ASSERT_TRUE(k);
  EXPECT_EQ(nvr::hexEncode(k->dek.span()), hex);
  EXPECT_EQ(ring.getOrCreate(DekScope::Rec, kCam, "20261005", 2).key_id, id);
}

// 진행 콜백은 키 잠금 밖에서 부른다 — 콜백이 다른 잠금(서버는 감사의 nvr.db)을 기다리는 동안 그 잠금을 쥔 스레드가 키를
// 물으면 맞물린다.
TEST_F(StoreTest, KekRotationCallsProgressOutsideTheKeyLock) {
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRing ring(*ks);
  for (int d = 1; d <= 3; ++d) ring.getOrCreate(DekScope::Rec, kCam, "2026100" + std::to_string(d), 1);
  int calls = 0, blocked = 0;
  std::vector<std::future<void>> asks;
  ks->rotateKek(
      [&](const KekRotation&) {
        ++calls;
        asks.push_back(std::async(std::launch::async, [&] { ks->nodeKey(NodeKeyKind::Config); }));
        if (asks.back().wait_for(std::chrono::seconds(5)) != std::future_status::ready) ++blocked;
      },
      2);
  asks.clear();
  EXPECT_GE(calls, 3);
  EXPECT_EQ(blocked, 0);
}

TEST(KeysChild, DISABLED_RotateKekKilledInSecondBatch) {
  ASSERT_EQ(kc_init(), KC_OK);
  const fs::path dir = childDir();
  FileKwk kwk;
  auto ks = KeyStore::open(dir, kwk, kNode);
  int batches = 0;
  ks->rotateKek(
      [&](const KekRotation& st) {
        if (st.done_rows > 0 && ++batches == 2) hardKill();
      },
      2);
  std::abort();  // 여기까지 오면 안 된다
}

TEST_F(StoreTest, KekRotationResumesAfterHardKillAndNeedsEscrow) {
  FileKwk kwk;
  const fs::path keys = tmp_.path() / "keys";
  std::map<int64_t, std::vector<uint8_t>> deks;
  std::vector<uint8_t> audit, ticket;
  std::string old_id;
  {
    auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
    old_id = ks->kekId();
    KeyRing ring(*ks);
    for (int d = 1; d <= 7; ++d) {
      auto k = ring.getOrCreate(DekScope::Rec, kCam, "2026100" + std::to_string(d), 1);
      deks[k.key_id] = vec(k.dek);
    }
    audit = vec(ks->nodeKey(NodeKeyKind::Audit).key);
    ticket = vec(ks->nodeKey(NodeKeyKind::Ticket, "node-b").key);
  }
  ASSERT_EQ(runChild("DISABLED_RotateKekKilledInSecondBatch", tmp_.path(), tmp_.path() / "child.log"), 9)
      << readAll(tmp_.path() / "child.log");

  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  const std::string new_id = ks->kekId();
  EXPECT_EQ(new_id, "kek-3f2a9c01-2");
  // 두 배치(4행)는 새 KEK 로 옮겨졌고 나머지(DEK 3 + 노드 키 2)는 옛 KEK 아래 있다.
  auto st = ks->kekRotation();
  EXPECT_EQ(st.state, "rewrapping");
  EXPECT_EQ(st.old_kek_id, old_id);
  EXPECT_EQ(st.total_rows, 5);
  EXPECT_EQ(sqlText(keys / "keys.db", "SELECT state FROM kek WHERE id='" + old_id + "'"), "retiring");
  {  // 교체 도중에도 모든 키가 풀린다.
    KeyRing ring(*ks);
    for (const auto& [id, dek] : deks) EXPECT_EQ(vec(ring.byId(id)->dek), dek) << id;
  }

  // 이어서: 에스크로가 없으면 escrow_required 에서 멈추고 옛 KEK 를 지우지 않는다.
  std::vector<KekRotation> seen;
  st = ks->rotateKek([&](const KekRotation& s) { seen.push_back(s); }, 2);
  EXPECT_EQ(st.state, "escrow_required");
  EXPECT_EQ(st.done_rows, 5);
  EXPECT_EQ(seen.front().total_rows, 5);
  EXPECT_TRUE(fs::exists(keys / (old_id + ".bin")));
  EXPECT_EQ(ks->kekRotation().state, "escrow_required");

  // 새 KEK 의 에스크로를 내보낸 뒤에 마무리된다.
  ks->exportEscrow(tmp_.path(), kRecovery, kIter);
  EXPECT_TRUE(fs::exists(tmp_.path() / (new_id + ".escrow")));
  EXPECT_EQ(ks->rotateKek().state, "done");
  EXPECT_EQ(ks->kekRotation().state, "idle");
  EXPECT_FALSE(fs::exists(keys / (old_id + ".bin")));
  EXPECT_EQ(sqlText(keys / "keys.db", "SELECT state FROM kek WHERE id='" + old_id + "'"), "retired");
  EXPECT_EQ(sqlBlob(keys / "keys.db", "SELECT wrapped FROM kek WHERE id='" + old_id + "'").size(), 0u);
  EXPECT_EQ(sqlText(keys / "keys.db", "SELECT COUNT(*) FROM dek WHERE kek_id!='" + new_id + "'"), "0");
  ks.reset();

  ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRing ring(*ks);
  for (const auto& [id, dek] : deks) EXPECT_EQ(vec(ring.byId(id)->dek), dek) << id;
  EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Audit).key), audit);
  EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Ticket, "node-b").key), ticket);
}

// ---------------------------------------------------------------- 에스크로 · 백업 · 복원

TEST_F(StoreTest, EscrowAndBackupRestoreIntoEmptyDirectory) {
  const fs::path a = tmp_.path() / "a", b = tmp_.path() / "b", out = tmp_.path() / "offline";
  fs::create_directories(out);
  FileKwk kwk_a, kwk_b;
  int64_t key_id = 0;
  std::vector<uint8_t> audit, ct(5), tag(16);
  const uint8_t nonce[12] = {1, 2, 3};
  fs::path escrow;
  KeyBackup bk;
  {
    auto ks = KeyStore::open(a, kwk_a, kNode);
    KeyRing ring(*ks);
    const auto k = ring.getOrCreate(DekScope::Rec, kCam, "20261005", 1);
    key_id = k.key_id;
    ASSERT_EQ(kc_aead_encrypt(KC_SUITE_ARIA256_GCM, k.dek.data(), nonce, nullptr, 0, bytes("frame").data(), 5,
                              ct.data(), tag.data()),
              KC_OK);
    audit = vec(ks->nodeKey(NodeKeyKind::Audit).key);
    EXPECT_THROW(ks->exportEscrow(out, "too short", kIter), std::invalid_argument);
    escrow = ks->exportEscrow(out, kRecovery, kIter);
    EXPECT_EQ(escrow, out / (ks->kekId() + ".escrow"));
    bk = ks->backup(30, out);
    EXPECT_EQ(bk.expires_us - bk.created_us, 30 * 86'400'000'000LL);
    const std::string name = bk.path.filename().string();  // keys-<node>-<yyyymmddThhmmss>.nkb
    EXPECT_EQ(name.size(), std::string("keys-").size() + kNode.size() + 1 + 15 + 4) << name;
    EXPECT_TRUE(name.starts_with("keys-" + kNode + "-" + nvr::dayOf(bk.created_us) + "T")) << name;
    EXPECT_TRUE(name.ends_with(".nkb")) << name;
    EXPECT_TRUE(fs::exists(bk.path));
    EXPECT_FALSE(fs::exists(fs::path(bk.path.string() + "-wal")));
  }
  const auto e = json::parse(readAll(escrow));
  EXPECT_EQ(e["v"], 2);
  EXPECT_EQ(e["node_id"].get<std::string>(), kNode);
  EXPECT_EQ(e["kdf"]["alg"], "pbkdf2-sha256");
  EXPECT_EQ(e["kdf"]["iter"], kIter);

  // 틀린 복구 패스프레이즈 · 이미 keys.db 가 있는 곳은 거부한다.
  EXPECT_THROW(KeyStore::restore(b, kwk_b, escrow, "틀린 복구 패스프레이즈 스무 자 이상이다", bk.path), std::runtime_error);
  EXPECT_FALSE(fs::exists(b / "keys" / "keys.db"));
  EXPECT_THROW(KeyStore::restore(a, kwk_a, escrow, kRecovery, bk.path), std::runtime_error);

  // 빈 폴더 b 에 에스크로 + 백업으로 복원 → 새 KWK 로 다시 감싼 kek-<id>.bin · 같은 DEK 로 복호화.
  auto ks = KeyStore::restore(b, kwk_b, escrow, kRecovery, bk.path);
  EXPECT_EQ(ks->nodeId(), kNode);
  EXPECT_TRUE(fs::exists(b / "keys" / (ks->kekId() + ".bin")));
  EXPECT_NE(readAll(b / "keys" / "fake.kwk"), readAll(a / "keys" / "fake.kwk"));
  KeyRing ring(*ks);
  auto k = ring.byId(key_id);
  ASSERT_TRUE(k);
  std::vector<uint8_t> pt(5);
  ASSERT_EQ(kc_aead_decrypt(KC_SUITE_ARIA256_GCM, k->dek.data(), nonce, nullptr, 0, ct.data(), 5, pt.data(), tag.data()),
            KC_OK);
  EXPECT_EQ(pt, bytes("frame"));
  EXPECT_EQ(vec(ks->nodeKey(NodeKeyKind::Audit).key), audit);
  ks.reset();
  EXPECT_EQ(KeyStore::open(b, kwk_b, kNode)->kekId(), json::parse(readAll(escrow))["kek_id"].get<std::string>());
}

TEST_F(StoreTest, KeyBackupRetentionPrune) {
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  const auto bk = ks->backup(7);
  EXPECT_EQ(bk.path.parent_path(), tmp_.path() / "keys" / "backup");
  EXPECT_EQ(ks->pruneBackups(7, bk.created_us + 6 * 86'400'000'000LL), 0u);
  EXPECT_TRUE(fs::exists(bk.path));
  EXPECT_EQ(ks->pruneBackups(7, bk.created_us + 8 * 86'400'000'000LL), 1u);
  EXPECT_FALSE(fs::exists(bk.path));
  // 보관 기간 상한 35일
  const fs::path other = tmp_.path() / "other";
  const auto capped = ks->backup(100, other);
  EXPECT_EQ(capped.expires_us - capped.created_us, 35 * 86'400'000'000LL);
  EXPECT_EQ(ks->pruneBackups(100, capped.created_us + 36 * 86'400'000'000LL, other), 1u);
}

#ifdef _WIN32
// DPAPI 머신 범위 왕복 — Windows 에서만 컴파일 · 실행된다.
TEST_F(StoreTest, DpapiKwkRoundTripWindowsOnly) {
  auto dpapi = makeDpapiKwkProvider();
  EXPECT_EQ(dpapi->name(), "dpapi-machine");
  const KwkScope scope{tmp_.path() / "keys", kNode};
  std::string kdf = "x";
  const auto kwk = dpapi->create(scope, kdf);
  EXPECT_TRUE(kdf.empty());
  EXPECT_TRUE(fs::exists(scope.keys_dir / "kwk.dpapi"));
  EXPECT_FALSE(contains(readAll(scope.keys_dir / "kwk.dpapi"), vec(kwk)));
  EXPECT_EQ(vec(dpapi->load(scope, "")), vec(kwk));
  // 보조 엔트로피(node_id)가 다르면 풀리지 않는다.
  EXPECT_THROW(dpapi->load(KwkScope{scope.keys_dir, "11111111-2222-4333-8444-555555555555"}, ""), std::runtime_error);
  dpapi->destroy(scope);
  EXPECT_FALSE(fs::exists(scope.keys_dir / "kwk.dpapi"));

  // KeyStore 를 DPAPI 로 열고 다시 연다(운영 경로).
  std::vector<uint8_t> sealed;
  {
    auto ks = KeyStore::open(tmp_.path(), *dpapi, kNode);
    sealed = ks->wrap("x", bytes("secret"));
  }
  EXPECT_EQ(KeyStore::open(tmp_.path(), *dpapi, kNode)->unwrap("x", sealed), bytes("secret"));
}
#endif

// ---------------------------------------------------------------- 옛 KeyRing 어댑터(c38 까지)

TEST_F(StoreTest, LegacyKeyRingMirrorsMetadataOnlyIntoRecIndex) {
  auto idx = RecIndex::open(tmp_.path() / "recindex.db");
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRing ring(*idx, *ks);
  const auto a = ring.getOrCreate(kCam, "20261005", KC_SUITE_ARIA256_GCM);
  const auto b = ring.getOrCreate(kCam, "20261005", KC_SUITE_LEA256_GCM);
  ASSERT_TRUE(a.aead);
  EXPECT_EQ(a.aead.get(), b.aead.get());
  EXPECT_EQ(b.suite, KC_SUITE_ARIA256_GCM);
  // recindex 에는 키 자료 없는 메타 행만(옛 호출부의 keyFor · keyById 용)
  auto row = idx->keyFor(kCam, "20261005");
  ASSERT_TRUE(row);
  EXPECT_EQ(row->id, a.key_id);
  EXPECT_EQ(row->suite, 1);
  EXPECT_TRUE(row->wrapped.empty());
  EXPECT_TRUE(sqlBlob(tmp_.path() / "keys" / "keys.db", "SELECT wrapped FROM dek WHERE id=" + std::to_string(a.key_id)).size() == 60);

  // 옛 AeadContext 로 봉인한 것을 새 KeyRing 의 DEK 로 연다.
  uint8_t nonce[12] = {}, tag[16];
  const auto msg = bytes("frame-bytes");
  std::vector<uint8_t> ct(msg.size()), pt(msg.size());
  ASSERT_EQ(a.aead->seal(nonce, nullptr, 0, msg.data(), msg.size(), ct.data(), tag), KC_OK);
  KeyRing fresh(*ks);
  auto again = fresh.byId(a.key_id);
  ASSERT_TRUE(again);
  ASSERT_EQ(kc_aead_decrypt(KC_SUITE_ARIA256_GCM, again->dek.data(), nonce, nullptr, 0, ct.data(), ct.size(), pt.data(),
                            tag),
            KC_OK);
  EXPECT_EQ(pt, msg);

  ring.shred(kCam, "20261005");
  EXPECT_FALSE(ring.byId(a.key_id));
  EXPECT_FALSE(idx->keyFor(kCam, "20261005"));
  EXPECT_NE(ring.getOrCreate(kCam, "20261005", KC_SUITE_ARIA256_GCM).key_id, a.key_id);
}

TEST_F(StoreTest, BlockFileWithKeyRingDek) {
  auto idx = RecIndex::open(tmp_.path() / "recindex.db");
  FileKwk kwk;
  auto ks = KeyStore::open(tmp_.path(), kwk, kNode);
  KeyRing ring(*idx, *ks);
  const auto dk = ring.getOrCreate(kCam, "20261005", KC_SUITE_LEA256_GCM);

  const auto path = recFilePath(tmp_.path() / "vol", kCam, "20261005", 0x2a);
  EXPECT_EQ(path, tmp_.path() / "vol" / "rec" / kCam / "20261005" / "000000000000002a.nvb");
  FileHeaderInfo h;
  h.camera = *nvr::Uuid::parse(kCam);
  h.file_id = 0x2a;
  h.key_id = static_cast<uint64_t>(dk.key_id);
  {
    BlockWriter w(path, h, dk.aead.get());
    w.beginSegment(SegmentInfo{1, nvr::Codec::H264, 640, 360, 15, kParams});
    std::mt19937 rng(1);
    w.writeFrame(makeFrame(rng, 2, true));
    w.endSegment();
  }
  // 재생 쪽 흐름: 헤더에서 key_id → byId → 읽기
  KeyRing other(*idx, *ks);
  auto peek = BlockReader::peekHeader(path);
  ASSERT_TRUE(peek);
  auto key = other.byId(static_cast<int64_t>(peek->key_id));
  ASSERT_TRUE(key);
  BlockReader r(path, key->aead.get());
  EXPECT_TRUE(r.headerMacOk());
  EXPECT_EQ(r.header().cipher_suite, KC_SUITE_LEA256_GCM);
  Record rec;
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Ok);
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Ok);
  EXPECT_EQ(rec.type, RecordType::Frame);
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Ok);
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Eof);
}

}  // namespace
}  // namespace nvr::store::test
