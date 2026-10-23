#include "nvrstore/keys.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/time.h"

namespace nvr::store {

namespace {

constexpr char kKekAad[] = "nvr-kek";

// 스코프를 나갈 때(예외 포함) 키 사본을 지운다.
struct ZeroOnExit {
  void* p;
  size_t n;
  ~ZeroOnExit() { kc_secure_zero(p, n); }
};

void randomBytes(uint8_t* out, size_t n) {
  if (kc_random(out, n) != KC_OK) throw std::runtime_error(std::string("keys: kc_random 실패 — ") + kc_last_error());
}

std::string kekIdOf(const uint8_t kek[32]) {
  uint8_t h[32];
  if (kc_sha256(kek, 32, h) != KC_OK) throw std::runtime_error("keys: kc_sha256 실패");
  return nvr::hexEncode(std::span<const uint8_t>(h, 8));
}

void deriveKwk(std::string_view pass, const std::vector<uint8_t>& salt, uint32_t iter, uint8_t kwk[32]) {
  if (kc_pbkdf2_sha256(reinterpret_cast<const uint8_t*>(pass.data()), pass.size(), salt.data(), salt.size(), iter, kwk,
                       32) != KC_OK)
    throw std::runtime_error("keys: PBKDF2 실패");
}

std::vector<uint8_t> b64(const nlohmann::json& j, const char* key, size_t want) {
  auto v = nvr::base64Decode(j.at(key).get<std::string>());
  if (!v || v->size() != want) throw std::runtime_error(std::string("keys: kek.bin 의 ") + key + " 이 잘못되었다");
  return *v;
}

std::string dekAad(const std::string& camera_id, const std::string& day) {
  return "nvr-dek|" + camera_id + "|" + day;
}

}  // namespace

// ---------------------------------------------------------------- KeyStore

KeyStore::KeyStore(const uint8_t kek[32], std::string kek_id) : kek_(KC_SUITE_ARIA256_GCM, kek), kek_id_(std::move(kek_id)) {}

std::unique_ptr<KeyStore> KeyStore::openOrCreate(const std::filesystem::path& kek_bin, std::string_view passphrase,
                                                 uint32_t iterations) {
  uint8_t kek[32], kwk[32];
  ZeroOnExit z1{kek, sizeof kek}, z2{kwk, sizeof kwk};
  const auto* aad = reinterpret_cast<const uint8_t*>(kKekAad);
  const size_t aadn = sizeof kKekAad - 1;

  if (std::filesystem::exists(kek_bin)) {
    nlohmann::json j;
    try {
      std::ifstream in(kek_bin, std::ios::binary);
      j = nlohmann::json::parse(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      if (j.at("v").get<int>() != 1 || j.at("kdf").get<std::string>() != "pbkdf2-sha256")
        throw std::runtime_error("keys: 지원하지 않는 kek.bin 형식");
    } catch (const nlohmann::json::exception&) {
      throw std::runtime_error("keys: kek.bin 을 읽을 수 없다");
    }
    const auto salt = b64(j, "salt", 16);
    const auto nonce = b64(j, "nonce", 12);
    const auto wrapped = b64(j, "wrapped", 48);
    deriveKwk(passphrase, salt, j.at("iter").get<uint32_t>(), kwk);
    if (kc_aead_decrypt(KC_SUITE_ARIA256_GCM, kwk, nonce.data(), aad, aadn, wrapped.data(), 32, kek,
                        wrapped.data() + 32) != KC_OK)
      throw std::runtime_error("keys: 패스프레이즈가 틀렸거나 kek.bin 이 손상되었다");
    std::string id = kekIdOf(kek);
    if (id != j.value("kek_id", std::string())) throw std::runtime_error("keys: kek_id 가 맞지 않는다");
    return std::unique_ptr<KeyStore>(new KeyStore(kek, std::move(id)));
  }

  std::vector<uint8_t> salt(16), nonce(12), wrapped(48);
  randomBytes(kek, sizeof kek);
  randomBytes(salt.data(), salt.size());
  randomBytes(nonce.data(), nonce.size());
  deriveKwk(passphrase, salt, iterations, kwk);
  if (kc_aead_encrypt(KC_SUITE_ARIA256_GCM, kwk, nonce.data(), aad, aadn, kek, 32, wrapped.data(),
                      wrapped.data() + 32) != KC_OK)
    throw std::runtime_error("keys: KEK 감싸기 실패");
  std::string id = kekIdOf(kek);
  const nlohmann::json j{{"v", 1},
                         {"kdf", "pbkdf2-sha256"},
                         {"iter", iterations},
                         {"salt", nvr::base64Encode(salt)},
                         {"nonce", nvr::base64Encode(nonce)},
                         {"wrapped", nvr::base64Encode(wrapped)},
                         {"kek_id", id}};
  if (kek_bin.has_parent_path()) std::filesystem::create_directories(kek_bin.parent_path());
  // 다 쓴 뒤에 이름을 바꿔, 중간에 끊겨도 반쯤 쓴 kek.bin 이 남지 않게 한다.
  auto tmp = kek_bin;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump();
    if (!out.flush()) throw std::runtime_error("keys: kek.bin 쓰기 실패");
  }
  std::filesystem::rename(tmp, kek_bin);
  return std::unique_ptr<KeyStore>(new KeyStore(kek, std::move(id)));
}

std::vector<uint8_t> KeyStore::wrap(std::string_view aad, std::span<const uint8_t> plain) {
  std::vector<uint8_t> out(12 + plain.size() + 16);
  randomBytes(out.data(), 12);
  if (kek_.seal(out.data(), reinterpret_cast<const uint8_t*>(aad.data()), aad.size(), plain.data(), plain.size(),
                out.data() + 12, out.data() + 12 + plain.size()) != KC_OK)
    throw std::runtime_error("keys: 감싸기 실패");
  return out;
}

std::optional<std::vector<uint8_t>> KeyStore::unwrap(std::string_view aad, std::span<const uint8_t> sealed) {
  if (sealed.size() < 12 + 16) return std::nullopt;
  const size_t n = sealed.size() - 12 - 16;
  std::vector<uint8_t> out(n);
  if (kek_.open(sealed.data(), reinterpret_cast<const uint8_t*>(aad.data()), aad.size(), sealed.data() + 12, n,
                out.data(), sealed.data() + 12 + n) != KC_OK)
    return std::nullopt;
  return out;
}

// ---------------------------------------------------------------- KeyRing

std::optional<KeyRing::DataKey> KeyRing::load(const KeyRow& row) {
  auto plain = store_.unwrap(dekAad(row.camera_id, row.day), row.wrapped);
  if (!plain) return std::nullopt;
  ZeroOnExit z{plain->data(), plain->size()};
  if (plain->size() != 32) return std::nullopt;
  DataKey k{row.id, static_cast<uint16_t>(row.suite),
            std::make_shared<kcrypto::AeadContext>(static_cast<kc_suite>(row.suite), plain->data())};
  by_id_[row.id] = k;
  by_day_[{row.camera_id, row.day}] = row.id;
  return k;
}

KeyRing::DataKey KeyRing::getOrCreate(const std::string& camera_id, const std::string& day, uint16_t suite) {
  std::lock_guard lk(mu_);
  if (auto it = by_day_.find({camera_id, day}); it != by_day_.end()) return by_id_.at(it->second);
  if (auto row = index_.keyFor(camera_id, day)) {
    auto k = load(*row);
    if (!k) throw std::runtime_error("keys: DEK 를 풀 수 없다(KEK 가 다르다?)");
    return *k;
  }
  if (suite != KC_SUITE_ARIA256_GCM && suite != KC_SUITE_LEA256_GCM)
    throw std::invalid_argument("keys: suite 는 1(ARIA256-GCM) 또는 2(LEA256-GCM)");
  uint8_t dek[32];
  ZeroOnExit z{dek, sizeof dek};
  randomBytes(dek, sizeof dek);
  KeyRow row{0, camera_id, day, suite, store_.wrap(dekAad(camera_id, day), dek), store_.kekId(), nvr::nowUs()};
  // AeadContext 를 먼저 만들어 실패하면 행을 남기지 않는다.
  auto aead = std::make_shared<kcrypto::AeadContext>(static_cast<kc_suite>(suite), dek);
  row.id = index_.insertKey(row);
  DataKey k{row.id, suite, std::move(aead)};
  by_id_[row.id] = k;
  by_day_[{camera_id, day}] = row.id;
  return k;
}

std::optional<KeyRing::DataKey> KeyRing::byId(int64_t key_id) {
  std::lock_guard lk(mu_);
  if (auto it = by_id_.find(key_id); it != by_id_.end()) return it->second;
  auto row = index_.keyById(key_id);
  if (!row) return std::nullopt;
  return load(*row);
}

void KeyRing::shred(const std::string& camera_id, const std::string& day) {
  std::lock_guard lk(mu_);
  if (auto row = index_.keyFor(camera_id, day)) {
    index_.deleteKey(row->id);
    by_id_.erase(row->id);
  }
  if (auto it = by_day_.find({camera_id, day}); it != by_day_.end()) {
    by_id_.erase(it->second);
    by_day_.erase(it);
  }
}

std::filesystem::path recFilePath(const std::filesystem::path& volume, const std::string& camera_id,
                                  const std::string& day, uint64_t file_id) {
  char name[32];
  std::snprintf(name, sizeof name, "%016llx.nvb", static_cast<unsigned long long>(file_id));
  return volume / "rec" / camera_id / day / name;
}

}  // namespace nvr::store
