#include "record/event_snapshot.h"

#include <kcrypto/kcrypto.h>

#include <array>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include "nvrcore/time.h"

namespace nvr::server::record {

namespace fs = std::filesystem;

namespace {

constexpr std::array<uint8_t, 4> kMagic = {'N', 'V', 'S', 'N'};
constexpr uint8_t kVersion = 1;
// magic 4 · ver 1 · suite 1 · key_id 8 · salt 32 · nonce 12 · tag 16 · content_type 길이 1
constexpr size_t kSaltAt = 14, kNonceAt = 46, kTagAt = 58, kCtLenAt = 74;
constexpr size_t kHeadFixed = 75;
constexpr char kLabel[] = "nvr-snap/1";

std::string aadOf(const nvr::dto::Event& ev, const std::string& content_type) {
  return "nvr-snap/1/" + ev.camera_id + "/" + ev.id + "/" + content_type;
}

// 파일 키 = KBKDF-HMAC-SHA256(DEK, label "nvr-snap/1", context = 카메라 ‖ 이벤트 ‖ content_type(각 u8 길이 + 바이트) ‖ salt32)
// — DEK 는 키 유도 키로만 쓰고(PRD R2 · .nvb 와 같은 규칙) 파일 키는 kcrypto 밖으로 꺼내지 않는다.
struct FileKey {
  kc_aead_ctx* ctx = nullptr;
  ~FileKey() { kc_aead_free(ctx); }
};

bool deriveFileKey(FileKey& k, uint16_t suite, const kcrypto::SecretBytes& dek, const nvr::dto::Event& ev,
                   const std::string& content_type, const uint8_t* salt) {
  std::vector<uint8_t> ctx;
  for (const std::string* f : {&ev.camera_id, &ev.id, &content_type}) {
    if (f->size() > 255) return false;
    ctx.push_back(static_cast<uint8_t>(f->size()));
    ctx.insert(ctx.end(), f->begin(), f->end());
  }
  ctx.insert(ctx.end(), salt, salt + 32);
  return kc_aead_new_derived(static_cast<kc_suite>(suite), dek.data(), dek.size(), reinterpret_cast<const uint8_t*>(kLabel),
                             sizeof(kLabel) - 1, ctx.data(), ctx.size(), &k.ctx) == KC_OK;
}

bool validSuite(uint16_t s) { return s == KC_SUITE_ARIA256_GCM || s == KC_SUITE_LEA256_GCM; }

}  // namespace

std::optional<fs::path> writeEventSnapshot(nvr::store::KeyRing& keys, const fs::path& root, const nvr::dto::Event& ev,
                                           std::span<const uint8_t> data, const std::string& content_type, uint16_t suite,
                                           bool masked) {
  if (masked) return std::nullopt;
  if (ev.camera_id.empty() || ev.id.empty() || data.empty() || content_type.empty() || content_type.size() > 64 ||
      !validSuite(suite))
    throw std::invalid_argument("이벤트 스냅샷: 카메라 · 이벤트 · 바이트 · content_type · suite 가 틀렸다");
  const std::string day = nvr::dayOf(ev.start_us);
  const auto key = keys.getOrCreate(nvr::store::DekScope::Clip, ev.camera_id, day, suite, ev.id);
  std::array<uint8_t, 32> salt{};
  std::array<uint8_t, 12> nonce{};
  if (kc_random(salt.data(), salt.size()) != KC_OK || kc_random(nonce.data(), nonce.size()) != KC_OK)
    throw std::runtime_error("이벤트 스냅샷: kc_random 실패");
  FileKey fk;
  if (!deriveFileKey(fk, key.suite, key.dek, ev, content_type, salt.data()))
    throw std::runtime_error("이벤트 스냅샷: 파일 키 유도 실패(암호 모듈 상태 확인)");
  const std::string aad = aadOf(ev, content_type);
  std::vector<uint8_t> ct(data.size());
  std::array<uint8_t, 16> tag{};
  if (kc_aead_seal(fk.ctx, nonce.data(), reinterpret_cast<const uint8_t*>(aad.data()), aad.size(), data.data(), data.size(),
                   ct.data(), tag.data()) != KC_OK)
    throw std::runtime_error("이벤트 스냅샷: 암호화 실패(암호 모듈 상태 확인)");

  std::vector<uint8_t> out(kMagic.begin(), kMagic.end());
  out.push_back(kVersion);
  out.push_back(static_cast<uint8_t>(key.suite));
  for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(static_cast<uint64_t>(key.key_id) >> (8 * i)));
  out.insert(out.end(), salt.begin(), salt.end());
  out.insert(out.end(), nonce.begin(), nonce.end());
  out.insert(out.end(), tag.begin(), tag.end());
  out.push_back(static_cast<uint8_t>(content_type.size()));
  out.insert(out.end(), content_type.begin(), content_type.end());
  out.insert(out.end(), ct.begin(), ct.end());

  const fs::path dir = root / "events" / day;
  fs::create_directories(dir);
  const fs::path path = dir / (ev.id + ".snap"), tmp = dir / (ev.id + ".snap.tmp");
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    f.flush();
    if (!f) throw std::runtime_error("이벤트 스냅샷: 쓰기 실패 " + tmp.string());
  }
  fs::rename(tmp, path);
  return path;
}

std::optional<EventSnapshotData> readEventSnapshot(nvr::store::KeyRing& keys, const nvr::dto::Event& ev) {
  if (ev.snapshot_path.empty() || ev.camera_id.empty()) return std::nullopt;
  const fs::path path(std::u8string(ev.snapshot_path.begin(), ev.snapshot_path.end()));
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::nullopt;
  const std::vector<uint8_t> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
  if (b.size() < kHeadFixed || !std::equal(kMagic.begin(), kMagic.end(), b.begin()) || b[4] != kVersion) return std::nullopt;
  const uint16_t suite = b[5];
  uint64_t key_id = 0;
  for (int i = 0; i < 8; ++i) key_id |= static_cast<uint64_t>(b[6 + i]) << (8 * i);
  const uint8_t* salt = b.data() + kSaltAt;
  const uint8_t* nonce = b.data() + kNonceAt;
  const uint8_t* tag = b.data() + kTagAt;
  const size_t ct_len = b[kCtLenAt];
  if (b.size() < kHeadFixed + ct_len) return std::nullopt;
  EventSnapshotData out;
  out.content_type.assign(reinterpret_cast<const char*>(b.data() + kHeadFixed), ct_len);
  const size_t body = kHeadFixed + ct_len;
  // 그 이벤트의 clip DEK 여야 한다 — 다른 카메라 · 이벤트의 키로 된 파일은 받지 않는다(AAD 로도 막힌다).
  const auto key = keys.byId(static_cast<int64_t>(key_id));
  if (!key || key->scope != nvr::store::DekScope::Clip || key->ref != ev.id || key->camera_id != ev.camera_id ||
      key->suite != suite)
    return std::nullopt;
  FileKey fk;
  if (!deriveFileKey(fk, suite, key->dek, ev, out.content_type, salt)) return std::nullopt;
  const std::string aad = aadOf(ev, out.content_type);
  out.data.resize(b.size() - body);
  if (kc_aead_open(fk.ctx, nonce, reinterpret_cast<const uint8_t*>(aad.data()), aad.size(), b.data() + body,
                   out.data.size(), out.data.data(), tag) != KC_OK)
    return std::nullopt;
  return out;
}

}  // namespace nvr::server::record
