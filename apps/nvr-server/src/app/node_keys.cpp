#include "app/node_keys.h"

#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include "app/keys_platform.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/uuid.h"
#include "record/paths.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nvr::store::NodeKeyKind;

namespace {

// 1판이 KEK 로 직접 감쌀 때 쓰던 용도 문자열과 cluster_state 키(옮길 때만 쓴다)
constexpr std::string_view kLegacyAuditAad = "nvr-audit-key";
constexpr std::string_view kLegacyCredPrefix = "nvr-cred|";
constexpr const char* kLegacyTicketRow = "media.ticket_key";
constexpr std::string_view kLegacyTicketAad = "nvr-ticket-key";
constexpr uint8_t kBoxFormat = 2;
constexpr size_t kBoxHead = 1 + 4 + 12, kTag = 16;

// keys.db 의 meta.node_id(없거나 못 읽으면 ""). KeyStore 를 열기 전에 노드 UUID 를 맞추려고 읽기 전용으로 본다.
std::string keysDbNodeId(const fs::path& keys_db) {
  if (!fs::exists(keys_db)) return {};
  sqlite3* db = nullptr;
  std::string out;
  if (sqlite3_open_v2(record::utf8Path(keys_db).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT v FROM meta WHERE k='node_id'", -1, &st, nullptr) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
      if (const auto* t = sqlite3_column_text(st, 0)) out = reinterpret_cast<const char*>(t);
    sqlite3_finalize(st);
  }
  sqlite3_close(db);
  return out;
}

// 지우기 전에 0 으로 덮는다 — 감싼 값이라도 옛 KEK 가 살아 있는 동안은 풀 수 있다.
void shredFile(const fs::path& p) {
  std::error_code ec;
  const auto size = fs::file_size(p, ec);
  if (!ec) {
    std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
    const std::string zeros(static_cast<size_t>(size), '\0');
    f.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    f.flush();
  }
  fs::remove(p);
}

// 옮긴 값을 활성 버전으로 넣는다. 옮긴 뒤 옛 파일 · 행을 지우기 전에 멈췄으면 활성 버전이 이미 그 값이라 또 올리지 않는다.
// nodeKey(kind, aud) 는 없으면 새 키를 만들므로 버전 1 이 있는지 먼저 본다.
void adoptNodeKey(nvr::store::KeyStore& keys, NodeKeyKind kind, const std::string& aud, std::vector<uint8_t>& value) {
  bool same = false;
  if (keys.nodeKey(kind, aud, 1)) {
    const auto active = keys.nodeKey(kind, aud);
    same = active.key.size() == value.size() && std::equal(value.begin(), value.end(), active.key.data());
  }
  if (!same) keys.addNodeKeyVersion(kind, aud, value);
  kc_secure_zero(value.data(), value.size());
}

}  // namespace

std::unique_ptr<nvr::store::IKwkProvider> makeKwkProvider(const KeyStoreConfig& ks) {
  if (ks.provider == kTestPassphraseProvider) {
#ifdef NVR_INSECURE_DEV
    return nvr::store::makeTestKwkProvider(ks.test_passphrase.value_or(""));
#else
    throw std::runtime_error("test-passphrase 공급자는 개발 빌드(NVR_INSECURE_DEV)에만 있다");
#endif
  }
  if (ks.provider == platformKwkProvider()) return makePlatformKwkProvider();
  throw std::runtime_error("이 플랫폼에 없는 KWK 공급자: " + ks.provider);
}

std::string keyStoreNodeUuid(const fs::path& data_dir, const std::string& node_uuid) {
  const std::string stored = keysDbNodeId(data_dir / "keys" / "keys.db");
  if (stored.empty() || stored == node_uuid || !fs::exists(data_dir / "keys" / "kek.bin")) return node_uuid;
  nvr::log::json({{"level", "warn"}, {"event", "keys.legacy_node_id"}, {"keys_node", stored}, {"node", node_uuid}});
  return stored;
}

OpenedKeys openKeys(const Config& cfg) {
  OpenedKeys o;
  o.db = db::Database::open(cfg.data_dir / "nvr.db");
  o.node_uuid = o.db->localGet("node.uuid");
  if (!nvr::Uuid::parse(o.node_uuid)) {
    // keys.db 만 있으면(키 복원 뒤 새 nvr.db) 그 노드 id 를 이어 쓴다.
    const std::string stored = keysDbNodeId(cfg.data_dir / "keys" / "keys.db");
    o.node_uuid = nvr::Uuid::parse(stored) ? stored : nvr::Uuid::generate().str();
    o.db->localSet("node.uuid", o.node_uuid);
  }
  o.provider = makeKwkProvider(cfg.key_store);
  o.keys = nvr::store::KeyStore::open(cfg.data_dir, *o.provider, keyStoreNodeUuid(cfg.data_dir, o.node_uuid));
  o.keys->setExternalRewrap([tls = cfg.data_dir / "tls", node_id = nodeIdOf(cfg, o)](nvr::store::KeyStore& ks) {
    auto rewrap = [&](const fs::path& dir, const char* purpose) {
      if (!fs::exists(dir)) return;  // CertStore 생성자는 폴더를 만든다
      KekTlsKeyWrap wrap(ks, node_id, purpose);
      const int n = nvr::tls::CertStore(dir, wrap).rewrapKeys();
      if (n > 0) nvr::log::json({{"event", "tls.keys_rewrapped"}, {"purpose", purpose}, {"files", n}, {"kek_id", ks.kekId()}});
    };
    rewrap(tls, "server");
    rewrap(tls / "node", "node");
  });
  return o;
}

std::string nodeIdOf(const Config& cfg, const OpenedKeys& o) { return cfg.node_id.empty() ? o.node_uuid : cfg.node_id; }

std::vector<uint8_t> KekTlsKeyWrap::wrap(std::span<const uint8_t> plain) { return ks_.wrap(aad_, plain); }

kcrypto::SecretBytes KekTlsKeyWrap::unwrap(std::span<const uint8_t> wrapped) {
  auto plain = ks_.unwrap(aad_, wrapped);
  if (!plain) throw std::runtime_error("TLS 개인 키를 풀 수 없다(KEK 나 노드 id 가 다르다)");
  kcrypto::SecretBytes out(plain->data(), plain->size());
  kc_secure_zero(plain->data(), plain->size());
  return out;
}

bool migrateAuditKeyFile(nvr::store::KeyStore& keys, const fs::path& data_dir) {
  const fs::path file = data_dir / "keys" / "audit.key";
  if (!fs::exists(file)) return false;
  std::vector<uint8_t> sealed;
  {
    std::ifstream in(file, std::ios::binary);
    sealed.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  auto key = keys.unwrap(kLegacyAuditAad, sealed);
  if (!key || key->size() != 32) throw std::runtime_error("keys/audit.key 를 풀 수 없다(KEK 가 다르거나 파일이 깨졌다)");
  adoptNodeKey(keys, NodeKeyKind::Audit, "", *key);
  shredFile(file);
  nvr::log::json({{"event", "keys.audit_key_migrated"}, {"from", "keys/audit.key"}, {"to", "node_keys.audit"}});
  return true;
}

bool migrateLegacyTicketKey(db::Database& db, nvr::store::KeyStore& keys, const std::string& aud) {
  const auto stored = db.localGet(kLegacyTicketRow);
  if (stored.empty()) return false;
  const auto sealed = nvr::base64Decode(stored);
  auto key = sealed ? keys.unwrap(kLegacyTicketAad, *sealed) : std::nullopt;
  if (!key || key->size() != 32)
    throw std::runtime_error("1판 미디어 티켓 키(cluster_state media.ticket_key)를 풀 수 없다(KEK 가 다르다)");
  adoptNodeKey(keys, NodeKeyKind::Ticket, aud, *key);
  db.exec("DELETE FROM cluster_state WHERE key=?", {kLegacyTicketRow});
  nvr::log::json({{"event", "keys.ticket_key_migrated"}, {"from", kLegacyTicketRow}, {"to", "node_keys.ticket"}});
  return true;
}

std::vector<uint8_t> NodeTicketKeys::current() {
  std::lock_guard lk(mu_);
  if (cached_.empty()) {
    const auto k = keys_.nodeKey(NodeKeyKind::Ticket, aud_);
    cached_.assign(k.key.data(), k.key.data() + k.key.size());
  }
  return cached_;
}

std::string ConfigSecretBox::credAad(std::string_view aad) {
  if (aad.substr(0, kLegacyCredPrefix.size()) == kLegacyCredPrefix)
    return "nvr-cred/2/" + std::string(aad.substr(kLegacyCredPrefix.size()));
  return std::string(aad);
}

std::vector<uint8_t> ConfigSecretBox::seal(std::string_view aad_in, std::span<const uint8_t> plain) {
  const std::string aad = credAad(aad_in);
  const auto ck = keys_.nodeKey(NodeKeyKind::Config);
  std::vector<uint8_t> out(kBoxHead + plain.size() + kTag);
  out[0] = kBoxFormat;
  const auto v = static_cast<uint32_t>(ck.version);
  for (int i = 0; i < 4; ++i) out[1 + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
  uint8_t* nonce = out.data() + 5;
  if (kc_random(nonce, 12) != KC_OK ||
      kc_aead_encrypt(KC_SUITE_ARIA256_GCM, ck.key.data(), nonce, reinterpret_cast<const uint8_t*>(aad.data()),
                      aad.size(), plain.data(), plain.size(), out.data() + kBoxHead,
                      out.data() + kBoxHead + plain.size()) != KC_OK)
    throw std::runtime_error(std::string("비밀을 CK 로 감쌀 수 없다(kcrypto): ") + kc_last_error());
  return out;
}

std::optional<std::vector<uint8_t>> ConfigSecretBox::open(std::string_view aad_in, std::span<const uint8_t> sealed) {
  if (sealed.size() >= kBoxHead + kTag && sealed[0] == kBoxFormat) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v = (v << 8) | sealed[1 + i];
    if (const auto ck = keys_.nodeKey(NodeKeyKind::Config, "", static_cast<int>(v))) {
      const std::string aad = credAad(aad_in);
      const size_t n = sealed.size() - kBoxHead - kTag;
      std::vector<uint8_t> plain(n);
      if (kc_aead_decrypt(KC_SUITE_ARIA256_GCM, ck->key.data(), sealed.data() + 5,
                          reinterpret_cast<const uint8_t*>(aad.data()), aad.size(), sealed.data() + kBoxHead, n,
                          plain.data(), sealed.data() + kBoxHead + n) == KC_OK)
        return plain;
    }
  }
  // 아직 다시 감싸지 않은 1판 값(KEK 직접 감싸기, 옛 용도 문자열) — rewrapCameraSecrets 전에도 카메라가 붙게.
  return keys_.unwrap(aad_in, sealed);
}

int rewrapCameraSecrets(db::Database& db, nvr::store::KeyStore& keys, ConfigSecretBox& box) {
  db::CameraRepo repo(db);
  int n = 0;
  for (const auto& c : repo.list()) {
    const auto enc = repo.passwordEnc(c.id);
    if (!enc) continue;
    const std::string legacy_aad = std::string(kLegacyCredPrefix) + c.id;
    // 1판 값만 KEK 로 풀린다 — CK 봉투와 AAD 가 달라 섞이지 않는다.
    auto plain = keys.unwrap(legacy_aad, *enc);
    if (!plain) continue;
    const auto sealed = box.seal(legacy_aad, *plain);
    kc_secure_zero(plain->data(), plain->size());
    repo.updateFields(c.id, {{"password_enc", {{"$b64", nvr::base64Encode(sealed)}}}});
    ++n;
  }
  if (n > 0) nvr::log::json({{"event", "keys.camera_secrets_rewrapped"}, {"count", n}});
  return n;
}

}  // namespace nvr::server::app
