// 제품 무결성 매니페스트(PRD R21.8 · 작업 목록 O6): exe · dll · 리소스 1바이트 변조 · 서명 변조 → 실패,
// 개발 키 서명은 strict 판정이 거부. 서명은 실제 도구(nvr-sign)로 만든다.
// 검사 범위(R21.8): own 변조 → 두 구성 모두 Refuse, lgpl 변조 → 인증 구성 Refuse · 일반 구성 Modified.
#include <gtest/gtest.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/evp.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include <kcrypto/kcrypto.h>
#include <nlohmann/json.hpp>
#include <nvrcore/encoding.h>
#include <nvrintegrity/integrity_service.h>

namespace fs = std::filesystem;
using namespace nvr::integrity;

namespace {

// 시험 출시 키(PKCS#8 DER hex)와 그 공개키 — 실제 출시 키 대신 이 키를 믿는 서비스를 만들어 쓴다.
// 키 파일(.pem)은 저장소 커밋에서 걸러지므로(c14 1회차 실패 원인) 시험 소스에 두고 시험마다 임시 폴더에 쓴다.
constexpr char kTestReleaseKeyHex[] =
    "308187020100301306072a8648ce3d020106082a8648ce3d030107046d306b0201010420abe19ea807fcdb505caa7cd091453a66da655b"
    "6ccc0d6da5305e6be85b0e5305a14403420004df6b6a621fd6510451c448aa37a8dc780cf98f78f0fb62569b4d3a6385f6853b3e6a9c35"
    "ade4cd1e0b2b0dbc6704eeab0ef7233af7fd9792019e401893622d94";
constexpr char kTestReleasePubHex[] =
    "04df6b6a621fd6510451c448aa37a8dc780cf98f78f0fb62569b4d3a6385f6853b"
    "3e6a9c35ade4cd1e0b2b0dbc6704eeab0ef7233af7fd9792019e401893622d94";

const char* const kExe = "bin/nvr-server.exe";
const char* const kDll = "bin/kcrypto.dll";
const char* const kResource = "share/defaults/nvr-server.json";

int runSign(const std::string& args) {
  std::string cmd = std::string("\"") + NVR_SIGN_EXE + "\" " + args;
#ifdef _WIN32
  cmd = "\"" + cmd + "\"";  // cmd /c 가 바깥 따옴표를 벗긴다
#endif
  return std::system(cmd.c_str());
}

std::string q(const fs::path& p) { return "\"" + p.string() + "\""; }

void flipByte(const fs::path& p, std::streamoff at) {
  std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
  ASSERT_TRUE(f) << p;
  f.seekg(at);
  char c = 0;
  ASSERT_TRUE(f.get(c)) << p;
  f.seekp(at);
  f.put(static_cast<char>(c ^ 0x01));
}

bool mentions(const Report& r, const std::string& what) {
  for (const auto& f : r.failures)
    if (f.find(what) != std::string::npos) return true;
  return false;
}

std::string joined(const Report& r) {
  std::string s;
  for (const auto& f : r.failures) s += f + "\n";
  return s;
}

TrustedKey testReleaseKey() {
  TrustedKey k{KeyRole::Release, {}};
  const auto b = nvr::hexDecode(kTestReleasePubHex);
  std::copy(b->begin(), b->end(), k.pub.begin());
  return k;
}

TrustedKey devKey() {
  for (const auto& k : embeddedKeys())
    if (k.role == KeyRole::Dev) return k;
  ADD_FAILURE() << "내장 개발 키가 없다";
  return {};
}

class IntegrityTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() { ASSERT_EQ(kc_init(), KC_OK) << kc_last_error(); }

  void SetUp() override {
    static std::atomic<int> seq{0};
    root_ = fs::temp_directory_path() /
            ("nvrintegrity_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
             std::to_string(seq++) + "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
    dir_ = root_ / "install";
    fs::remove_all(root_);
    fs::create_directories(dir_ / "bin");
    fs::create_directories(dir_ / "share/defaults");
    // 실제 PE 파일을 제품 파일 자리에 둔다.
    fs::copy_file(NVR_SIGN_EXE, dir_ / kExe);
    fs::copy_file(NVR_TEST_DLL_FILE, dir_ / kDll);
    std::ofstream(dir_ / kResource, std::ios::binary) << R"({"http_port": 8443, "tls": true})" << "\n";
    // 출시 키는 저장소 밖 경로만 받으므로 시험 출시 키를 임시 폴더에 쓴다.
    releaseKey_ = root_ / "release_key.hex";
    std::ofstream(releaseKey_, std::ios::binary) << kTestReleaseKeyHex << "\n";
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root_, ec);
  }

  void signDev() { ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel dev"), 0); }
  void signRelease() { ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(releaseKey_) + " --channel release"), 0); }

  fs::path root_, dir_, releaseKey_;
};

}  // namespace

TEST_F(IntegrityTest, DevSignedInstallVerifiesInDevMode) {
  signDev();
  const auto r = IntegrityService(embeddedKeys(), Mode::Dev).verifyInstall(dir_);
  EXPECT_TRUE(r.ok) << joined(r);
  EXPECT_TRUE(r.failures.empty());
}

// exe · dll · 리소스 어느 것이든 1바이트만 바뀌어도 그 파일을 짚어 실패한다. 되돌리면 다시 통과한다.
TEST_F(IntegrityTest, OneByteTamperOfExeDllResourceFails) {
  signDev();
  const IntegrityService svc(embeddedKeys(), Mode::Dev);
  for (const char* rel : {kExe, kDll, kResource}) {
    const std::streamoff at = static_cast<std::streamoff>(fs::file_size(dir_ / rel) / 2);
    flipByte(dir_ / rel, at);
    const auto r = svc.verifyInstall(dir_);
    EXPECT_FALSE(r.ok) << rel;
    EXPECT_TRUE(mentions(r, std::string(rel) + ": SHA-256 이 다르다")) << joined(r);
    EXPECT_EQ(r.failures.size(), 1u) << joined(r);
    flipByte(dir_ / rel, at);
    EXPECT_TRUE(svc.verifyInstall(dir_).ok) << rel;
  }
}

TEST_F(IntegrityTest, SignatureOrManifestTamperFails) {
  signDev();
  const IntegrityService svc(embeddedKeys(), Mode::Dev);
  for (const char* file : {kSignatureFile, kManifestFile}) {
    for (std::streamoff at : {std::streamoff{0}, std::streamoff{40}}) {
      flipByte(dir_ / file, at);
      const auto r = svc.verifyInstall(dir_);
      EXPECT_FALSE(r.ok) << file << " @" << at;
      EXPECT_TRUE(mentions(r, "서명이 믿는 키 어느 것과도 맞지 않는다")) << joined(r);
      flipByte(dir_ / file, at);
    }
  }
  EXPECT_TRUE(svc.verifyInstall(dir_).ok);

  fs::resize_file(dir_ / kSignatureFile, 63);
  EXPECT_FALSE(svc.verifyInstall(dir_).ok);
  fs::remove(dir_ / kSignatureFile);
  EXPECT_FALSE(svc.verifyInstall(dir_).ok);
}

TEST_F(IntegrityTest, MissingOrExtraFileFails) {
  signDev();
  const IntegrityService svc(embeddedKeys(), Mode::Dev);
  std::ofstream(dir_ / "bin/planted.dll", std::ios::binary) << "MZ";
  auto r = svc.verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "bin/planted.dll: 매니페스트에 없는 파일")) << joined(r);
  fs::remove(dir_ / "bin/planted.dll");

  fs::remove(dir_ / kResource);
  r = svc.verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, std::string(kResource) + ": 없음")) << joined(r);
}

// 개발 키 서명 매니페스트는 strict 판정이 거부하고, 출시 키 서명은 받는다(PRD R21.8).
TEST_F(IntegrityTest, StrictModeRejectsDevKeySignature) {
  const std::vector<TrustedKey> keys = {testReleaseKey(), devKey()};
  signDev();
  auto r = IntegrityService(keys, Mode::Strict).verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "개발 키로 서명한 매니페스트")) << joined(r);
  EXPECT_TRUE(IntegrityService(keys, Mode::Dev).verifyInstall(dir_).ok);

  signRelease();
  r = IntegrityService(keys, Mode::Strict).verifyInstall(dir_);
  EXPECT_TRUE(r.ok) << joined(r);
  // 출시 키를 믿지 않는 서비스(내장 키만)는 시험 출시 키 서명을 받지 않는다.
  EXPECT_FALSE(IntegrityService(embeddedKeys(), Mode::Dev).verifyInstall(dir_).ok);
}

// 운영 생성자는 kc_module_info 의 strict · dev 를 따른다 — strict(Release) 빌드에서는 개발 키 서명을 거부한다.
TEST_F(IntegrityTest, DefaultServiceFollowsModuleInfo) {
#ifdef KC_STRICT_INTEGRITY
  EXPECT_EQ(modeFromModuleInfo(), Mode::Strict) << kc_module_info();
#else
  EXPECT_EQ(modeFromModuleInfo(), Mode::Dev) << kc_module_info();
#endif
  signDev();
  const auto r = IntegrityService().verifyInstall(dir_);
  EXPECT_EQ(r.ok, modeFromModuleInfo() == Mode::Dev) << joined(r);
}

TEST_F(IntegrityTest, ChannelAndVersionMustMatch) {
  const std::vector<TrustedKey> keys = {testReleaseKey(), devKey()};
  // 출시 키로 "dev" 라고 서명 — 키의 쓰임과 channel 이 다르다.
  ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(releaseKey_) + " --channel dev"), 0);
  auto r = IntegrityService(keys, Mode::Dev).verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "channel(dev)이 서명 키의 쓰임과 다르다")) << joined(r);

  ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel dev --product-version 0.0.0-old"),
            0);
  r = IntegrityService(keys, Mode::Dev).verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "제품 버전(0.0.0-old)")) << joined(r);
}

// 출시 키는 저장소 밖에서만 받는다 — 저장소 안 경로(개발 키 파일)로 release 서명을 시도하면 도구가 거부한다.
TEST_F(IntegrityTest, SignToolRefusesReleaseKeyInsideRepository) {
  EXPECT_NE(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel release"), 0);
  EXPECT_FALSE(fs::exists(dir_ / kManifestFile));
}

// --- 검사 범위(own · lgpl)와 판정(R21.8 검사 범위 표) ---

namespace {

// LGPL 자리의 파일 — 실제 DLL 을 기본 lgpl 규칙에 걸리는 이름(FFmpeg 이름 · plugins/ 아래)으로 복사해 둔다.
const char* const kLgplDll = "bin/avutil-60.dll";
const char* const kLgplPlugin = "bin/plugins/platforms/qwindows.dll";

const FileIssue* findIssue(const Report& r, const std::string& path) {
  for (const auto& i : r.issues)
    if (i.path == path) return &i;
  return nullptr;
}

std::string readText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// 개발 키(PKCS#8 DER hex)로 body 를 nvr-sign 과 같은 방식(SHA-256 → ECDSA P-256 r || s)으로 서명해 설치 폴더에 쓴다.
// nvr-sign 은 format 2 만 만들므로 format 1 매니페스트는 시험이 직접 서명한다.
void writeDevSigned(const fs::path& dir, const std::string& body) {
  std::string hex = readText(NVR_DEV_SIGNING_KEY);
  hex.erase(hex.find_last_not_of(" \t\r\n") + 1);
  const auto der = nvr::hexDecode(hex);
  ASSERT_TRUE(der);
  const unsigned char* p = der->data();
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pkey(d2i_AutoPrivateKey(nullptr, &p, static_cast<long>(der->size())),
                                                           EVP_PKEY_free);
  ASSERT_TRUE(pkey);
  uint8_t digest[32];
  ASSERT_EQ(EVP_Digest(body.data(), body.size(), digest, nullptr, EVP_sha256(), nullptr), 1);
  std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(EVP_PKEY_CTX_new(pkey.get(), nullptr), EVP_PKEY_CTX_free);
  std::vector<unsigned char> sigDer(EVP_PKEY_get_size(pkey.get()));
  size_t sigLen = sigDer.size();
  ASSERT_TRUE(ctx && EVP_PKEY_sign_init(ctx.get()) == 1 && EVP_PKEY_CTX_set_signature_md(ctx.get(), EVP_sha256()) == 1 &&
              EVP_PKEY_sign(ctx.get(), sigDer.data(), &sigLen, digest, sizeof(digest)) == 1);
  const unsigned char* sp = sigDer.data();
  std::unique_ptr<ECDSA_SIG, decltype(&ECDSA_SIG_free)> sig(d2i_ECDSA_SIG(nullptr, &sp, static_cast<long>(sigLen)),
                                                            ECDSA_SIG_free);
  uint8_t raw[64];
  ASSERT_TRUE(sig && BN_bn2binpad(ECDSA_SIG_get0_r(sig.get()), raw, 32) == 32 &&
              BN_bn2binpad(ECDSA_SIG_get0_s(sig.get()), raw + 32, 32) == 32);
  std::ofstream(dir / kManifestFile, std::ios::binary) << body;
  std::ofstream(dir / kSignatureFile, std::ios::binary).write(reinterpret_cast<const char*>(raw), sizeof(raw));
}

class ScopeTest : public IntegrityTest {
 protected:
  void SetUp() override {
    IntegrityTest::SetUp();
    for (const char* rel : {kLgplDll, kLgplPlugin}) {
      fs::create_directories((dir_ / rel).parent_path());
      fs::copy_file(NVR_TEST_DLL_FILE, dir_ / rel);
    }
  }
  // 매니페스트에 적힌 scope 를 그대로 읽는다(서명 도구의 분류 확인용).
  std::string scopeOf(const std::string& rel) {
    const auto j = nlohmann::json::parse(readText(dir_ / kManifestFile));
    for (const auto& f : j.at("files"))
      if (f.at("path") == rel) return f.at("scope").get<std::string>();
    return "(없음)";
  }
  void flipMiddle(const std::string& rel) { flipByte(dir_ / rel, static_cast<std::streamoff>(fs::file_size(dir_ / rel) / 2)); }

  const IntegrityService svc_{Mode::Dev};
};

}  // namespace

TEST_F(ScopeTest, DefaultRulesClassifyLgplAndOwn) {
  signDev();
  const auto j = nlohmann::json::parse(readText(dir_ / kManifestFile));
  EXPECT_EQ(j.at("format"), 2);
  EXPECT_EQ(scopeOf(kLgplDll), "lgpl");
  EXPECT_EQ(scopeOf(kLgplPlugin), "lgpl");
  for (const char* rel : {kExe, kDll, kResource}) EXPECT_EQ(scopeOf(rel), "own") << rel;

  const auto r = svc_.verifyInstall(dir_);
  EXPECT_TRUE(r.ok) << joined(r);
  EXPECT_TRUE(r.signature_ok);
  EXPECT_TRUE(r.ownIntact());
  EXPECT_FALSE(r.lgplModified());
  EXPECT_EQ(r.channel, "dev");
  EXPECT_EQ(r.key_id, keyId(devKey().pub));
  EXPECT_FALSE(r.product_version.empty());
  EXPECT_EQ(judge(r, Profile::Standard), Verdict::Pass);
  EXPECT_EQ(judge(r, Profile::Certified), Verdict::Pass);
}

// own(실제 exe · dll · 리소스) 1바이트 변조 → 두 구성 모두 시동 거부.
TEST_F(ScopeTest, OwnTamperRefusesInBothProfiles) {
  signDev();
  for (const char* rel : {kExe, kDll, kResource}) {
    flipMiddle(rel);
    const auto r = svc_.verifyInstall(dir_);
    ASSERT_EQ(r.issues.size(), 1u) << joined(r);
    EXPECT_EQ(r.issues[0].path, rel);
    EXPECT_EQ(r.issues[0].scope, Scope::Own);
    EXPECT_EQ(r.issues[0].kind, "modified");
    EXPECT_TRUE(r.signature_ok);
    EXPECT_FALSE(r.ownIntact());
    EXPECT_EQ(judge(r, Profile::Standard), Verdict::Refuse) << rel;
    EXPECT_EQ(judge(r, Profile::Certified), Verdict::Refuse) << rel;
    flipMiddle(rel);
  }
  EXPECT_EQ(judge(svc_.verifyInstall(dir_), Profile::Certified), Verdict::Pass);
}

// lgpl(FFmpeg 이름의 dll · plugins/ 아래 파일) 1바이트 변조 → 인증 구성 거부 · 일반 구성 Modified, 두 해시를 남긴다.
TEST_F(ScopeTest, LgplTamperIsModifiedInStandardRefusedInCertified) {
  signDev();
  for (const char* rel : {kLgplDll, kLgplPlugin}) {
    flipMiddle(rel);
    const auto r = svc_.verifyInstall(dir_);
    EXPECT_FALSE(r.ok);
    ASSERT_EQ(r.issues.size(), 1u) << joined(r);
    const FileIssue& i = r.issues[0];
    EXPECT_EQ(i.path, rel);
    EXPECT_EQ(i.scope, Scope::Lgpl);
    EXPECT_EQ(i.kind, "modified");
    EXPECT_EQ(i.expected_sha256.size(), 64u);
    EXPECT_EQ(i.actual_sha256.size(), 64u);
    EXPECT_NE(i.expected_sha256, i.actual_sha256);
    EXPECT_TRUE(mentions(r, std::string(rel) + ": SHA-256 이 다르다")) << joined(r);
    EXPECT_TRUE(r.ownIntact());
    EXPECT_TRUE(r.lgplModified());
    EXPECT_EQ(judge(r, Profile::Standard), Verdict::Modified) << rel;
    EXPECT_EQ(judge(r, Profile::Certified), Verdict::Refuse) << rel;
    flipMiddle(rel);
  }
}

// 심어 둔 새 dll 은 LGPL 처럼 보이는 이름이어도 Own unexpected → 거부.
TEST_F(ScopeTest, PlantedDllIsOwnUnexpected) {
  signDev();
  fs::copy_file(NVR_TEST_DLL_FILE, dir_ / "bin/avcodec-62.dll");
  const auto r = svc_.verifyInstall(dir_);
  const FileIssue* i = findIssue(r, "bin/avcodec-62.dll");
  ASSERT_NE(i, nullptr) << joined(r);
  EXPECT_EQ(i->scope, Scope::Own);
  EXPECT_EQ(i->kind, "unexpected");
  EXPECT_TRUE(i->expected_sha256.empty());
  EXPECT_EQ(i->actual_sha256.size(), 64u);
  EXPECT_EQ(judge(r, Profile::Standard), Verdict::Refuse);
  EXPECT_EQ(judge(r, Profile::Certified), Verdict::Refuse);
}

TEST_F(ScopeTest, LgplDeletedIsLgplMissing) {
  signDev();
  fs::remove(dir_ / kLgplDll);
  const auto r = svc_.verifyInstall(dir_);
  ASSERT_EQ(r.issues.size(), 1u) << joined(r);
  EXPECT_EQ(r.issues[0].path, kLgplDll);
  EXPECT_EQ(r.issues[0].scope, Scope::Lgpl);
  EXPECT_EQ(r.issues[0].kind, "missing");
  EXPECT_EQ(r.issues[0].expected_sha256.size(), 64u);
  EXPECT_TRUE(r.issues[0].actual_sha256.empty());
  EXPECT_EQ(judge(r, Profile::Standard), Verdict::Modified);
  EXPECT_EQ(judge(r, Profile::Certified), Verdict::Refuse);
}

// format 1(scope 없음) 매니페스트도 받고, 모든 파일을 own 으로 본다.
TEST_F(ScopeTest, Format1ManifestIsAllOwn) {
  signDev();
  auto j = nlohmann::json::parse(readText(dir_ / kManifestFile));
  j["format"] = 1;
  for (auto& f : j["files"]) f.erase("scope");
  writeDevSigned(dir_, j.dump(2) + "\n");

  auto r = svc_.verifyInstall(dir_);
  EXPECT_TRUE(r.ok) << joined(r);
  flipMiddle(kLgplDll);
  r = svc_.verifyInstall(dir_);
  ASSERT_EQ(r.issues.size(), 1u) << joined(r);
  EXPECT_EQ(r.issues[0].scope, Scope::Own);
  EXPECT_EQ(judge(r, Profile::Standard), Verdict::Refuse);

  // 모르는 format · format 2 인데 scope 가 틀린 매니페스트는 서명이 맞아도 받지 않는다.
  flipMiddle(kLgplDll);
  j["format"] = 3;
  writeDevSigned(dir_, j.dump(2) + "\n");
  r = svc_.verifyInstall(dir_);
  EXPECT_FALSE(r.signature_ok);
  EXPECT_TRUE(mentions(r, "format(3)")) << joined(r);
  j["format"] = 2;
  for (auto& f : j["files"]) f["scope"] = "LGPL";
  writeDevSigned(dir_, j.dump(2) + "\n");
  r = svc_.verifyInstall(dir_);
  EXPECT_FALSE(r.signature_ok);
  EXPECT_TRUE(mentions(r, "모르는 검사 범위(LGPL)")) << joined(r);
}

// --lgpl 은 규칙을 더하고('/' 가 있으면 경로, 없으면 이름 · 대소문자 무시), --no-default-lgpl 은 기본 규칙을 끈다.
TEST_F(ScopeTest, LgplOptionAndNoDefault) {
  ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) +
                    " --channel dev --lgpl \"SHARE/defaults/*.json\" --lgpl NVR-SERVER.EXE"),
            0);
  EXPECT_EQ(scopeOf(kResource), "lgpl");
  EXPECT_EQ(scopeOf(kExe), "lgpl");
  EXPECT_EQ(scopeOf(kDll), "own");
  EXPECT_EQ(scopeOf(kLgplDll), "lgpl");
  flipMiddle(kResource);
  auto r = svc_.verifyInstall(dir_);
  ASSERT_EQ(r.issues.size(), 1u) << joined(r);
  EXPECT_EQ(r.issues[0].scope, Scope::Lgpl);
  EXPECT_EQ(judge(r, Profile::Standard), Verdict::Modified);
  flipMiddle(kResource);

  ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --no-default-lgpl --channel dev"), 0);
  EXPECT_EQ(scopeOf(kLgplDll), "own");
  EXPECT_EQ(scopeOf(kLgplPlugin), "own");
  flipMiddle(kLgplDll);
  r = svc_.verifyInstall(dir_);
  ASSERT_EQ(r.issues.size(), 1u) << joined(r);
  EXPECT_EQ(r.issues[0].scope, Scope::Own);
  EXPECT_EQ(judge(r, Profile::Standard), Verdict::Refuse);
  flipMiddle(kLgplDll);

  ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel dev --no-default-lgpl --lgpl \"avutil*\""),
            0);
  EXPECT_EQ(scopeOf(kLgplDll), "lgpl");
  EXPECT_EQ(scopeOf(kLgplPlugin), "own");
  // 값 없는 --lgpl 은 사용법 오류.
  EXPECT_NE(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel dev --lgpl"), 0);
}

// 내장 키 + Mode::Strict 서비스는 개발 키(dev 채널) 매니페스트를 서명 단계에서 거부한다 — 파일 검사도 하지 않는다.
TEST_F(ScopeTest, StrictServiceRejectsDevChannel) {
  signDev();
  flipMiddle(kLgplDll);
  const auto r = IntegrityService(Mode::Strict).verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.signature_ok);
  EXPECT_TRUE(r.issues.empty());
  EXPECT_TRUE(mentions(r, "개발 키로 서명한 매니페스트")) << joined(r);
  EXPECT_FALSE(r.ownIntact());
  EXPECT_EQ(judge(r, Profile::Standard), Verdict::Refuse);
  EXPECT_EQ(judge(r, Profile::Certified), Verdict::Refuse);
}

TEST(ProfileTest, ParseAndName) {
  EXPECT_EQ(parseProfile("standard"), Profile::Standard);
  EXPECT_EQ(parseProfile("certified"), Profile::Certified);
  for (const char* bad : {"", "Standard", "CERTIFIED", "certified ", " standard", "strict", "modified", "standard\n"})
    EXPECT_FALSE(parseProfile(bad).has_value()) << "'" << bad << "'";
  for (Profile p : {Profile::Standard, Profile::Certified}) EXPECT_EQ(parseProfile(profileName(p)), p);
  EXPECT_EQ(profileName(Profile::Standard), "standard");
  EXPECT_EQ(profileName(Profile::Certified), "certified");
}
