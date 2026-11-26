#include "config_backup/config_backup.h"

#include <kcrypto/kcrypto.h>
#include <nvr_buildinfo.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::config_backup {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr std::string_view kMagic{"NVRCFGB\0", 8};
constexpr std::string_view kAadPrefix = "nvr-config-backup/1/";
constexpr std::string_view kCredLabel = "nvr-config-backup/1/cred";
constexpr size_t kSalt = 16, kNonce = 12, kTag = 16, kKey = 32, kMac = 32;
constexpr std::string_view kNodeMacLabel = "nvr-config-backup/2/node-mac";
constexpr uint32_t kMaxIterations = 10'000'000;  // 남이 만든 파일이 복원을 오래 붙잡지 않게
// 백업에 넣지 않는 settings 키 — 권한 판(perm_epoch)은 노드 상태이고 복원이 +1 한다.
const std::set<std::string> kSkipSettings = {"perm_epoch"};

// 유도한 키 — 범위를 나가면 지운다.
struct Key {
  std::array<uint8_t, kKey> k{};
  ~Key() { kc_secure_zero(k.data(), k.size()); }
  const uint8_t* data() const { return k.data(); }
};

void check(kc_rc rc, const char* what) {
  if (rc != KC_OK) throw std::runtime_error(std::string("kcrypto ") + what + " 실패: " + kc_last_error());
}

void put16(std::vector<uint8_t>& out, uint16_t v) {
  out.push_back(static_cast<uint8_t>(v >> 8));
  out.push_back(static_cast<uint8_t>(v));
}
void put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}
void put64(std::vector<uint8_t>& out, uint64_t v) {
  for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

// 머리 읽기 — 모자라면 bad_format.
struct Reader {
  std::span<const uint8_t> in;
  size_t at = 0;
  std::span<const uint8_t> take(size_t n) {
    if (in.size() - at < n) throw BackupError("bad_format");
    auto s = in.subspan(at, n);
    at += n;
    return s;
  }
  uint64_t num(size_t n) {
    uint64_t v = 0;
    for (uint8_t b : take(n)) v = (v << 8) | b;
    return v;
  }
  std::string str() {
    const auto n = static_cast<size_t>(num(2));
    auto s = take(n);
    return {s.begin(), s.end()};
  }
};

void derive(std::string_view password, std::span<const uint8_t> salt, uint32_t iterations, Key& out) {
  check(kc_pbkdf2_sha256(reinterpret_cast<const uint8_t*>(password.data()), password.size(), salt.data(), salt.size(),
                         iterations, out.k.data(), out.k.size()),
        "pbkdf2");
}

void credKey(const Key& file_key, Key& out) {
  check(kc_kbkdf_hmac_sha256(file_key.data(), kKey, reinterpret_cast<const uint8_t*>(kCredLabel.data()),
                             kCredLabel.size(), nullptr, 0, out.k.data(), out.k.size()),
        "kbkdf");
}

// 노드 키 MAC = HMAC-SHA256(KBKDF(노드 키, kNodeMacLabel), data)
std::array<uint8_t, kMac> nodeMac(const std::vector<uint8_t>& node_key, std::span<const uint8_t> data) {
  if (node_key.empty()) throw std::logic_error("config backup: 노드 키가 없다");
  Key k;
  check(kc_kbkdf_hmac_sha256(node_key.data(), node_key.size(), reinterpret_cast<const uint8_t*>(kNodeMacLabel.data()),
                             kNodeMacLabel.size(), nullptr, 0, k.k.data(), k.k.size()),
        "kbkdf");
  std::array<uint8_t, kMac> mac{};
  check(kc_hmac_sha256(k.data(), kKey, data.data(), data.size(), mac.data()), "hmac");
  return mac;
}

std::string credAad(const std::string& camera_id) { return std::string(kCredLabel) + "/" + camera_id; }

// nonce(12) ‖ 암호문 ‖ 태그(16)
std::vector<uint8_t> sealCred(const Key& key, const std::string& camera_id, std::span<const uint8_t> plain) {
  std::vector<uint8_t> out(kNonce + plain.size() + kTag);
  check(kc_random(out.data(), kNonce), "random");
  const auto aad = credAad(camera_id);
  check(kc_aead_encrypt(KC_SUITE_ARIA256_GCM, key.data(), out.data(), reinterpret_cast<const uint8_t*>(aad.data()),
                        aad.size(), plain.data(), plain.size(), out.data() + kNonce,
                        out.data() + kNonce + plain.size()),
        "aead");
  return out;
}

std::optional<std::vector<uint8_t>> openCred(const Key& key, const std::string& camera_id,
                                             std::span<const uint8_t> sealed) {
  if (sealed.size() < kNonce + kTag) return std::nullopt;
  const size_t n = sealed.size() - kNonce - kTag;
  std::vector<uint8_t> out(n);
  const auto aad = credAad(camera_id);
  if (kc_aead_decrypt(KC_SUITE_ARIA256_GCM, key.data(), sealed.data(), reinterpret_cast<const uint8_t*>(aad.data()),
                      aad.size(), sealed.data() + kNonce, n, out.data(), sealed.data() + kNonce + n) != KC_OK)
    return std::nullopt;
  return out;
}

std::string sha256Hex(std::span<const uint8_t> data) {
  uint8_t h[32];
  check(kc_sha256(data.data(), data.size(), h), "sha256");
  return nvr::hexEncode(h);
}

std::string quoteId(const std::string& id) { return "\"" + id + "\""; }

// 테이블의 열 · PK 열(지금 스키마)
struct Columns {
  std::set<std::string> all;
  std::vector<std::string> pk;
};
Columns columnsOf(db::Database& db, const std::string& table) {
  Columns c;
  std::vector<std::pair<int64_t, std::string>> pk;
  for (const auto& r : db.query("PRAGMA table_info(" + quoteId(table) + ")")) {
    const auto name = r.at("name").get<std::string>();
    c.all.insert(name);
    if (const int64_t k = r.value("pk", int64_t{0}); k > 0) pk.emplace_back(k, name);
  }
  std::sort(pk.begin(), pk.end());
  for (auto& [_, n] : pk) c.pk.push_back(n);
  return c;
}

json pkOf(const json& row, const Columns& c) {
  json pk = json::object();
  for (const auto& k : c.pk) pk[k] = row.contains(k) ? row[k] : json(nullptr);
  return pk;
}

bool skipped(const std::string& table, const json& row) {
  return table == "settings" && row.contains("key") && row["key"].is_string() &&
         kSkipSettings.count(row["key"].get<std::string>());
}

std::string safeName(const std::string& s) {
  std::string out;
  for (unsigned char ch : s) out.push_back(std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' ? static_cast<char>(ch) : '_');
  return out.empty() ? "node" : out;
}

// "2026-10-27T01:02:03.000000Z" → "20261027T010203Z"
std::string compactUtc(int64_t us) {
  std::string out;
  for (char ch : nvr::isoUtc(us).substr(0, 19))
    if (ch != '-' && ch != ':') out.push_back(ch);
  return out + "Z";
}

std::optional<std::string> readText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(in), {});
}

// p 옆의 임시 파일에 쓰고 그 경로를 돌려준다. 쓰지 못하면 임시 파일을 지우고 던진다.
fs::path writeTemp(const fs::path& p, const std::string& text) {
  fs::path tmp = p;
  tmp += ".restore.tmp";
  std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!out.flush()) {
    out.close();
    std::error_code ec;
    fs::remove(tmp, ec);
    throw std::runtime_error("설정 파일을 쓰지 못했다");
  }
  return tmp;
}

// nvr-server.json 에서 REST 복원이 과거 값으로 되돌려도 되는 키(허용 목록) — 나머지는 지금 값으로 남긴다. 로컬 콘솔만 바꾸는 값
// (product · key_store · tls · cluster · node · 경로 · 포트 · bootstrap · test_mode · volumes · account)과 보안 값(password_iterations ·
// onvif · time · bootstrap_admin_password)이 과거로 돌아가지 않게(결정 E 리뷰 E2 · I · E 리뷰 MINOR ②). 모르는 키도 남긴다.
const std::set<std::string> kRestorableConfigKeys = {"live", "live_linger_s"};

// 지금 설정에 허용 목록의 키만 백업 값으로 바꾼 원문. 그 밖의 키가 백업과 다르면 kept 에 적는다(다르지 않으면 백업 원문 그대로).
// 어느 쪽이든 JSON 객체가 아니면 nullopt(설정 파일을 되돌리지 않는다).
std::optional<std::string> restorableConfig(const std::string& backup_text, const std::optional<std::string>& current_text,
                                            std::vector<std::string>& kept) {
  const json b = json::parse(backup_text, nullptr, false);
  const json c = current_text ? json::parse(*current_text, nullptr, false) : json::object();
  if (!b.is_object() || !c.is_object()) return std::nullopt;
  json merged = c;
  std::set<std::string> keys;
  for (const auto& [k, v] : b.items()) keys.insert(k);
  for (const auto& [k, v] : c.items()) keys.insert(k);
  for (const auto& k : keys) {
    const json bv = b.contains(k) ? b[k] : json(), cv = c.contains(k) ? c[k] : json();
    if (!kRestorableConfigKeys.count(k)) {
      if (bv != cv) kept.push_back(k);
      continue;
    }
    if (b.contains(k))
      merged[k] = bv;
    else
      merged.erase(k);
  }
  return kept.empty() ? backup_text : merged.dump(2) + "\n";
}

// 옮기지 않고 나가면 임시 파일(다른 시점의 설정 원문)을 지운다.
struct TempFile {
  fs::path path;
  ~TempFile() {
    std::error_code ec;
    if (!path.empty()) fs::remove(path, ec);
  }
};

}  // namespace

ConfigBackup::ConfigBackup(db::Database& db, ISecretBox* secrets, Options opts)
    : db_(db), secrets_(secrets), opts_(std::move(opts)) {}

Created ConfigBackup::create(std::string_view password) {
  if (opts_.node_mac_key.empty()) throw std::logic_error("config backup: 노드 키가 없다");
  const int64_t now = nvr::nowUs();
  std::vector<uint8_t> salt(kSalt), nonce(kNonce);
  check(kc_random(salt.data(), salt.size()), "random");
  check(kc_random(nonce.data(), nonce.size()), "random");
  Key key, cred;
  derive(password, salt, opts_.iterations, key);
  credKey(key, cred);

  json tables = json::object(), creds = json::object();
  {
    // 한 읽기 시점의 설정 — 테이블 사이가 어긋나지 않게 DB 잠금을 쥔 채 읽는다.
    std::lock_guard lk(db_.mutex());
    for (const auto& t : db::Database::replicatedTables()) {
      json rows = json::array();
      for (auto row : db_.query("SELECT * FROM " + quoteId(t))) {
        if (skipped(t, row)) continue;
        if (t == "cameras" && row.contains("password_enc") && row["password_enc"].is_object()) {
          const auto id = row.value("id", "");
          const auto enc = nvr::base64Decode(row["password_enc"].value("$b64", ""));
          std::optional<std::vector<uint8_t>> plain;
          if (secrets_ && enc) plain = secrets_->open("nvr-cred|" + id, *enc);
          if (plain) {
            creds[id] = nvr::base64Encode(sealCred(cred, id, *plain));
            kc_secure_zero(plain->data(), plain->size());
          } else {
            nvr::log::json({{"level", "warn"}, {"event", "config_backup.camera_secret_skipped"}, {"camera", id}});
          }
          row["password_enc"] = nullptr;
        }
        rows.push_back(std::move(row));
      }
      tables[t] = std::move(rows);
    }
  }
  json payload = {{"format", kFormatVersion},
                  {"node_id", opts_.node_id},
                  {"product_version", NVR_PRODUCT_VERSION},
                  {"created_us", now},
                  {"tables", std::move(tables)},
                  {"credentials", std::move(creds)},
                  {"config_file", nullptr}};
  if (!opts_.config_file.empty())
    if (auto text = readText(opts_.config_file)) payload["config_file"] = *text;

  std::vector<uint8_t> out(kMagic.begin(), kMagic.end());
  put16(out, kFormatVersion);
  put32(out, opts_.iterations);
  out.insert(out.end(), salt.begin(), salt.end());
  put64(out, static_cast<uint64_t>(now));
  out.insert(out.end(), nonce.begin(), nonce.end());
  const std::string version = NVR_PRODUCT_VERSION;
  put16(out, static_cast<uint16_t>(opts_.node_id.size()));
  out.insert(out.end(), opts_.node_id.begin(), opts_.node_id.end());
  put16(out, static_cast<uint16_t>(version.size()));
  out.insert(out.end(), version.begin(), version.end());

  std::string aad = std::string(kAadPrefix) + opts_.node_id + version;
  aad.append(out.begin(), out.end());
  std::string plain = payload.dump();
  const size_t head = out.size();
  out.resize(head + plain.size() + kTag);
  const kc_rc rc = kc_aead_encrypt(KC_SUITE_ARIA256_GCM, key.data(), nonce.data(),
                                   reinterpret_cast<const uint8_t*>(aad.data()), aad.size(),
                                   reinterpret_cast<const uint8_t*>(plain.data()), plain.size(), out.data() + head,
                                   out.data() + head + plain.size());
  kc_secure_zero(plain.data(), plain.size());
  check(rc, "aead");

  const auto mac = nodeMac(opts_.node_mac_key, out);
  out.insert(out.end(), mac.begin(), mac.end());

  Created c;
  c.filename = "nvr-config-" + safeName(opts_.node_id) + "-" + compactUtc(now) + ".ncb";
  c.sha256 = sha256Hex(out);
  c.bytes = std::move(out);
  return c;
}

Restored ConfigBackup::restore(std::span<const uint8_t> file, std::string_view password, const std::string& mode,
                               const RestoreChecks& checks) {
  if (mode != "merge" && mode != "replace") throw std::invalid_argument("mode 는 merge · replace 다");
  if (opts_.node_mac_key.empty()) throw std::logic_error("config backup: 노드 키가 없다");
  Restored r;
  r.sha256 = sha256Hex(file);
  r.mode = mode;

  Reader rd{file};
  const auto magic = rd.take(kMagic.size());
  if (!std::equal(magic.begin(), magic.end(), kMagic.begin())) throw BackupError("bad_format");
  if (rd.num(2) != kFormatVersion) throw BackupError("unsupported_version");
  const auto iterations = static_cast<uint32_t>(rd.num(4));
  if (iterations == 0 || iterations > kMaxIterations) throw BackupError("bad_format");
  const auto salt = rd.take(kSalt);
  r.created_us = static_cast<int64_t>(rd.num(8));
  const auto nonce = rd.take(kNonce);
  r.source_node = rd.str();
  const std::string version = rd.str();
  const size_t head = rd.at;
  if (file.size() - head < kTag + kMac) throw BackupError("bad_format");
  const size_t n = file.size() - head - kTag - kMac;

  Key key, cred;
  derive(password, salt, iterations, key);
  credKey(key, cred);
  std::string aad = std::string(kAadPrefix) + r.source_node + version;
  aad.append(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(head));
  std::string plain(n, '\0');
  if (kc_aead_decrypt(KC_SUITE_ARIA256_GCM, key.data(), nonce.data(), reinterpret_cast<const uint8_t*>(aad.data()),
                      aad.size(), file.data() + head, n, reinterpret_cast<uint8_t*>(plain.data()),
                      file.data() + head + n) != KC_OK)
    throw BackupError("auth_failed");
  // 비밀번호가 맞아도 이 노드 키로 만든 파일이 아니면 받지 않는다(남이 만든 계정 · 프로파일 행을 넣지 못하게).
  const auto body = file.first(file.size() - kMac);
  const auto mac = nodeMac(opts_.node_mac_key, body);
  uint8_t diff = 0;
  for (size_t i = 0; i < kMac; ++i) diff |= static_cast<uint8_t>(mac[i] ^ file[body.size() + i]);
  if (diff != 0) {
    kc_secure_zero(plain.data(), plain.size());
    throw BackupError("node_mac");
  }
  json payload = json::parse(plain, nullptr, false);
  kc_secure_zero(plain.data(), plain.size());
  if (!payload.is_object() || payload.value("format", 0) != kFormatVersion || !payload.contains("tables") ||
      !payload["tables"].is_object())
    throw BackupError("bad_format");
  const json& tables = payload["tables"];
  const json creds = payload.value("credentials", json::object());

  // nvr-server.json 은 노드마다 다르다(node_id · 포트 · 이중화) — 같은 노드의 백업을 통째로 되돌릴 때만 쓴다. 쓸 수 없는 것을
  // 테이블을 바꾼 뒤에 알면 되돌릴 수 없으므로 먼저 임시 파일에 써 둔다.
  TempFile config_tmp;
  if (mode == "replace" && r.source_node == opts_.node_id && !opts_.config_file.empty() &&
      payload.contains("config_file") && payload["config_file"].is_string()) {
    if (auto text = restorableConfig(payload["config_file"].get<std::string>(), readText(opts_.config_file),
                                     r.config_local_kept)) {
      if (checks.dry_run)
        r.config_file_restored = true;  // 미리보기 — 쓰지 않는다
      else
        config_tmp.path = writeTemp(opts_.config_file, *text);
    }
    else
      nvr::log::json({{"level", "warn"}, {"event", "config.restore_file_skipped"}, {"reason", "not_json_object"}});
  }

  struct DryRunRollback {};
  try {
  db_.transaction([&](db::Database& db) {
    if (checks.before) checks.before(db);
    for (const auto& t : db::Database::replicatedTables()) {
      const auto it = tables.find(t);
      if (it == tables.end() || !it->is_array()) continue;
      const Columns cols = columnsOf(db, t);
      int upserted = 0, removed = 0;
      if (mode == "replace") {
        std::set<std::string> keep;
        for (const auto& row : *it) keep.insert(pkOf(row, cols).dump());
        std::string sel;
        for (const auto& k : cols.pk) sel += (sel.empty() ? "" : ",") + quoteId(k);
        for (const auto& row : db.query("SELECT " + sel + " FROM " + quoteId(t))) {
          if (skipped(t, row) || keep.count(pkOf(row, cols).dump())) continue;
          db.remove(t, pkOf(row, cols));
          ++removed;
        }
      }
      for (const auto& src : *it) {
        if (!src.is_object() || skipped(t, src)) continue;
        json row = json::object();
        for (const auto& [k, v] : src.items())
          if (cols.all.count(k)) row[k] = v;
        if (t == "cameras") {
          const auto id = row.value("id", "");
          row.erase("password_enc");
          std::optional<std::vector<uint8_t>> plain_pw;
          if (auto c = creds.find(id); c != creds.end() && c->is_string())
            if (auto sealed = nvr::base64Decode(c->get<std::string>())) plain_pw = openCred(cred, id, *sealed);
          if (plain_pw && secrets_) {
            const auto enc = secrets_->seal("nvr-cred|" + id, *plain_pw);
            row["password_enc"] = {{"$b64", nvr::base64Encode(enc)}};
          } else if (mode == "replace") {
            row["password_enc"] = nullptr;
          }
          if (plain_pw) kc_secure_zero(plain_pw->data(), plain_pw->size());
        }
        db.upsert(t, row);
        ++upserted;
      }
      r.counts[t] = {{"upserted", upserted}, {"removed", removed}};
    }
    if (checks.after) checks.after(db);
    if (checks.dry_run) throw DryRunRollback{};  // 바꾼 것을 모두 되돌린다(oplog · 알림 포함)
  });
  } catch (const DryRunRollback&) {
    return r;
  }

  if (!config_tmp.path.empty()) {
    // 설정 MAC 감시 스레드가 파일만 바뀐 틈을 보지 않게 DB 잠금을 쥔 채 바꾸고 다시 봉인한다(감시는 같은 잠금을 잡는다).
    std::lock_guard lk(db_.mutex());
    TempFile old;  // 바꾸기 전의 파일 — 다시 봉인하지 못하면 되돌린다
    try {
      r.config_file_reason = "config_file";
      fs::path keep = opts_.config_file;
      keep += ".restore.old";
      if (fs::exists(opts_.config_file)) {
        old.path = keep;
        fs::copy_file(opts_.config_file, keep, fs::copy_options::overwrite_existing);
      }
      fs::rename(config_tmp.path, opts_.config_file);
      config_tmp.path.clear();
      r.config_file_restored = true;
      r.config_file_reason = "config_reseal";
      if (opts_.reseal_config) opts_.reseal_config();
      r.config_file_reason.clear();
    } catch (const std::exception& e) {
      r.config_file_error = e.what();
      if (r.config_file_restored) {
        std::error_code ec;
        if (old.path.empty())
          fs::remove(opts_.config_file, ec);
        else
          fs::rename(old.path, opts_.config_file, ec);
        if (!ec) r.config_file_restored = false;
        // 되돌리지 못했으면 사본을 남긴다 — 봉인과 맞는 유일한 원본이다.
        if (ec && !old.path.empty()) r.config_file_kept = old.path;
        old.path.clear();
      }
    }
  }
  return r;
}

}  // namespace nvr::server::config_backup
