// 옛 API 어댑터(c38 이 지운다): 옛 KeyRing(RecIndex&, KeyStore&) · 3인자 getOrCreate · 2인자 shred, 그리고
// 패스프레이즈 KWK 공급자(옛 openOrCreate · 시험 모드 test-passphrase 가 같이 쓴다). openOrCreate 자체는 keys.db
// 내부를 만지므로 keys.cpp 에 있다.
#include <sqlite3.h>

#include <stdexcept>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrstore/keys.h"

namespace nvr::store {

namespace {

class PassphraseKwkProvider : public IKwkProvider {
 public:
  PassphraseKwkProvider(std::string passphrase, uint32_t iterations)
      : pass_(reinterpret_cast<const uint8_t*>(passphrase.data()), passphrase.size()), iterations_(iterations) {
    kc_secure_zero(passphrase.data(), passphrase.size());
  }

  std::string name() const override { return "test-passphrase"; }

  kcrypto::SecretBytes create(const KwkScope&, std::string& kdf) override {
    std::vector<uint8_t> salt(16);
    if (kc_random(salt.data(), salt.size()) != KC_OK) throw std::runtime_error("keys: kc_random 실패");
    kdf = nlohmann::json{{"alg", "pbkdf2-sha256"}, {"iter", iterations_}, {"salt", nvr::base64Encode(salt)}}.dump();
    return derive(salt, iterations_);
  }

  kcrypto::SecretBytes load(const KwkScope&, const std::string& kdf) override {
    try {
      const auto j = nlohmann::json::parse(kdf);
      auto salt = nvr::base64Decode(j.at("salt").get<std::string>());
      if (j.at("alg").get<std::string>() != "pbkdf2-sha256" || !salt || salt->size() != 16)
        throw std::runtime_error("kdf");
      return derive(*salt, j.at("iter").get<uint32_t>());
    } catch (const std::exception&) {
      throw std::runtime_error("keys: test-passphrase 의 kdf(salt · 반복 수)가 없거나 잘못되었다");
    }
  }

  void destroy(const KwkScope&) override {}  // 보관하는 것이 없다

 private:
  kcrypto::SecretBytes derive(const std::vector<uint8_t>& salt, uint32_t iter) {
    kcrypto::SecretBytes kwk(32);
    if (kc_pbkdf2_sha256(pass_.data(), pass_.size(), salt.data(), salt.size(), iter, kwk.data(), kwk.size()) != KC_OK)
      throw std::runtime_error("keys: PBKDF2 실패");
    return kwk;
  }

  kcrypto::SecretBytes pass_;
  uint32_t iterations_;
};

const char* kRecIndexMirror = "INSERT OR REPLACE INTO keys(id,camera_id,day,suite,wrapped,kek_id,created_us) VALUES(?,?,?,?,x'',?,0)";

}  // namespace

namespace detail {
std::unique_ptr<IKwkProvider> makePassphraseKwkProvider(std::string passphrase, uint32_t iterations) {
  return std::make_unique<PassphraseKwkProvider>(std::move(passphrase), iterations);
}
}  // namespace detail

KeyRing::KeyRing(RecIndex& index, KeyStore& store) : KeyRing(store) { legacy_index_ = &index; }

KeyRing::DataKey KeyRing::getOrCreate(const std::string& camera_id, const std::string& day, uint16_t suite) {
  return getOrCreate(DekScope::Rec, camera_id, day, suite);
}

void KeyRing::shred(const std::string& camera_id, const std::string& day) {
  shred(DekScope::Rec, camera_id, day, {}, ShredReason::Retention);
}

// 소유 밖 호출부(storage_manager.cpp 의 index.keyById → shred, record 시험의 index.keyFor)가 c08 에서 KeyRing 으로 옮겨질
// 때까지, recindex keys 표에 키 자료 없는 메타 행(id = keys.db dek.id, wrapped 는 빈 값)만 비춘다. 키는 keys.db 에만 있다.
void KeyRing::mirrorLegacy(const DataKey& k) {
  if (k.scope != DekScope::Rec) return;
  sqlite3* db = legacy_index_->handle();
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db, kRecIndexMirror, -1, &st, nullptr) != SQLITE_OK) return;  // 표가 없어졌으면(c08) 할 일 없음
  const std::string kek = store_.kekId();
  sqlite3_bind_int64(st, 1, k.key_id);
  sqlite3_bind_text(st, 2, k.camera_id.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(st, 3, k.day.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(st, 4, k.suite);
  sqlite3_bind_text(st, 5, kek.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_step(st);
  sqlite3_finalize(st);
}

void KeyRing::unmirrorLegacy(int64_t key_id) {
  sqlite3* db = legacy_index_->handle();
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db, "DELETE FROM keys WHERE id=?", -1, &st, nullptr) != SQLITE_OK) return;
  sqlite3_bind_int64(st, 1, key_id);
  sqlite3_step(st);
  sqlite3_finalize(st);
}

}  // namespace nvr::store
