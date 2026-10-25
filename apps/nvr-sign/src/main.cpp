// nvr-sign — 제품 무결성 매니페스트 서명 도구(PRD R21.8, 작업 목록 O6). 출시 빌드 머신 전용이고 제품과 함께 배포하지 않는다.
//   nvr-sign --dir <설치 폴더> --key <P-256 개인키 파일> --channel dev|release [--product-version <버전>]
//            [--lgpl <glob>]… [--no-default-lgpl]
// 개인키 파일은 PEM 이나 PKCS#8 DER 의 hex 텍스트(`openssl pkcs8 -topk8 -nocrypt -outform DER | xxd -p`).
// 저장소의 개발 키가 hex 인 것은 .pem 파일이 저장소 커밋에서 걸러지기 때문이다.
// 설치 폴더 아래 모든 일반 파일(manifest.json · manifest.sig 제외)로 manifest.json 을 쓰고,
// 그 파일 바이트의 SHA-256 에 대한 ECDSA P-256 서명 r || s(각 32바이트 빅 엔디언)를 manifest.sig 로 쓴다.
//   manifest.json = {"format":2, "product", "product_version", "key_id", "channel",
//                    "files":[{"path": '/' 구분 상대 경로(UTF-8), "sha256": 소문자 hex, "size",
//                              "scope": "own"|"lgpl"}, …(경로순)]}
//   key_id = SHA-256(공개키 0x04 || x || y) 앞 8바이트 hex. 검증은 libs/nvrintegrity(IntegrityService) — format 1(scope 없음,
//   모두 own)도 받는다.
// scope(R21.8 검사 범위): lgpl = 사용자가 바꿔 쓸 수 있어야 하는 LGPL 공유 라이브러리. 기본 규칙(파일 이름, 대소문자 무시)은
//   Qt6*.dll · libQt6*.so* · FFmpeg(avcodec · avformat · avutil · avfilter · avdevice · swscale · swresample · postproc)의
//   <이름>*.dll · <이름>*.so* · lib<이름>*.so*, 그리고 경로 성분에 'plugins' 가 있는 파일(Qt 플러그인)이다.
//   --lgpl <glob>(여러 번)은 규칙을 더한다 — '/' 가 있으면 상대 경로 전체, 없으면 파일 이름에 맞춘다(* · ?, 대소문자 무시).
//   --no-default-lgpl 은 기본 규칙을 끈다. 그 밖은 모두 own(kcrypto · kcrypto.dll.hmac · OpenSSL · MSVC 런타임 · 리소스 포함).
// 서명 생성은 kcrypto 의 범위 밖(모듈은 검증만, PRD R1.1)이라 이 도구만 OpenSSL 을 쓴다.
// 개발 키는 저장소 시험 자료(apps/nvr-sign/testdata/dev_signing_key.hex), 출시 키는 저장소 밖 경로로만 받는다.
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>
#include <nvr_buildinfo.h>
#include <nvrcore/encoding.h>

namespace fs = std::filesystem;

namespace {

constexpr char kManifestFile[] = "manifest.json";
constexpr char kSignatureFile[] = "manifest.sig";

struct Args {
  fs::path dir, key;
  std::string channel, productVersion = NVR_PRODUCT_VERSION;
  std::vector<std::string> lgpl;  // --lgpl glob
  bool defaultLgpl = true;
};

int usage() {
  std::cerr << "사용법: nvr-sign --dir <설치 폴더> --key <개인키 PEM | DER hex> --channel dev|release [--product-version <버전>]\n"
               "                [--lgpl <glob>]... [--no-default-lgpl]\n";
  return 2;
}

int fail(const std::string& why) {
  std::cerr << "nvr-sign: " << why << "\n";
  return 1;
}

std::string toUtf8(const fs::path& p) {
  const auto u8 = p.generic_u8string();
  return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

// 대소문자를 구분하지 않는 파일 시스템(Windows)에서도 맞게 비교하려고 소문자로 맞춘다.
std::string comparable(const fs::path& p) {
  std::error_code ec;
  std::string s = toUtf8(fs::weakly_canonical(fs::absolute(p), ec));
#ifdef _WIN32
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
  return s;
}

bool insideSourceTree(const fs::path& key) {
  const std::string root = comparable(NVR_SIGN_SOURCE_DIR) + "/";
  return comparable(key).starts_with(root);
}

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// '*'(아무 글자 0개 이상) · '?'(한 글자)만 아는 glob. 대소문자는 부르는 쪽이 소문자로 맞춰 준다.
bool globMatch(std::string_view pat, std::string_view s) {
  size_t p = 0, i = 0, star = std::string_view::npos, mark = 0;
  while (i < s.size()) {
    if (p < pat.size() && (pat[p] == '?' || pat[p] == s[i])) {
      ++p;
      ++i;
    } else if (p < pat.size() && pat[p] == '*') {
      star = p++;
      mark = i;
    } else if (star != std::string_view::npos) {
      p = star + 1;
      i = ++mark;
    } else {
      return false;
    }
  }
  while (p < pat.size() && pat[p] == '*') ++p;
  return p == pat.size();
}

// 기본 lgpl 규칙(파일 이름 glob). FFmpeg 은 Linux 에서 lib 접두가 붙는다(libavcodec.so.62).
const std::vector<std::string>& defaultLgplNames() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> v = {"qt6*.dll", "libqt6*.so*"};
    for (const std::string n : {"avcodec", "avformat", "avutil", "avfilter", "avdevice", "swscale", "swresample", "postproc"}) {
      v.push_back(n + "*.dll");
      v.push_back(n + "*.so*");
      v.push_back("lib" + n + "*.so*");
    }
    return v;
  }();
  return names;
}

bool isLgpl(const Args& a, const fs::path& rel) {
  const std::string path = lower(toUtf8(rel));
  const std::string name = lower(toUtf8(rel.filename()));
  for (const auto& g : a.lgpl)
    if (globMatch(lower(g), g.find('/') != std::string::npos ? path : name)) return true;
  if (!a.defaultLgpl) return false;
  for (const auto& g : defaultLgplNames())
    if (globMatch(g, name)) return true;
  for (const auto& part : rel.parent_path())
    if (lower(toUtf8(part)) == "plugins") return true;
  return false;
}

bool sha256File(const fs::path& p, uint8_t out[32]) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1) return false;
  std::vector<char> buf(1 << 20);
  while (in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    if (in.gcount() > 0 && EVP_DigestUpdate(ctx.get(), buf.data(), static_cast<size_t>(in.gcount())) != 1) return false;
  }
  if (!in.eof()) return false;
  unsigned int n = 0;
  return EVP_DigestFinal_ex(ctx.get(), out, &n) == 1 && n == 32;
}

bool writeFile(const fs::path& p, const void* data, size_t n) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
  return static_cast<bool>(out.flush());
}

}  // namespace

int main(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; ++i) {
    const std::string opt = argv[i];
    if (opt == "--no-default-lgpl") {
      a.defaultLgpl = false;
      continue;
    }
    if (i + 1 >= argc) return usage();
    const char* v = argv[++i];
    if (opt == "--dir") a.dir = fs::path(v);
    else if (opt == "--key") a.key = fs::path(v);
    else if (opt == "--channel") a.channel = v;
    else if (opt == "--product-version") a.productVersion = v;
    else if (opt == "--lgpl") a.lgpl.emplace_back(v);
    else return usage();
  }
  if (a.dir.empty() || a.key.empty() || (a.channel != "dev" && a.channel != "release")) return usage();
  if (!fs::is_directory(a.dir)) return fail("설치 폴더가 없다: " + toUtf8(a.dir));
  // 출시 키가 저장소에 들어가는 사고를 막는다 — 저장소 안 키는 개발 키뿐이다(PRD R21.8 "빌드 서명 키는 개발 PC 에 두지 않는다").
  if (a.channel == "release" && insideSourceTree(a.key)) return fail("출시 키가 저장소 안에 있다 — 저장소 밖 경로를 준다");

  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pkey(nullptr, EVP_PKEY_free);
  {
    // FILE* 를 OpenSSL DLL 에 넘기면 C 런타임이 달라 applink 가 필요하다 — 메모리 BIO 로 넘긴다.
    std::ifstream in(a.key, std::ios::binary);
    std::string pem((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && !in.eof()) return fail("개인키 파일을 읽지 못했다: " + toUtf8(a.key));
    if (pem.find("-----BEGIN") != std::string::npos) {
      std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free);
      if (bio) pkey.reset(PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr));
    } else {
      const auto end = pem.find_last_not_of(" \t\r\n");
      auto der = nvr::hexDecode(std::string_view(pem).substr(0, end == std::string::npos ? 0 : end + 1));
      if (der) {
        const unsigned char* p = der->data();
        pkey.reset(d2i_AutoPrivateKey(nullptr, &p, static_cast<long>(der->size())));
        OPENSSL_cleanse(der->data(), der->size());
      }
    }
    OPENSSL_cleanse(pem.data(), pem.size());  // 개인키 사본을 메모리에 남기지 않는다
  }
  char group[32] = {};
  size_t groupLen = 0;
  if (!pkey || !EVP_PKEY_is_a(pkey.get(), "EC") ||
      EVP_PKEY_get_utf8_string_param(pkey.get(), "group", group, sizeof(group), &groupLen) != 1 ||
      std::string(group) != "prime256v1")
    return fail("개인키가 P-256(prime256v1) EC 키(PEM 또는 DER hex)가 아니다");

  unsigned char* pubRaw = nullptr;
  const size_t pubLen = EVP_PKEY_get1_encoded_public_key(pkey.get(), &pubRaw);
  std::vector<uint8_t> pub(pubRaw, pubRaw + pubLen);
  OPENSSL_free(pubRaw);
  if (pub.size() != 65 || pub[0] != 0x04) return fail("공개키를 비압축 형식으로 얻지 못했다");
  uint8_t pubHash[32];
  if (EVP_Digest(pub.data(), pub.size(), pubHash, nullptr, EVP_sha256(), nullptr) != 1) return fail("SHA-256 실패");

  std::vector<fs::path> files;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(a.dir, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    const fs::path rel = it->path().lexically_relative(a.dir);
    if (rel != kManifestFile && rel != kSignatureFile) files.push_back(rel);
  }
  if (ec) return fail("설치 폴더를 훑지 못했다: " + ec.message());
  std::sort(files.begin(), files.end(), [](const fs::path& x, const fs::path& y) { return toUtf8(x) < toUtf8(y); });

  nlohmann::json list = nlohmann::json::array();
  size_t lgplCount = 0;
  for (const auto& rel : files) {
    uint8_t h[32];
    if (!sha256File(a.dir / rel, h)) return fail("파일 해시 실패: " + toUtf8(rel));
    const bool lgpl = isLgpl(a, rel);
    lgplCount += lgpl;
    list.push_back({{"path", toUtf8(rel)},
                    {"sha256", nvr::hexEncode(std::span<const uint8_t>(h, 32))},
                    {"size", fs::file_size(a.dir / rel)},
                    {"scope", lgpl ? "lgpl" : "own"}});
  }
  const nlohmann::json manifest = {{"format", 2},
                                   {"product", NVR_PRODUCT_NAME},
                                   {"product_version", a.productVersion},
                                   {"key_id", nvr::hexEncode(std::span<const uint8_t>(pubHash, 8))},
                                   {"channel", a.channel},
                                   {"files", list}};
  const std::string body = manifest.dump(2) + "\n";

  // 서명은 kcrypto 와 같은 입력(매니페스트 바이트의 SHA-256)에 대해 만든다.
  uint8_t digest[32];
  if (EVP_Digest(body.data(), body.size(), digest, nullptr, EVP_sha256(), nullptr) != 1) return fail("SHA-256 실패");
  std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(EVP_PKEY_CTX_new(pkey.get(), nullptr),
                                                                  EVP_PKEY_CTX_free);
  std::vector<unsigned char> der(EVP_PKEY_get_size(pkey.get()));
  size_t derLen = der.size();
  if (!ctx || EVP_PKEY_sign_init(ctx.get()) != 1 || EVP_PKEY_CTX_set_signature_md(ctx.get(), EVP_sha256()) != 1 ||
      EVP_PKEY_sign(ctx.get(), der.data(), &derLen, digest, sizeof(digest)) != 1)
    return fail("ECDSA 서명 실패");
  const unsigned char* p = der.data();
  std::unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)> sig(d2i_ECDSA_SIG(nullptr, &p, static_cast<long>(derLen)),
                                                            ECDSA_SIG_free);
  uint8_t raw[64];
  if (!sig || BN_bn2binpad(ECDSA_SIG_get0_r(sig.get()), raw, 32) != 32 ||
      BN_bn2binpad(ECDSA_SIG_get0_s(sig.get()), raw + 32, 32) != 32)
    return fail("서명을 r || s 로 바꾸지 못했다");

  if (!writeFile(a.dir / kManifestFile, body.data(), body.size()) || !writeFile(a.dir / kSignatureFile, raw, sizeof(raw)))
    return fail("manifest.json · manifest.sig 를 쓰지 못했다");
  std::cout << "nvr-sign: " << files.size() << "개 파일(lgpl " << lgplCount << "개) · channel " << a.channel << " · key_id "
            << manifest["key_id"].get<std::string>() << "\n";
  return 0;
}
