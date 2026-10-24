#include "nvrintegrity/integrity_service.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <string_view>
#include <system_error>

#include <kcrypto/kcrypto.h>
#include <nlohmann/json.hpp>
#include <nvr_buildinfo.h>
#include <nvrcore/encoding.h>

namespace nvr::integrity {
namespace {

namespace fs = std::filesystem;

// 매니페스트 상한(O16 입력 상한과 같은 뜻) — 제품 파일 수천 개에도 1MiB 를 넘지 않는다.
constexpr uintmax_t kMaxManifestBytes = 16u << 20;

// 개발 키 공개키. 개인키는 저장소 시험 자료(apps/nvr-sign/testdata/dev_signing_key.pem)라 누구나 서명할 수 있다 —
// 그래서 strict 빌드는 이 키의 서명을 거부한다.
constexpr char kDevPubHex[] =
    "0484c6d9e615b38f0b620f08f20cf789f485237c1f694e58cb61462b67aa5814"
    "989c5e1d5b6d02a199c2f0312eb4313ab7a695e0f4a89fd3031bccfbf05b1a2b38";

// 출시 키 공개키는 구성할 때 NVR_RELEASE_SIGN_PUBKEY 로 들어온다(libs/nvrintegrity/CMakeLists.txt). 개인키는 출시 머신 밖으로 나가지 않는다.
#ifndef NVR_RELEASE_SIGN_PUBKEY
#define NVR_RELEASE_SIGN_PUBKEY ""
#endif

bool parsePub(std::string_view hex, std::array<uint8_t, 65>& out) {
  const auto bytes = nvr::hexDecode(hex);
  if (!bytes || bytes->size() != out.size()) return false;
  std::copy(bytes->begin(), bytes->end(), out.begin());
  return true;
}

std::string toUtf8(const fs::path& p) {
  const auto u8 = p.generic_u8string();
  return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

fs::path fromUtf8(const std::string& s) {
  return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

bool readFile(const fs::path& p, std::vector<uint8_t>& out) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  in.seekg(0, std::ios::end);
  const auto n = in.tellg();
  if (n < 0) return false;
  in.seekg(0);
  out.resize(static_cast<size_t>(n));
  return out.empty() || static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), n));
}

// 매니페스트 경로는 '/' 로 나눈 상대 경로만 받는다 — 폴더 밖(..) · 절대 경로 · 드라이브 · 역슬래시는 거부.
bool safeRelative(const std::string& s) {
  if (s.empty() || s.front() == '/' || s.find_first_of("\\:") != std::string::npos) return false;
  size_t start = 0;
  while (true) {
    const size_t end = s.find('/', start);
    const std::string_view seg(s.data() + start, (end == std::string::npos ? s.size() : end) - start);
    if (seg.empty() || seg == "." || seg == "..") return false;
    if (end == std::string::npos) return true;
    start = end + 1;
  }
}

}  // namespace

Mode modeFromModuleInfo() {
  const std::string_view info = kc_module_info();
  return info.ends_with(" dev") ? Mode::Dev : Mode::Strict;  // 모르는 문자열은 엄한 쪽으로
}

std::vector<TrustedKey> embeddedKeys() {
  std::vector<TrustedKey> keys;
  TrustedKey k{};
  if (parsePub(NVR_RELEASE_SIGN_PUBKEY, k.pub)) keys.push_back({KeyRole::Release, k.pub});
  if (parsePub(kDevPubHex, k.pub)) keys.push_back({KeyRole::Dev, k.pub});
  return keys;
}

std::string keyId(const std::array<uint8_t, 65>& pub) {
  uint8_t h[32];
  if (kc_sha256(pub.data(), pub.size(), h) != KC_OK) return {};
  return nvr::hexEncode(std::span<const uint8_t>(h, 8));
}

IntegrityService::IntegrityService() : IntegrityService(embeddedKeys(), modeFromModuleInfo()) {}

IntegrityService::IntegrityService(std::vector<TrustedKey> keys, Mode mode) : keys_(std::move(keys)), mode_(mode) {}

Report IntegrityService::verifyInstall(const fs::path& dir) const {
  Report r;
  auto fail = [&r](std::string why) {
    r.failures.push_back(std::move(why));
    return r;
  };
  if (kc_get_state() != KC_STATE_APPROVED) return fail("kcrypto 가 APPROVED 상태가 아니다(kc_init 먼저)");

  std::error_code ec;
  const fs::path manifestPath = dir / kManifestFile;
  const auto manifestSize = fs::file_size(manifestPath, ec);
  if (ec) return fail(std::string(kManifestFile) + " 없음");
  if (manifestSize > kMaxManifestBytes) return fail(std::string(kManifestFile) + " 이 너무 크다");
  std::vector<uint8_t> manifest, sig;
  if (!readFile(manifestPath, manifest)) return fail(std::string(kManifestFile) + " 를 읽지 못했다");
  if (fs::file_size(dir / kSignatureFile, ec) != 64 || ec || !readFile(dir / kSignatureFile, sig) || sig.size() != 64)
    return fail(std::string(kSignatureFile) + " 없음 또는 64바이트가 아님");

  // 서명을 먼저 본다 — 서명이 맞기 전에는 매니페스트 내용을 믿지도 해석하지도 않는다. 키 id 로 고르지 않고 믿는 키를 다 대 본다.
  uint8_t digest[32];
  if (kc_sha256(manifest.data(), manifest.size(), digest) != KC_OK) return fail("kc_sha256 실패");
  const TrustedKey* signer = nullptr;
  for (const auto& k : keys_) {
    if (kc_ecdsa_p256_verify(k.pub.data(), digest, sig.data()) == KC_OK) {
      signer = &k;
      break;
    }
  }
  if (signer == nullptr) return fail("매니페스트 서명이 믿는 키 어느 것과도 맞지 않는다");
  if (signer->role == KeyRole::Dev && mode_ == Mode::Strict)
    return fail("개발 키로 서명한 매니페스트 — 출시(strict) 빌드는 받지 않는다");

  std::set<std::string> listed;
  try {
    const auto j = nlohmann::json::parse(manifest.begin(), manifest.end());
    if (j.at("format").get<int>() != 1) return fail("매니페스트 format 이 1 이 아니다");
    const std::string channel = j.at("channel").get<std::string>();
    if (channel != (signer->role == KeyRole::Release ? "release" : "dev"))
      return fail("매니페스트 channel(" + channel + ")이 서명 키의 쓰임과 다르다");
    if (j.at("key_id").get<std::string>() != keyId(signer->pub)) return fail("매니페스트 key_id 가 서명 키와 다르다");
    const std::string version = j.at("product_version").get<std::string>();
    if (version != NVR_PRODUCT_VERSION)
      return fail("매니페스트 제품 버전(" + version + ")이 실행 파일(" NVR_PRODUCT_VERSION ")과 다르다");

    for (const auto& f : j.at("files")) {
      const std::string rel = f.at("path").get<std::string>();
      const uintmax_t size = f.at("size").get<uintmax_t>();
      const std::string sha = f.at("sha256").get<std::string>();
      if (!safeRelative(rel) || rel == kManifestFile || rel == kSignatureFile) {
        r.failures.push_back(rel + ": 허용하지 않는 경로");
        continue;
      }
      if (!listed.insert(rel).second) {
        r.failures.push_back(rel + ": 매니페스트에 두 번 있다");
        continue;
      }
      const fs::path p = dir / fromUtf8(rel);
      if (!fs::is_regular_file(p, ec)) {
        r.failures.push_back(rel + ": 없음");
        continue;
      }
      if (fs::file_size(p, ec) != size || ec) {
        r.failures.push_back(rel + ": 크기가 다르다");
        continue;
      }
      // kcrypto C API 는 한 번에 해시한다(이어 계산하는 API 가 없다) — 파일 전체를 읽는다.
      std::vector<uint8_t> data;
      uint8_t h[32];
      if (!readFile(p, data) || data.size() != size) {
        r.failures.push_back(rel + ": 읽지 못했다");
      } else if (kc_sha256(data.data(), data.size(), h) != KC_OK) {
        r.failures.push_back(rel + ": kc_sha256 실패");
      } else if (nvr::hexEncode(std::span<const uint8_t>(h, 32)) != sha) {
        r.failures.push_back(rel + ": SHA-256 이 다르다");
      }
    }
  } catch (const nlohmann::json::exception& e) {
    return fail(std::string("매니페스트 형식 오류: ") + e.what());
  }

  // 설치 폴더는 업데이트 패키지로만 바뀐다(R21.8) — 매니페스트에 없는 파일은 심은 코드일 수 있다.
  for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    const std::string rel = toUtf8(it->path().lexically_relative(dir));
    if (rel != kManifestFile && rel != kSignatureFile && !listed.contains(rel))
      r.failures.push_back(rel + ": 매니페스트에 없는 파일");
  }
  if (ec) r.failures.push_back("설치 폴더를 끝까지 훑지 못했다: " + ec.message());

  r.ok = r.failures.empty();
  return r;
}

}  // namespace nvr::integrity
