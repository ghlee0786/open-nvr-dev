#include "nvrstore/keys.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace nvr::store {

namespace fs = std::filesystem;
using kcrypto::SecretBytes;
using nlohmann::json;

namespace {

constexpr size_t kKeyLen = 32, kNonceLen = 12, kTagLen = 16, kKcvLen = 16;
constexpr int64_t kDayUs = 86'400'000'000;
constexpr int kMaxBackupDays = 35;  // PRD R1.5 키 백업 보관 기간 B 상한

// PRD R1.5 그대로. 다시 열 때를 위해 IF NOT EXISTS 만 더했다.
constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS meta      (k TEXT PRIMARY KEY, v TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS kek       (id TEXT PRIMARY KEY,
                        node_id TEXT NOT NULL,
                        kwk_provider TEXT NOT NULL CHECK(kwk_provider IN('dpapi-machine','systemd-creds','test-passphrase')),
                        nonce BLOB NOT NULL, wrapped BLOB NOT NULL,
                        kcv BLOB NOT NULL,
                        state TEXT NOT NULL CHECK(state IN('active','retiring','retired')),
                        escrowed_us INTEGER,
                        created_us INTEGER NOT NULL, retired_us INTEGER);
CREATE TABLE IF NOT EXISTS dek       (id INTEGER PRIMARY KEY AUTOINCREMENT,
                        scope TEXT NOT NULL CHECK(scope IN('rec','clip')),
                        camera_id TEXT NOT NULL,
                        day TEXT NOT NULL,
                        ref TEXT NOT NULL DEFAULT '',
                        suite INTEGER NOT NULL CHECK(suite IN(1,2)),
                        kek_id TEXT NOT NULL REFERENCES kek(id),
                        wrapped BLOB NOT NULL,
                        created_us INTEGER NOT NULL);
CREATE UNIQUE INDEX IF NOT EXISTS dek_key ON dek(scope, camera_id, day, ref);
CREATE INDEX IF NOT EXISTS dek_kek ON dek(kek_id);
CREATE TABLE IF NOT EXISTS dek_shredded (id INTEGER PRIMARY KEY,
                        scope TEXT NOT NULL, camera_id TEXT NOT NULL, day TEXT NOT NULL, ref TEXT NOT NULL,
                        shredded_us INTEGER NOT NULL,
                        reason TEXT NOT NULL CHECK(reason IN('retention','volume_full','manual','camera_deleted')));
CREATE TABLE IF NOT EXISTS node_keys (name TEXT NOT NULL CHECK(name IN('audit','ticket','config','config_mac')),
                        aud TEXT NOT NULL DEFAULT '',
                        version INTEGER NOT NULL,
                        kek_id TEXT NOT NULL REFERENCES kek(id),
                        wrapped BLOB NOT NULL,
                        state TEXT NOT NULL CHECK(state IN('active','verify_only','retired')),
                        created_us INTEGER NOT NULL,
                        PRIMARY KEY(name, aud, version));
)SQL";

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error("keys: " + what); }

std::string u8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

// ---------------------------------------------------------------- SQLite

void exec(sqlite3* db, const char* sql) {
  char* err = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
    std::string msg = std::string("SQL 실행 실패 — ") + (err ? err : sqlite3_errmsg(db));
    sqlite3_free(err);
    fail(msg);
  }
}

class Stmt {
 public:
  Stmt(sqlite3* db, const std::string& sql) : db_(db) {
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &s_, nullptr) != SQLITE_OK)
      fail(std::string("SQL 준비 실패 — ") + sqlite3_errmsg(db));
  }
  ~Stmt() { sqlite3_finalize(s_); }
  Stmt(const Stmt&) = delete;
  Stmt& operator=(const Stmt&) = delete;

  Stmt& bind(int i, int64_t v) {
    sqlite3_bind_int64(s_, i, v);
    return *this;
  }
  // keys.db 의 문자열은 NOT NULL 이라 "" 도 그대로 넣는다.
  Stmt& bind(int i, std::string_view v) {
    sqlite3_bind_text(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  Stmt& bind(int i, std::span<const uint8_t> v) {
    sqlite3_bind_blob(s_, i, v.empty() ? "" : static_cast<const void*>(v.data()), static_cast<int>(v.size()),
                      SQLITE_TRANSIENT);
    return *this;
  }
  bool step() {
    const int rc = sqlite3_step(s_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    fail(std::string("SQL 실행 실패 — ") + sqlite3_errmsg(db_));
  }
  void run() {
    while (step()) {
    }
  }
  int64_t i64(int c) { return sqlite3_column_int64(s_, c); }
  bool isNull(int c) { return sqlite3_column_type(s_, c) == SQLITE_NULL; }
  std::string text(int c) {
    const auto* p = sqlite3_column_text(s_, c);
    return p ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(sqlite3_column_bytes(s_, c))) : "";
  }
  std::vector<uint8_t> blob(int c) {
    const auto* p = static_cast<const uint8_t*>(sqlite3_column_blob(s_, c));
    return p ? std::vector<uint8_t>(p, p + sqlite3_column_bytes(s_, c)) : std::vector<uint8_t>{};
  }

 private:
  sqlite3* db_;
  sqlite3_stmt* s_ = nullptr;
};

// BEGIN IMMEDIATE … COMMIT. commit 전에 스코프를 나가면 되돌린다.
class Tx {
 public:
  explicit Tx(sqlite3* db) : db_(db) { exec(db_, "BEGIN IMMEDIATE"); }
  ~Tx() {
    if (!done_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
  }
  void commit() {
    exec(db_, "COMMIT");
    done_ = true;
  }

 private:
  sqlite3* db_;
  bool done_ = false;
};

sqlite3* openDb(const fs::path& path, int flags) {
  sqlite3* db = nullptr;
  const int rc = sqlite3_open_v2(u8(path).c_str(), &db, flags | SQLITE_OPEN_FULLMUTEX, nullptr);
  if (rc != SQLITE_OK) {
    std::string msg = db ? sqlite3_errmsg(db) : "메모리 부족";
    sqlite3_close_v2(db);
    fail("DB 열기 실패(" + u8(path) + ") — " + msg);
  }
  sqlite3_busy_timeout(db, 5000);
  return db;
}

// SQLite 온라인 백업 API 로 src 의 main 을 dst 파일로 복사한다. dst 는 롤백 저널 모드로 둔다(-wal 없는 파일 하나).
void backupDb(sqlite3* src, const fs::path& dst_path) {
  sqlite3* dst = openDb(dst_path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
  sqlite3_backup* b = sqlite3_backup_init(dst, "main", src, "main");
  int rc = b ? sqlite3_backup_step(b, -1) : SQLITE_ERROR;
  if (b) sqlite3_backup_finish(b);
  std::string err = sqlite3_errmsg(dst);
  if (rc == SQLITE_DONE) rc = sqlite3_exec(dst, "PRAGMA journal_mode=DELETE", nullptr, nullptr, nullptr);
  sqlite3_close_v2(dst);
  if (rc != SQLITE_OK && rc != SQLITE_DONE) fail("백업 실패 — " + err);
}

// ---------------------------------------------------------------- 파일

std::optional<std::string> readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// 임시 이름에 쓰고 fsync 한 뒤 이름을 바꾼다 — 중간에 끊겨도 반쯤 쓴 키 파일이 남지 않는다(R1.5 교체 1단계).
void writeDurable(const fs::path& p, std::string_view data) {
  fs::path tmp = p;
  tmp += ".tmp";
#ifdef _WIN32
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) fail("파일을 만들 수 없다: " + u8(tmp));
  DWORD n = 0;
  const bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &n, nullptr) && n == data.size() &&
                  FlushFileBuffers(h);
  CloseHandle(h);
  if (!ok || !MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    fail("파일을 쓸 수 없다: " + u8(p));
#else
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) fail("파일을 만들 수 없다: " + u8(tmp));
  size_t off = 0;
  while (off < data.size()) {
    const ssize_t w = ::write(fd, data.data() + off, data.size() - off);
    if (w <= 0) break;
    off += static_cast<size_t>(w);
  }
  const bool ok = off == data.size() && ::fsync(fd) == 0;
  ::close(fd);
  if (!ok || ::rename(tmp.c_str(), p.c_str()) != 0) fail("파일을 쓸 수 없다: " + u8(p));
  const int dfd = ::open(p.parent_path().empty() ? "." : p.parent_path().c_str(), O_RDONLY | O_DIRECTORY);
  if (dfd >= 0) {
    ::fsync(dfd);
    ::close(dfd);
  }
#endif
}

// 같은 크기의 0 으로 덮어쓰고 지운다(옛 kek-<id>.bin, R1.5 교체 4단계).
void shredFile(const fs::path& p) {
  std::error_code ec;
  const auto size = fs::file_size(p, ec);
  if (ec) return;
  {
    std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
    const std::string zeros(static_cast<size_t>(size), '\0');
    f.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    f.flush();
  }
  fs::remove(p, ec);
}

bool hasKekFiles(const fs::path& dir) {
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    const auto name = u8(e.path().filename());
    if (name.starts_with("kek-") && name.ends_with(".bin")) return true;
  }
  return false;
}

// ---------------------------------------------------------------- 암호

void randomBytes(uint8_t* out, size_t n) {
  if (kc_random(out, n) != KC_OK) fail(std::string("kc_random 실패 — ") + kc_last_error());
}

std::vector<uint8_t> randomVec(size_t n) {
  std::vector<uint8_t> v(n);
  randomBytes(v.data(), n);
  return v;
}

std::span<const uint8_t> bytesOf(std::string_view s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

// 원 키(KWK · EWK)로 한 번 감싸기: wrapped = ct ‖ tag
std::vector<uint8_t> sealRaw(const SecretBytes& key, std::string_view aad, const std::vector<uint8_t>& nonce,
                             std::span<const uint8_t> plain) {
  std::vector<uint8_t> out(plain.size() + kTagLen);
  if (kc_aead_encrypt(KC_SUITE_ARIA256_GCM, key.data(), nonce.data(), bytesOf(aad).data(), aad.size(), plain.data(),
                      plain.size(), out.data(), out.data() + plain.size()) != KC_OK)
    fail(std::string("감싸기 실패 — ") + kc_last_error());
  return out;
}

std::optional<SecretBytes> openRaw(const SecretBytes& key, std::string_view aad, std::span<const uint8_t> nonce,
                                   std::span<const uint8_t> wrapped) {
  if (nonce.size() != kNonceLen || wrapped.size() != kKeyLen + kTagLen) return std::nullopt;
  SecretBytes out(kKeyLen);
  if (kc_aead_decrypt(KC_SUITE_ARIA256_GCM, key.data(), nonce.data(), bytesOf(aad).data(), aad.size(), wrapped.data(),
                      kKeyLen, out.data(), wrapped.data() + kKeyLen) != KC_OK)
    return std::nullopt;
  return out;
}

// KCV = HMAC-SHA256(KEK, "nvr-kcv") 앞 16B(R1.5)
std::vector<uint8_t> kcvOf(const SecretBytes& kek) {
  static constexpr char kLabel[] = "nvr-kcv";
  uint8_t h[32];
  if (kc_hmac_sha256(kek.data(), kek.size(), reinterpret_cast<const uint8_t*>(kLabel), sizeof kLabel - 1, h) != KC_OK)
    fail("KCV 계산 실패");
  std::vector<uint8_t> out(h, h + kKcvLen);
  kc_secure_zero(h, sizeof h);
  return out;
}

SecretBytes pbkdf2(std::string_view pass, std::span<const uint8_t> salt, uint32_t iter) {
  SecretBytes out(kKeyLen);
  if (kc_pbkdf2_sha256(bytesOf(pass).data(), pass.size(), salt.data(), salt.size(), iter, out.data(), out.size()) !=
      KC_OK)
    fail("PBKDF2 실패");
  return out;
}

// 상수 시간 비교(KCV)
bool sameBytes(std::span<const uint8_t> a, std::span<const uint8_t> b) {
  if (a.size() != b.size()) return false;
  uint8_t d = 0;
  for (size_t i = 0; i < a.size(); ++i) d |= a[i] ^ b[i];
  return d == 0;
}

std::vector<uint8_t> b64(const json& j, const char* key) {
  auto v = nvr::base64Decode(j.at(key).get<std::string>());
  if (!v) fail(std::string(key) + " 이 base64 가 아니다");
  return *v;
}

// ---------------------------------------------------------------- 이름 · AAD(R1.5: UTF-8, 구분자 '/')

const char* scopeName(DekScope s) { return s == DekScope::Clip ? "clip" : "rec"; }

DekScope scopeOf(const std::string& s) { return s == "clip" ? DekScope::Clip : DekScope::Rec; }

const char* reasonName(ShredReason r) {
  switch (r) {
    case ShredReason::Retention: return "retention";
    case ShredReason::VolumeFull: return "volume_full";
    case ShredReason::Manual: return "manual";
    case ShredReason::CameraDeleted: return "camera_deleted";
  }
  return "manual";
}

const char* kindName(NodeKeyKind k) {
  switch (k) {
    case NodeKeyKind::Audit: return "audit";
    case NodeKeyKind::Ticket: return "ticket";
    case NodeKeyKind::Config: return "config";
    case NodeKeyKind::ConfigMac: return "config_mac";
  }
  return "audit";
}

std::string kekAad(const std::string& node_id, const std::string& kek_id) { return "nvr-kek/2/" + node_id + "/" + kek_id; }

std::string escrowAad(const std::string& node_id, const std::string& kek_id) {
  return "nvr-escrow/2/" + node_id + "/" + kek_id;
}

std::string dekAad(DekScope scope, const std::string& camera_id, const std::string& day, const std::string& ref,
                   int suite) {
  return std::string("nvr-dek/2/") + scopeName(scope) + "/" + camera_id + "/" + day + "/" + ref + "/" +
         std::to_string(suite);
}

std::string nodeKeyAad(NodeKeyKind kind, const std::string& aud, int version) {
  return std::string("nvr-node-key/2/") + kindName(kind) + "/" + aud + "/" + std::to_string(version);
}

void checkAud(NodeKeyKind kind, const std::string& aud) {
  if ((kind == NodeKeyKind::Ticket) == aud.empty())
    throw std::invalid_argument("keys: ticket 노드 키는 aud(검증 노드 id)가 있어야 하고, 그 밖은 aud 가 비어야 한다");
  if (aud.find('/') != std::string::npos) throw std::invalid_argument("keys: aud 에 '/' 를 쓸 수 없다");
}

// R1.5 의 20자는 글자 수다(UTF-8 이어지는 바이트는 세지 않는다).
size_t charCount(std::string_view s) {
  return static_cast<size_t>(std::count_if(s.begin(), s.end(), [](char c) { return (c & 0xC0) != 0x80; }));
}

// yyyymmddThhmmss(UTC)
std::string stamp(int64_t us) {
  const std::string day = nvr::dayOf(us);
  const int64_t sec = (us - nvr::dayStartUs(day)) / 1'000'000;
  char buf[32];
  std::snprintf(buf, sizeof buf, "%sT%02d%02d%02d", day.c_str(), static_cast<int>(sec / 3600),
                static_cast<int>(sec / 60 % 60), static_cast<int>(sec % 60));
  return buf;
}

std::optional<int64_t> stampUs(std::string_view s) {
  if (s.size() != 15 || s[8] != 'T' || !std::all_of(s.begin(), s.begin() + 8, ::isdigit) ||
      !std::all_of(s.begin() + 9, s.end(), ::isdigit))
    return std::nullopt;
  const int hh = std::stoi(std::string(s.substr(9, 2))), mm = std::stoi(std::string(s.substr(11, 2))),
            ss = std::stoi(std::string(s.substr(13, 2)));
  return nvr::dayStartUs(s.substr(0, 8)) + (hh * 3600 + mm * 60 + ss) * int64_t{1'000'000};
}

// kek-<id>.bin(R1.5). kdf 는 공급자가 준 JSON(없으면 null).
std::string kekFileJson(const std::string& kek_id, const std::string& node_id, const std::string& provider,
                        const std::vector<uint8_t>& nonce, const std::vector<uint8_t>& wrapped,
                        const std::vector<uint8_t>& kcv, const std::string& kdf) {
  return json{{"v", 2},
              {"kek_id", kek_id},
              {"node_id", node_id},
              {"kwk_provider", provider},
              {"nonce", nvr::base64Encode(nonce)},
              {"wrapped", nvr::base64Encode(wrapped)},
              {"kcv", nvr::base64Encode(kcv)},
              {"kdf", kdf.empty() ? json(nullptr) : json::parse(kdf)}}
      .dump();
}

struct KekRow {
  std::string id, node_id, provider;
  std::vector<uint8_t> nonce, wrapped, kcv;
  std::string state;
};

struct DekRow {
  int64_t id = 0;
  DekScope scope = DekScope::Rec;
  std::string camera_id, day, ref;
  uint16_t suite = 0;
  std::string kek_id;
  std::vector<uint8_t> wrapped;
};

constexpr const char* kDekCols = "id,scope,camera_id,day,ref,suite,kek_id,wrapped";
DekRow readDek(Stmt& s) {
  return DekRow{s.i64(0), scopeOf(s.text(1)), s.text(2), s.text(3), s.text(4), static_cast<uint16_t>(s.i64(5)),
                s.text(6), s.blob(7)};
}

void validateName(const std::string& camera_id, const std::string& day, const std::string& ref, DekScope scope) {
  if (camera_id.empty() || camera_id.find('/') != std::string::npos)
    throw std::invalid_argument("keys: camera_id 가 비었거나 '/' 가 있다");
  if (day.size() != 8 || !std::all_of(day.begin(), day.end(), ::isdigit))
    throw std::invalid_argument("keys: day 는 UTC yyyymmdd");
  if (ref.find('/') != std::string::npos) throw std::invalid_argument("keys: ref 에 '/' 를 쓸 수 없다");
  if ((scope == DekScope::Clip) == ref.empty())
    throw std::invalid_argument("keys: clip DEK 는 ref(event_id)가 있어야 하고 rec DEK 는 ref 가 비어야 한다");
}

}  // namespace

// ---------------------------------------------------------------- KeyStore::Impl

struct KeyStore::Impl {
  fs::path keys_dir;
  std::string node_id;
  IKwkProvider* provider = nullptr;
  std::unique_ptr<IKwkProvider> owned_provider;  // 옛 openOrCreate 어댑터의 패스프레이즈 공급자
  bool allow_test_passphrase = false;
  sqlite3* db = nullptr;
  std::mutex mu;
  std::mutex rotate_mu;  // KEK · KWK 교체를 줄 세운다(mu 보다 먼저 잡는다 — 콜백 · 훅을 부르는 동안 mu 를 놓으므로)
  std::function<void(KeyStore&)> external_rewrap;
  std::map<std::string, kcrypto::AeadContext> keks;  // active · retiring(키 스케줄은 kcrypto 안에만)
  std::string active;

  ~Impl() { sqlite3_close_v2(db); }

  KwkScope scope() const { return {keys_dir, node_id}; }

  std::optional<std::string> meta(const char* k) {
    Stmt q(db, "SELECT v FROM meta WHERE k=?");
    q.bind(1, std::string_view(k));
    if (!q.step()) return std::nullopt;
    return q.text(0);
  }
  void setMeta(const char* k, const std::string& v) {
    Stmt(db, "INSERT OR REPLACE INTO meta(k,v) VALUES(?,?)").bind(1, std::string_view(k)).bind(2, v).run();
  }

  std::vector<KekRow> kekRows(const char* where) {
    Stmt q(db, std::string("SELECT id,node_id,kwk_provider,nonce,wrapped,kcv,state FROM kek WHERE ") + where +
                   " ORDER BY created_us");
    std::vector<KekRow> out;
    while (q.step()) out.push_back(KekRow{q.text(0), q.text(1), q.text(2), q.blob(3), q.blob(4), q.blob(5), q.text(6)});
    return out;
  }

  std::vector<std::string> kekIds(const char* state) {
    std::vector<std::string> out;
    for (auto& r : kekRows((std::string("state='") + state + "'").c_str())) out.push_back(r.id);
    return out;
  }

  fs::path kekFile(const std::string& id) const { return keys_dir / (id + ".bin"); }

  // KEK 하나를 푼다: kek-<id>.bin 과 keys.db 행 가운데 공급자가 맞고 풀리는 쪽(둘 중 하나가 깨져도 푼다). 풀린 KEK 의
  // KCV 가 keys.db 의 kcv 와 다르면 시작을 거부한다. 다른 쪽이 낡았거나 깨졌으면 풀린 값으로 고쳐 쓴다.
  SecretBytes unwrapKek(const KekRow& row, std::map<std::string, SecretBytes>& kwks) {
    struct Candidate {
      std::string provider, kdf;
      std::vector<uint8_t> nonce, wrapped, kcv;
      bool from_file;
    };
    std::vector<Candidate> cands;
    bool file_ok = false;
    if (auto text = readFile(kekFile(row.id))) {
      try {
        const auto j = json::parse(*text);
        if (j.at("v").get<int>() == 2 && j.at("kek_id").get<std::string>() == row.id &&
            j.at("node_id").get<std::string>() == node_id) {
          cands.push_back(Candidate{j.at("kwk_provider").get<std::string>(),
                                    j.at("kdf").is_null() ? std::string() : j.at("kdf").dump(), b64(j, "nonce"),
                                    b64(j, "wrapped"), b64(j, "kcv"), true});
          file_ok = true;
        }
      } catch (const std::exception&) {
        // 깨진 파일 — keys.db 행으로 푼다.
      }
    }
    cands.push_back(Candidate{row.provider, meta("kwk_kdf").value_or(""), row.nonce, row.wrapped, row.kcv, false});

    std::string why = "공급자 '" + provider->name() + "' 와 맞는 KEK 사본이 없다";
    for (const auto& c : cands) {
      if (c.provider != provider->name()) continue;
      auto it = kwks.find(c.kdf);
      if (it == kwks.end()) {
        try {
          it = kwks.emplace(c.kdf, provider->load(scope(), c.kdf)).first;
        } catch (const std::exception& e) {
          why = e.what();
          continue;
        }
      }
      auto kek = openRaw(it->second, kekAad(node_id, row.id), c.nonce, c.wrapped);
      if (!kek) {
        why = "KWK 로 풀 수 없다(패스프레이즈 · 공급자가 다르거나 파일이 손상되었다)";
        continue;
      }
      const auto kcv = kcvOf(*kek);
      if (!sameBytes(kcv, row.kcv) || !sameBytes(kcv, c.kcv)) fail("KEK " + row.id + " 의 KCV 가 맞지 않는다 — 시작을 거부한다");
      if (c.from_file && (c.nonce != row.nonce || c.wrapped != row.wrapped || c.provider != row.provider)) {
        Stmt(db, "UPDATE kek SET nonce=?, wrapped=?, kwk_provider=? WHERE id=?")
            .bind(1, c.nonce)
            .bind(2, c.wrapped)
            .bind(3, c.provider)
            .bind(4, row.id)
            .run();
        if (c.kdf != meta("kwk_kdf").value_or("")) setMeta("kwk_kdf", c.kdf);
      } else if (!c.from_file && !file_ok) {
        writeDurable(kekFile(row.id), kekFileJson(row.id, node_id, c.provider, c.nonce, c.wrapped, row.kcv, c.kdf));
      }
      return std::move(*kek);
    }
    fail("KEK " + row.id + " 를 풀 수 없다 — " + why);
  }

  void loadKeks() {
    keks.clear();
    active.clear();
    std::map<std::string, SecretBytes> kwks;  // kdf → KWK. 스코프를 나가면 제로화된다.
    for (const auto& row : kekRows("state IN ('active','retiring')")) {
      auto kek = unwrapKek(row, kwks);
      keks.insert_or_assign(row.id, kcrypto::AeadContext(KC_SUITE_ARIA256_GCM, kek.data()));
      if (row.state == "active") active = row.id;
    }
  }

  // 새 KEK(R1.5 교체 1단계 · 첫 시작): DRBG → KWK 로 감싸 kek-<id>.bin(임시 이름 → fsync → 이름 바꾸기) → keys.db 에
  // active 행 · 옛 active 는 retiring · kek_seq — 한 트랜잭션.
  void newKek(bool first) {
    const int64_t n = std::stoll(meta("kek_seq").value_or("0")) + 1;
    const std::string id = "kek-" + node_id.substr(0, 8) + "-" + std::to_string(n);
    std::string kdf = meta("kwk_kdf").value_or("");
    SecretBytes kwk = first ? provider->create(scope(), kdf) : provider->load(scope(), kdf);
    SecretBytes kek(kKeyLen);
    randomBytes(kek.data(), kek.size());
    const auto kcv = kcvOf(kek);
    const auto nonce = randomVec(kNonceLen);
    const auto wrapped = sealRaw(kwk, kekAad(node_id, id), nonce, kek.span());
    writeDurable(kekFile(id), kekFileJson(id, node_id, provider->name(), nonce, wrapped, kcv, kdf));
    Tx tx(db);
    if (!active.empty()) Stmt(db, "UPDATE kek SET state='retiring' WHERE id=?").bind(1, active).run();
    Stmt(db,
         "INSERT INTO kek(id,node_id,kwk_provider,nonce,wrapped,kcv,state,created_us) VALUES(?,?,?,?,?,?,'active',?)")
        .bind(1, id)
        .bind(2, node_id)
        .bind(3, provider->name())
        .bind(4, nonce)
        .bind(5, wrapped)
        .bind(6, kcv)
        .bind(7, nvr::nowUs())
        .run();
    setMeta("kek_seq", std::to_string(n));
    if (first) setMeta("kwk_kdf", kdf);
    tx.commit();
    keks.insert_or_assign(id, kcrypto::AeadContext(KC_SUITE_ARIA256_GCM, kek.data()));
    active = id;
  }

  std::vector<uint8_t> wrapActive(std::string_view aad, std::span<const uint8_t> plain) {
    std::vector<uint8_t> out(kNonceLen + plain.size() + kTagLen);
    randomBytes(out.data(), kNonceLen);
    if (keks.at(active).seal(out.data(), bytesOf(aad).data(), aad.size(), plain.data(), plain.size(),
                             out.data() + kNonceLen, out.data() + kNonceLen + plain.size()) != KC_OK)
      fail(std::string("감싸기 실패 — ") + kc_last_error());
    return out;
  }

  std::optional<SecretBytes> unwrapWith(const std::string& kek_id, std::string_view aad,
                                        std::span<const uint8_t> sealed) {
    auto it = keks.find(kek_id);
    if (it == keks.end() || sealed.size() < kNonceLen + kTagLen) return std::nullopt;
    const size_t n = sealed.size() - kNonceLen - kTagLen;
    SecretBytes out(n);
    if (it->second.open(sealed.data(), bytesOf(aad).data(), aad.size(), sealed.data() + kNonceLen, n, out.data(),
                        sealed.data() + kNonceLen + n) != KC_OK)
      return std::nullopt;
    return out;
  }

  std::optional<DekRow> dekWhere(const std::string& where, const std::function<void(Stmt&)>& binder) {
    Stmt q(db, std::string("SELECT ") + kDekCols + " FROM dek WHERE " + where);
    binder(q);
    if (!q.step()) return std::nullopt;
    return readDek(q);
  }

  std::optional<SecretBytes> unwrapDek(const DekRow& r) {
    auto k = unwrapWith(r.kek_id, dekAad(r.scope, r.camera_id, r.day, r.ref, r.suite), r.wrapped);
    if (k && k->size() != kKeyLen) return std::nullopt;
    return k;
  }

  // rotateKek 3단계: 옛 KEK 를 가리키는 dek · node_keys 를 최대 n 행 다시 감싸 한 트랜잭션(FULL)으로 커밋한다. 한 행 수.
  int64_t rewrapBatch(const std::vector<std::string>& old, size_t n) {
    std::string in;
    for (const auto& id : old) in += (in.empty() ? "'" : ",'") + id + "'";
    Tx tx(db);
    // 고치는 열(kek_id)로 고르는 SELECT 를 도는 중에 UPDATE 하면 결과가 정의되지 않으므로 먼저 모은다.
    std::vector<DekRow> deks;
    {
      Stmt q(db, std::string("SELECT ") + kDekCols + " FROM dek WHERE kek_id IN (" + in + ") LIMIT " + std::to_string(n));
      while (q.step()) deks.push_back(readDek(q));
    }
    for (const auto& r : deks) {
      auto dek = unwrapDek(r);
      if (!dek) fail("KEK 교체: dek " + std::to_string(r.id) + " 를 풀 수 없다");
      Stmt(db, "UPDATE dek SET wrapped=?, kek_id=? WHERE id=?")
          .bind(1, wrapActive(dekAad(r.scope, r.camera_id, r.day, r.ref, r.suite), dek->span()))
          .bind(2, active)
          .bind(3, r.id)
          .run();
    }
    int64_t done = static_cast<int64_t>(deks.size());
    struct NodeRow {
      std::string name, aud, kek_id, state;
      int version;
      std::vector<uint8_t> wrapped;
    };
    std::vector<NodeRow> nodes;
    if (done < static_cast<int64_t>(n)) {
      Stmt q(db, "SELECT name,aud,version,kek_id,wrapped,state FROM node_keys WHERE kek_id IN (" + in + ") LIMIT " +
                     std::to_string(n - static_cast<size_t>(done)));
      while (q.step()) nodes.push_back(NodeRow{q.text(0), q.text(1), q.text(3), q.text(5), static_cast<int>(q.i64(2)), q.blob(4)});
    }
    for (auto& r : nodes) {
      if (r.state != "retired") {  // retired 는 감싼 값이 없다 — kek_id 만 옮긴다
        NodeKeyKind kind = NodeKeyKind::Audit;
        for (auto k : {NodeKeyKind::Audit, NodeKeyKind::Ticket, NodeKeyKind::Config, NodeKeyKind::ConfigMac})
          if (r.name == kindName(k)) kind = k;
        const auto aad = nodeKeyAad(kind, r.aud, r.version);
        auto key = unwrapWith(r.kek_id, aad, r.wrapped);
        if (!key) fail("KEK 교체: 노드 키 " + r.name + " v" + std::to_string(r.version) + " 를 풀 수 없다");
        r.wrapped = wrapActive(aad, key->span());
      }
      Stmt(db, "UPDATE node_keys SET wrapped=?, kek_id=? WHERE name=? AND aud=? AND version=?")
          .bind(1, r.wrapped)
          .bind(2, active)
          .bind(3, r.name)
          .bind(4, r.aud)
          .bind(5, int64_t{r.version})
          .run();
      ++done;
    }
    tx.commit();
    return done;
  }

  int64_t rowsUnder(const std::vector<std::string>& old) {
    int64_t n = 0;
    for (const auto& id : old) {
      for (const char* t : {"dek", "node_keys"}) {
        Stmt q(db, std::string("SELECT COUNT(*) FROM ") + t + " WHERE kek_id=?");
        q.bind(1, id);
        q.step();
        n += q.i64(0);
      }
    }
    return n;
  }

  bool escrowed(const std::string& id) {
    Stmt q(db, "SELECT escrowed_us FROM kek WHERE id=?");
    q.bind(1, id);
    return q.step() && !q.isNull(0);
  }

  void checkpoint() { exec(db, "PRAGMA wal_checkpoint(TRUNCATE)"); }

  std::optional<NodeKey> nodeKeyRow(NodeKeyKind kind, const std::string& aud, std::optional<int> version) {
    Stmt q(db, std::string("SELECT version,kek_id,wrapped,state,created_us FROM node_keys WHERE name=? AND aud=? AND ") +
                   (version ? "version=? AND state!='retired'" : "state='active'") + " ORDER BY version DESC LIMIT 1");
    q.bind(1, std::string_view(kindName(kind))).bind(2, aud);
    if (version) q.bind(3, int64_t{*version});
    if (!q.step()) return std::nullopt;
    NodeKey k;
    k.kind = kind;
    k.aud = aud;
    k.version = static_cast<int>(q.i64(0));
    k.state = q.text(3);
    k.created_us = q.i64(4);
    auto key = unwrapWith(q.text(1), nodeKeyAad(kind, aud, k.version), q.blob(2));
    if (!key || key->size() != kKeyLen)
      fail(std::string("노드 키 ") + kindName(kind) + " v" + std::to_string(k.version) + " 를 풀 수 없다");
    k.key = std::move(*key);
    return k;
  }

  NodeKey addNodeKey(NodeKeyKind kind, const std::string& aud, std::span<const uint8_t> value) {
    NodeKey k;
    k.kind = kind;
    k.aud = aud;
    k.state = "active";
    k.created_us = nvr::nowUs();
    k.key = value.empty() ? SecretBytes(kKeyLen) : SecretBytes(value.data(), value.size());
    if (value.empty()) randomBytes(k.key.data(), k.key.size());
    Tx tx(db);
    {
      Stmt q(db, "SELECT IFNULL(MAX(version),0) FROM node_keys WHERE name=? AND aud=?");
      q.bind(1, std::string_view(kindName(kind))).bind(2, aud);
      q.step();
      k.version = static_cast<int>(q.i64(0)) + 1;
    }
    Stmt(db, "UPDATE node_keys SET state='verify_only' WHERE name=? AND aud=? AND state='active'")
        .bind(1, std::string_view(kindName(kind)))
        .bind(2, aud)
        .run();
    Stmt(db, "INSERT INTO node_keys(name,aud,version,kek_id,wrapped,state,created_us) VALUES(?,?,?,?,?,'active',?)")
        .bind(1, std::string_view(kindName(kind)))
        .bind(2, aud)
        .bind(3, int64_t{k.version})
        .bind(4, active)
        .bind(5, wrapActive(nodeKeyAad(kind, aud, k.version), k.key.span()))
        .bind(6, k.created_us)
        .run();
    tx.commit();
    return k;
  }
};

// ---------------------------------------------------------------- KeyStore

KeyStore::KeyStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
KeyStore::~KeyStore() = default;

namespace {

void openKeysDb(sqlite3* db) {
  // FULL: 커밋이 돌아오면 그 DEK 는 전원이 나가도 남는다(R1.5 생성 규칙). secure_delete: 지운 키 바이트를 0 으로 덮는다(R2.6).
  exec(db, "PRAGMA journal_mode=WAL");
  exec(db, "PRAGMA synchronous=FULL");
  exec(db, "PRAGMA secure_delete=ON");
  exec(db, "PRAGMA foreign_keys=ON");
  exec(db, kSchema);
}

// 옛 어댑터: keys.db 없이 kek.bin 만 있으면(1판처럼 다른 노드의 kek.bin 을 복사해 KEK 를 나눠 쓰는 경우) 그 KEK 행과
// node_id 로 keys.db 를 시작한다. 패스프레이즈가 맞는지는 이어지는 loadKeks 가 KEK 를 풀며 본다.
void importKekFile(sqlite3* db, const fs::path& keys_dir, const fs::path& kek_bin) {
  const auto text = readFile(kek_bin);
  json j;
  try {
    j = json::parse(text.value_or(""));
  } catch (const json::exception&) {
    fail("kek.bin 을 읽을 수 없다");
  }
  if (j.value("v", 0) != 2) fail("1판 kek.bin(v1)은 들여올 수 없다 — 새 data 폴더로 시작한다");
  const std::string id = j.at("kek_id").get<std::string>();
  Tx tx(db);
  auto meta = [&](const char* k, const std::string& v) {
    Stmt(db, "INSERT OR REPLACE INTO meta(k,v) VALUES(?,?)").bind(1, std::string_view(k)).bind(2, v).run();
  };
  meta("schema_version", "1");
  meta("node_id", j.at("node_id").get<std::string>());
  meta("kek_seq", id.substr(id.rfind('-') + 1));
  meta("kwk_kdf", j.at("kdf").is_null() ? std::string() : j.at("kdf").dump());
  Stmt(db,
       "INSERT INTO kek(id,node_id,kwk_provider,nonce,wrapped,kcv,state,created_us) VALUES(?,?,?,?,?,?,'active',?)")
      .bind(1, id)
      .bind(2, j.at("node_id").get<std::string>())
      .bind(3, j.at("kwk_provider").get<std::string>())
      .bind(4, b64(j, "nonce"))
      .bind(5, b64(j, "wrapped"))
      .bind(6, b64(j, "kcv"))
      .bind(7, nvr::nowUs())
      .run();
  tx.commit();
  writeDurable(keys_dir / (id + ".bin"), *text);
}

}  // namespace

std::unique_ptr<KeyStore> KeyStore::open(const fs::path& data_dir, IKwkProvider& provider,
                                         const std::string& node_uuid) {
  const auto uuid = nvr::Uuid::parse(node_uuid);
  if (!uuid || uuid->isNil()) throw std::invalid_argument("keys: node_uuid 가 UUID 가 아니다");
  return openKeysDir(data_dir / "keys", provider, uuid->str(), false);
}

std::unique_ptr<KeyStore> KeyStore::openKeysDir(const fs::path& keys_dir, IKwkProvider& provider,
                                                const std::string& node_uuid, bool allow_test_passphrase,
                                                const fs::path& import_kek) {
#ifndef NVR_INSECURE_DEV
  if (!allow_test_passphrase && provider.name() == "test-passphrase")
    fail("test-passphrase 공급자는 NVR_INSECURE_DEV 빌드에서만 쓴다 — 시작을 거부한다");
#endif
  fs::create_directories(keys_dir);
  const fs::path db_path = keys_dir / "keys.db";
  const bool had_db = fs::exists(db_path);
  const bool import = !had_db && !import_kek.empty() && fs::exists(import_kek);
  if (!had_db && !import && hasKekFiles(keys_dir))
    fail("keys.db 가 없는데 kek-*.bin 이 있다 — 에스크로 + 키 백업으로 복원한다(restore)");

  auto impl = std::make_unique<Impl>();
  impl->keys_dir = keys_dir;
  impl->provider = &provider;
  impl->allow_test_passphrase = allow_test_passphrase;
  impl->db = openDb(db_path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
  openKeysDb(impl->db);
  if (import) importKekFile(impl->db, keys_dir, import_kek);

  if (auto stored = impl->meta("node_id")) {
    if (!node_uuid.empty() && *stored != node_uuid)
      fail("keys.db 의 node_id(" + *stored + ")가 이 노드(" + node_uuid + ")와 다르다");
    impl->node_id = *stored;
  } else {
    impl->node_id = node_uuid.empty() ? nvr::Uuid::generate().str() : node_uuid;
    Tx tx(impl->db);
    impl->setMeta("schema_version", "1");
    impl->setMeta("node_id", impl->node_id);
    impl->setMeta("kek_seq", "0");
    tx.commit();
  }

  impl->loadKeks();
  if (impl->active.empty()) {
    if (!impl->kekRows("1").empty()) fail("활성 KEK 가 없다(keys.db 가 손상되었다)");
    impl->newKek(true);
  }
  return std::unique_ptr<KeyStore>(new KeyStore(std::move(impl)));
}

std::unique_ptr<KeyStore> KeyStore::openOrCreate(const fs::path& kek_bin, std::string_view passphrase,
                                                 uint32_t iterations) {
  const fs::path dir = kek_bin.has_parent_path() ? kek_bin.parent_path() : fs::path(".");
  auto provider = detail::makePassphraseKwkProvider(std::string(passphrase), iterations);
  auto ks = openKeysDir(dir, *provider, {}, true, kek_bin);
  ks->impl_->owned_provider = std::move(provider);
  // kek.bin 은 활성 kek-<id>.bin 과 같은 내용으로 둔다 — 그 파일이 있는지 보는 nvr-export · 복사하는 시험이 그대로 돈다.
  const auto active = readFile(ks->impl_->kekFile(ks->impl_->active));
  if (active && readFile(kek_bin) != active) writeDurable(kek_bin, *active);
  return ks;
}

std::unique_ptr<KeyStore> KeyStore::restore(const fs::path& data_dir, IKwkProvider& provider,
                                            const fs::path& escrow_file, std::string_view recovery_passphrase,
                                            const fs::path& backup_file) {
#ifndef NVR_INSECURE_DEV
  if (provider.name() == "test-passphrase") fail("test-passphrase 공급자는 NVR_INSECURE_DEV 빌드에서만 쓴다");
#endif
  const fs::path keys_dir = data_dir / "keys";
  if (fs::exists(keys_dir / "keys.db")) fail("복원할 곳에 이미 keys.db 가 있다: " + u8(keys_dir));

  // 1. 에스크로 → KEK(KCV 대조)
  json e;
  try {
    e = json::parse(readFile(escrow_file).value_or(""));
  } catch (const json::exception&) {
    fail("에스크로 파일을 읽을 수 없다");
  }
  if (e.value("v", 0) != 2 || e.at("kdf").at("alg").get<std::string>() != "pbkdf2-sha256")
    fail("지원하지 않는 에스크로 형식");
  const std::string node_id = e.at("node_id").get<std::string>(), kek_id = e.at("kek_id").get<std::string>();
  const auto kcv = b64(e, "kcv");
  SecretBytes kek;
  {
    const auto ewk = pbkdf2(recovery_passphrase, b64(e.at("kdf"), "salt"), e.at("kdf").at("iter").get<uint32_t>());
    auto k = openRaw(ewk, escrowAad(node_id, kek_id), b64(e, "nonce"), b64(e, "wrapped"));
    if (!k) fail("복구 패스프레이즈가 틀렸거나 에스크로 파일이 손상되었다");
    kek = std::move(*k);
  }
  if (!sameBytes(kcvOf(kek), kcv)) fail("에스크로 KEK 의 KCV 가 맞지 않는다");

  // 2. 키 백업 → keys.db(임시 이름에서 고친 뒤 이름을 바꾼다)
  fs::create_directories(keys_dir);
  const fs::path tmp = keys_dir / "keys.db.restore";
  fs::remove(tmp);
  {
    sqlite3* src = openDb(backup_file, SQLITE_OPEN_READONLY);
    try {
      backupDb(src, tmp);
    } catch (...) {
      sqlite3_close_v2(src);
      throw;
    }
    sqlite3_close_v2(src);
  }
  {
    Impl t;  // 임시 연결(키 컨텍스트 없음)
    t.db = openDb(tmp, SQLITE_OPEN_READWRITE);
    t.keys_dir = keys_dir;
    t.node_id = node_id;
    if (t.meta("node_id") != node_id) fail("키 백업과 에스크로의 node_id 가 다르다");
    const auto rows = t.kekRows("1");
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const KekRow& r) { return r.id == kek_id; });
    if (it == rows.end() || !sameBytes(it->kcv, kcv)) fail("키 백업에 에스크로의 KEK(" + kek_id + ") 가 없다");
    for (const auto& r : rows)
      if (r.id != kek_id && r.state != "retired") fail("키 백업에 다른 KEK(" + r.id + ") 가 살아 있다 — 그 에스크로가 필요하다");
    for (const char* tbl : {"dek", "node_keys"}) {
      Stmt q(t.db, std::string("SELECT COUNT(*) FROM ") + tbl + " WHERE kek_id!=?");
      q.bind(1, kek_id);
      q.step();
      if (q.i64(0) != 0) fail(std::string("키 백업의 ") + tbl + " 에 다른 KEK 로 감싼 행이 있다");
    }
    // 3. 새 KWK 공급자로 다시 감싸 kek-<id>.bin
    std::string kdf;
    const auto kwk = provider.create(KwkScope{keys_dir, node_id}, kdf);
    const auto nonce = randomVec(kNonceLen);
    const auto wrapped = sealRaw(kwk, kekAad(node_id, kek_id), nonce, kek.span());
    Tx tx(t.db);
    Stmt(t.db, "UPDATE kek SET nonce=?, wrapped=?, kwk_provider=?, state='active' WHERE id=?")
        .bind(1, nonce)
        .bind(2, wrapped)
        .bind(3, provider.name())
        .bind(4, kek_id)
        .run();
    t.setMeta("kwk_kdf", kdf);
    tx.commit();
    writeDurable(keys_dir / (kek_id + ".bin"), kekFileJson(kek_id, node_id, provider.name(), nonce, wrapped, kcv, kdf));
  }
  fs::rename(tmp, keys_dir / "keys.db");
  return openKeysDir(keys_dir, provider, node_id, false);
}

const std::string& KeyStore::nodeId() const { return impl_->node_id; }

std::string KeyStore::kekId() const {
  std::lock_guard lk(impl_->mu);
  return impl_->active;
}

const fs::path& KeyStore::keysDir() const { return impl_->keys_dir; }

std::vector<uint8_t> KeyStore::wrap(std::string_view aad, std::span<const uint8_t> plain) {
  std::lock_guard lk(impl_->mu);
  return impl_->wrapActive(aad, plain);
}

std::optional<std::vector<uint8_t>> KeyStore::unwrap(std::string_view aad, std::span<const uint8_t> sealed) {
  std::lock_guard lk(impl_->mu);
  std::vector<std::string> ids{impl_->active};
  for (const auto& [id, ctx] : impl_->keks)
    if (id != impl_->active) ids.push_back(id);
  for (const auto& id : ids)
    if (auto k = impl_->unwrapWith(id, aad, sealed)) return std::vector<uint8_t>(k->data(), k->data() + k->size());
  return std::nullopt;
}

NodeKey KeyStore::nodeKey(NodeKeyKind kind, const std::string& aud) {
  checkAud(kind, aud);
  std::lock_guard lk(impl_->mu);
  if (auto k = impl_->nodeKeyRow(kind, aud, std::nullopt)) return std::move(*k);
  return impl_->addNodeKey(kind, aud, {});
}

std::optional<NodeKey> KeyStore::nodeKey(NodeKeyKind kind, const std::string& aud, int version) {
  checkAud(kind, aud);
  std::lock_guard lk(impl_->mu);
  return impl_->nodeKeyRow(kind, aud, version);
}

NodeKey KeyStore::addNodeKeyVersion(NodeKeyKind kind, const std::string& aud, std::span<const uint8_t> value) {
  checkAud(kind, aud);
  if (!value.empty() && value.size() != kKeyLen) throw std::invalid_argument("keys: 노드 키는 32바이트");
  std::lock_guard lk(impl_->mu);
  return impl_->addNodeKey(kind, aud, value);
}

void KeyStore::retireNodeKey(NodeKeyKind kind, const std::string& aud, int version) {
  checkAud(kind, aud);
  std::lock_guard lk(impl_->mu);
  // 감싼 값까지 지운다(secure_delete) — retired 버전은 다시 쓸 수 없다.
  Stmt(impl_->db, "UPDATE node_keys SET state='retired', wrapped=x'' WHERE name=? AND aud=? AND version=?")
      .bind(1, std::string_view(kindName(kind)))
      .bind(2, aud)
      .bind(3, int64_t{version})
      .run();
}

void KeyStore::setExternalRewrap(std::function<void(KeyStore&)> rewrap) {
  std::lock_guard rk(impl_->rotate_mu);
  impl_->external_rewrap = std::move(rewrap);
}

KekRotation KeyStore::rotateKek(const std::function<void(const KekRotation&)>& progress, size_t batch_rows) {
  if (batch_rows == 0) batch_rows = 1;
  std::lock_guard rk(impl_->rotate_mu);
  std::unique_lock lk(impl_->mu);
  auto& I = *impl_;
  // 잠금 밖에서 부른다 — 서버의 콜백은 감사(nvr.db)를 쓰고, nvr.db 트랜잭션을 쥔 스레드는 nodeKey 로 이 잠금을 기다린다.
  auto report = [&](const KekRotation& s) {
    if (!progress) return;
    lk.unlock();
    progress(s);
    lk.lock();
  };
  auto old = I.kekIds("retiring");
  if (old.empty()) {
    old.push_back(I.active);
    I.newKek(false);  // 1 · 2단계 — 이 뒤로는 다시 시작해도 3단계부터 잇는다
  }
  KekRotation st;
  st.state = "rewrapping";
  st.kek_id = I.active;
  for (const auto& id : old) st.old_kek_id += (st.old_kek_id.empty() ? "" : ",") + id;
  st.total_rows = I.rowsUnder(old);
  report(st);
  while (const int64_t n = I.rewrapBatch(old, batch_rows)) {  // 3단계
    st.done_rows += n;
    report(st);
  }
  if (I.external_rewrap) {  // 3단계(keys.db 밖) — 훅이 wrap · unwrap 으로 잠금을 다시 잡으므로 놓고 부른다
    lk.unlock();
    I.external_rewrap(*this);
    lk.lock();
  }
  if (!I.escrowed(I.active)) {  // 5단계
    st.state = "escrow_required";
    report(st);
    return st;
  }
  {  // 4단계 — 옛 KEK 의 감싼 값도 지운다(retired 행은 이력만 남긴다)
    Tx tx(I.db);
    for (const auto& id : old)
      Stmt(I.db, "UPDATE kek SET state='retired', retired_us=?, nonce=x'', wrapped=x'' WHERE id=?")
          .bind(1, nvr::nowUs())
          .bind(2, id)
          .run();
    tx.commit();
  }
  for (const auto& id : old) {
    shredFile(I.kekFile(id));
    I.keks.erase(id);
  }
  I.checkpoint();
  st.state = "done";
  report(st);
  return st;
}

KekRotation KeyStore::kekRotation() {
  std::lock_guard lk(impl_->mu);
  auto& I = *impl_;
  KekRotation st;
  st.kek_id = I.active;
  const auto old = I.kekIds("retiring");
  if (old.empty()) return st;
  for (const auto& id : old) st.old_kek_id += (st.old_kek_id.empty() ? "" : ",") + id;
  st.total_rows = I.rowsUnder(old);  // 시작 때의 전체 수는 남기지 않으므로 남은 행만 안다
  st.state = st.total_rows == 0 && !I.escrowed(I.active) ? "escrow_required" : "rewrapping";
  return st;
}

void KeyStore::rotateKwk(IKwkProvider& next) {
  std::lock_guard rk(impl_->rotate_mu);
  std::lock_guard lk(impl_->mu);
  auto& I = *impl_;
#ifndef NVR_INSECURE_DEV
  if (!I.allow_test_passphrase && next.name() == "test-passphrase")
    fail("test-passphrase 공급자는 NVR_INSECURE_DEV 빌드에서만 쓴다");
#endif
  std::vector<std::pair<KekRow, SecretBytes>> live;
  {
    std::map<std::string, SecretBytes> kwks;
    for (auto& row : I.kekRows("state IN ('active','retiring')")) {
      auto kek = I.unwrapKek(row, kwks);
      live.emplace_back(std::move(row), std::move(kek));
    }
  }
  // 새 kek-*.bin 을 먼저 쓰고 keys.db 를 한 트랜잭션으로 고친다 — 그 사이에 끊겨도 파일 쪽으로 풀린다(unwrapKek).
  std::string kdf;
  const auto kwk = next.create(KwkScope{I.keys_dir, I.node_id}, kdf);
  std::vector<std::pair<std::vector<uint8_t>, std::vector<uint8_t>>> sealed;
  for (const auto& [row, kek] : live) {
    auto nonce = randomVec(kNonceLen);
    auto wrapped = sealRaw(kwk, kekAad(I.node_id, row.id), nonce, kek.span());
    writeDurable(I.kekFile(row.id), kekFileJson(row.id, I.node_id, next.name(), nonce, wrapped, row.kcv, kdf));
    sealed.emplace_back(std::move(nonce), std::move(wrapped));
  }
  Tx tx(I.db);
  for (size_t i = 0; i < live.size(); ++i)
    Stmt(I.db, "UPDATE kek SET nonce=?, wrapped=?, kwk_provider=? WHERE id=?")
        .bind(1, sealed[i].first)
        .bind(2, sealed[i].second)
        .bind(3, next.name())
        .bind(4, live[i].first.id)
        .run();
  I.setMeta("kwk_kdf", kdf);
  tx.commit();
  I.checkpoint();
  if (next.name() != I.provider->name()) I.provider->destroy(I.scope());
  I.provider = &next;
}

fs::path KeyStore::exportEscrow(const fs::path& out, std::string_view recovery_passphrase, uint32_t iterations) {
  if (charCount(recovery_passphrase) < 20) throw std::invalid_argument("keys: 복구 패스프레이즈는 20자 이상");
  std::lock_guard lk(impl_->mu);
  auto& I = *impl_;
  const auto rows = I.kekRows(("id='" + I.active + "'").c_str());
  if (rows.empty()) fail("활성 KEK 행이 없다");
  std::map<std::string, SecretBytes> kwks;
  const auto kek = I.unwrapKek(rows[0], kwks);
  const auto salt = randomVec(16), nonce = randomVec(kNonceLen);
  const auto wrapped = sealRaw(pbkdf2(recovery_passphrase, salt, iterations), escrowAad(I.node_id, I.active), nonce,
                               kek.span());
  const json j{{"v", 2},
               {"node_id", I.node_id},
               {"kek_id", I.active},
               {"kcv", nvr::base64Encode(rows[0].kcv)},
               {"kdf", {{"alg", "pbkdf2-sha256"}, {"iter", iterations}, {"salt", nvr::base64Encode(salt)}}},
               {"nonce", nvr::base64Encode(nonce)},
               {"wrapped", nvr::base64Encode(wrapped)}};
  const fs::path path = fs::is_directory(out) ? out / (I.active + ".escrow") : out;
  writeDurable(path, j.dump());
  Stmt(I.db, "UPDATE kek SET escrowed_us=? WHERE id=?").bind(1, nvr::nowUs()).bind(2, I.active).run();
  return path;
}

KeyBackup KeyStore::backup(int retention_days, const fs::path& dir) {
  std::lock_guard lk(impl_->mu);
  auto& I = *impl_;
  const fs::path d = dir.empty() ? I.keys_dir / "backup" : dir;
  fs::create_directories(d);
  KeyBackup b;
  b.created_us = nvr::nowUs();
  b.expires_us = b.created_us + std::clamp(retention_days, 0, kMaxBackupDays) * kDayUs;
  b.path = d / ("keys-" + I.node_id + "-" + stamp(b.created_us) + ".nkb");
  if (fs::exists(b.path)) fail("같은 시각의 키 백업이 이미 있다: " + u8(b.path));
  fs::path tmp = b.path;
  tmp += ".tmp";
  fs::remove(tmp);
  backupDb(I.db, tmp);
  fs::rename(tmp, b.path);
  return b;
}

size_t KeyStore::pruneBackups(int retention_days, int64_t now_us, const fs::path& dir) {
  const fs::path d = dir.empty() ? impl_->keys_dir / "backup" : dir;
  const int64_t keep = std::clamp(retention_days, 0, kMaxBackupDays) * kDayUs;
  size_t n = 0;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(d, ec)) {
    const auto name = u8(e.path().filename());
    if (!name.starts_with("keys-") || !name.ends_with(".nkb") || name.size() < 20) continue;
    const auto t = stampUs(std::string_view(name).substr(name.size() - 4 - 15, 15));
    if (t && *t + keep < now_us && fs::remove(e.path(), ec)) ++n;
  }
  return n;
}

std::vector<KeyBackup> KeyStore::backups(int retention_days, const fs::path& dir) {
  const fs::path d = dir.empty() ? impl_->keys_dir / "backup" : dir;
  const int64_t keep = std::clamp(retention_days, 0, kMaxBackupDays) * kDayUs;
  std::vector<KeyBackup> out;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(d, ec)) {
    const auto name = u8(e.path().filename());
    if (!name.starts_with("keys-") || !name.ends_with(".nkb") || name.size() < 20) continue;
    if (const auto t = stampUs(std::string_view(name).substr(name.size() - 4 - 15, 15)))
      out.push_back(KeyBackup{e.path(), *t, *t + keep});
  }
  std::sort(out.begin(), out.end(), [](const KeyBackup& a, const KeyBackup& b) { return a.created_us < b.created_us; });
  return out;
}

KeyStoreStatus KeyStore::status() {
  std::lock_guard lk(impl_->mu);
  auto& I = *impl_;
  KeyStoreStatus st;
  st.kwk_provider = I.provider->name();
  Stmt q(I.db, "SELECT id,state,created_us,escrowed_us FROM kek ORDER BY created_us");
  while (q.step()) {
    KeyStoreStatus::Kek k{q.text(0), q.text(1), q.i64(2), std::nullopt};
    if (!q.isNull(3)) k.escrowed_us = q.i64(3);
    st.keks.push_back(std::move(k));
  }
  Stmt a(I.db, "SELECT COUNT(*) FROM dek");
  a.step();
  st.dek_active = a.i64(0);
  Stmt s(I.db, "SELECT COUNT(*) FROM dek_shredded");
  s.step();
  st.dek_shredded = s.i64(0);
  return st;
}

// ---------------------------------------------------------------- KeyRing

KeyRing::KeyRing(KeyStore& store, KeyRingOptions opts) : store_(store), opts_(opts) {
  if (opts_.capacity == 0) opts_.capacity = 1;
  slab_ = SecretBytes(opts_.capacity * kKeyLen);
  for (size_t i = opts_.capacity; i-- > 0;) free_slots_.push_back(i);
}

KeyRing::~KeyRing() = default;  // slab_ 은 소멸 때 제로화된다

KeyRing::DataKey KeyRing::copyOut(Entry& e) {
  e.used = std::chrono::steady_clock::now();
  lru_.splice(lru_.begin(), lru_, e.lru);
  const uint8_t* key = slab_.data() + e.slot * kKeyLen;
  DataKey k;
  k.key_id = e.key_id;
  k.suite = e.suite;
  std::tie(k.scope, k.camera_id, k.day, k.ref) = e.name;
  k.dek = SecretBytes(key, kKeyLen);
  if (legacy_index_) {
    auto& a = legacy_aead_[e.key_id];
    if (!a) a = std::make_shared<kcrypto::AeadContext>(static_cast<kc_suite>(e.suite), key);
    k.aead = a;
  }
  return k;
}

KeyRing::Entry& KeyRing::cache(int64_t key_id, uint16_t suite, Name name, std::span<const uint8_t> dek) {
  if (free_slots_.empty()) evict(lru_.back());
  Entry e;
  e.key_id = key_id;
  e.suite = suite;
  e.name = name;
  e.slot = free_slots_.back();
  free_slots_.pop_back();
  std::memcpy(slab_.data() + e.slot * kKeyLen, dek.data(), kKeyLen);
  e.used = std::chrono::steady_clock::now();
  lru_.push_front(key_id);
  e.lru = lru_.begin();
  by_name_[name] = key_id;
  return by_id_.insert_or_assign(key_id, std::move(e)).first->second;
}

void KeyRing::evict(int64_t key_id) {
  auto it = by_id_.find(key_id);
  if (it == by_id_.end()) return;
  kc_secure_zero(slab_.data() + it->second.slot * kKeyLen, kKeyLen);
  free_slots_.push_back(it->second.slot);
  lru_.erase(it->second.lru);
  by_name_.erase(it->second.name);
  by_id_.erase(it);
}

void KeyRing::expireIdleLocked() {
  const auto now = std::chrono::steady_clock::now();
  while (!lru_.empty() && now - by_id_.at(lru_.back()).used >= opts_.idle) evict(lru_.back());
}

void KeyRing::expireIdle() {
  std::lock_guard lk(mu_);
  expireIdleLocked();
}

size_t KeyRing::cachedCount() {
  std::lock_guard lk(mu_);
  return by_id_.size();
}

void KeyRing::clear() {
  std::lock_guard lk(mu_);
  while (!lru_.empty()) evict(lru_.back());
  legacy_aead_.clear();
}

KeyRing::DataKey KeyRing::getOrCreate(DekScope scope, const std::string& camera_id, const std::string& day,
                                      uint16_t suite, const std::string& ref) {
  validateName(camera_id, day, ref, scope);
  std::lock_guard lk(mu_);
  expireIdleLocked();
  const Name name{scope, camera_id, day, ref};
  std::optional<DataKey> out;
  if (auto it = by_name_.find(name); it != by_name_.end()) {
    out = copyOut(by_id_.at(it->second));
  } else {
    auto& I = *store_.impl_;
    std::lock_guard sl(I.mu);
    auto row = I.dekWhere("scope=? AND camera_id=? AND day=? AND ref=?", [&](Stmt& q) {
      q.bind(1, std::string_view(scopeName(scope))).bind(2, camera_id).bind(3, day).bind(4, ref);
    });
    if (row) {
      auto dek = I.unwrapDek(*row);
      if (!dek) fail("DEK " + std::to_string(row->id) + " 를 풀 수 없다(KEK 가 다르거나 행이 손상되었다)");
      out = copyOut(cache(row->id, row->suite, name, dek->span()));
    } else {
      if (suite != KC_SUITE_ARIA256_GCM && suite != KC_SUITE_LEA256_GCM)
        throw std::invalid_argument("keys: suite 는 1(ARIA256-GCM) 또는 2(LEA256-GCM)");
      SecretBytes dek(kKeyLen);
      randomBytes(dek.data(), dek.size());
      const auto wrapped = I.wrapActive(dekAad(scope, camera_id, day, ref, suite), dek.span());
      int64_t id = 0;
      {
        Tx tx(I.db);
        Stmt(I.db, "INSERT INTO dek(scope,camera_id,day,ref,suite,kek_id,wrapped,created_us) VALUES(?,?,?,?,?,?,?,?)")
            .bind(1, std::string_view(scopeName(scope)))
            .bind(2, camera_id)
            .bind(3, day)
            .bind(4, ref)
            .bind(5, int64_t{suite})
            .bind(6, I.active)
            .bind(7, wrapped)
            .bind(8, nvr::nowUs())
            .run();
        id = sqlite3_last_insert_rowid(I.db);
        tx.commit();  // synchronous=FULL — 돌아오면 디스크에 있다
      }
      out = copyOut(cache(id, suite, name, dek.span()));
    }
  }
  if (legacy_index_) mirrorLegacy(*out);
  return std::move(*out);
}

std::optional<KeyRing::DataKey> KeyRing::byId(int64_t key_id) {
  std::lock_guard lk(mu_);
  expireIdleLocked();
  if (auto it = by_id_.find(key_id); it != by_id_.end()) return copyOut(it->second);
  auto& I = *store_.impl_;
  std::lock_guard sl(I.mu);
  auto row = I.dekWhere("id=?", [&](Stmt& q) { q.bind(1, key_id); });
  if (!row) return std::nullopt;
  auto dek = I.unwrapDek(*row);
  if (!dek) return std::nullopt;
  return copyOut(cache(row->id, row->suite, Name{row->scope, row->camera_id, row->day, row->ref}, dek->span()));
}

std::optional<int64_t> KeyRing::shred(DekScope scope, const std::string& camera_id, const std::string& day,
                                      const std::string& ref, ShredReason reason) {
  std::lock_guard lk(mu_);
  auto& I = *store_.impl_;
  std::optional<int64_t> id;
  {
    std::lock_guard sl(I.mu);
    Tx tx(I.db);
    auto row = I.dekWhere("scope=? AND camera_id=? AND day=? AND ref=?", [&](Stmt& q) {
      q.bind(1, std::string_view(scopeName(scope))).bind(2, camera_id).bind(3, day).bind(4, ref);
    });
    if (row) {
      Stmt(I.db,
           "INSERT OR REPLACE INTO dek_shredded(id,scope,camera_id,day,ref,shredded_us,reason) VALUES(?,?,?,?,?,?,?)")
          .bind(1, row->id)
          .bind(2, std::string_view(scopeName(scope)))
          .bind(3, camera_id)
          .bind(4, day)
          .bind(5, ref)
          .bind(6, nvr::nowUs())
          .bind(7, std::string_view(reasonName(reason)))
          .run();
      Stmt(I.db, "DELETE FROM dek WHERE id=?").bind(1, row->id).run();
      tx.commit();
      // WAL 에 남은 옛 페이지(감싼 DEK)까지 지운다 — TRUNCATE 는 체크포인트 뒤 -wal 을 0 바이트로 만든다.
      I.checkpoint();
      id = row->id;
    }
  }
  if (auto it = by_name_.find(Name{scope, camera_id, day, ref}); it != by_name_.end()) {
    legacy_aead_.erase(it->second);
    evict(it->second);
  }
  if (id) {
    legacy_aead_.erase(*id);
    if (legacy_index_) unmirrorLegacy(*id);
  }
  return id;
}

std::filesystem::path recFilePath(const std::filesystem::path& volume, const std::string& camera_id,
                                  const std::string& day, uint64_t file_id) {
  char name[32];
  std::snprintf(name, sizeof name, "%016llx.nvb", static_cast<unsigned long long>(file_id));
  return volume / "rec" / camera_id / day / name;
}

}  // namespace nvr::store
