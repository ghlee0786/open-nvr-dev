// nvr-server --validate-setup(PRD R22.13): 항목마다 실패 사례 → error 와 사유 · 종료 코드 1, 모두 정상 → 0,
// 인자 오류 → 2(결과 파일 없음), Scope 밖 키는 검사하지 않음, 결과에 비밀번호 파일 내용 없음.
// 명령은 프로세스 안에서 부르고(runValidateSetup), 실행 파일을 자식으로 부르는 시험은 validate_setup_exe_test.cpp.
#include <gtest/gtest.h>

#include <asio/io_context.hpp>
#include <asio/ip/host_name.hpp>
#include <asio/ip/tcp.hpp>

#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/pkcs12.h>
#include <openssl/x509.h>

#include "app/keys_platform.h"
#include "app/setup_checks.h"
#include "app/validate_setup.h"
#include "nvrcore/edition.h"
#include "nvrtls/cert_store.h"
#include "support/test_support.h"

using namespace nvr::server::app;
namespace fs = std::filesystem;
using nvr::test::utf8Path;
using Values = std::map<std::string, std::string>;

namespace {

constexpr const char* kGoodPassword = "Nvr#Install9x";

void writeFile(const fs::path& p, std::string_view text) {
  std::ofstream f(p, std::ios::binary);
  f << text;
}

std::string readFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// 시험용 — 감싼 키를 남기지 않는다(selfSign 은 저장소에 쓰지 않는다).
struct NoWrap : nvr::tls::IKeyWrap {
  std::vector<uint8_t> wrap(std::span<const uint8_t>) override { return {}; }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t>) override { throw std::runtime_error("no key"); }
};

struct Outcome {
  int code = -1;
  std::vector<SetupItem> items;
  bool has_out = false;
  std::string text;  // 결과 파일 그대로

  bool hasError(const std::string& key) const { return has(key, "error"); }
  bool has(const std::string& key, const std::string& result) const {
    for (const auto& i : items)
      if (i.key == key && i.result == result && (result == "ok" || !i.reason.empty())) return true;
    return false;
  }
  bool touched(const std::string& key) const {
    for (const auto& i : items)
      if (i.key == key) return true;
    return false;
  }
  int errors() const {
    int n = 0;
    for (const auto& i : items) n += i.result == "error";
    return n;
  }
  std::string dump() const {
    std::string s;
    for (const auto& i : items) s += i.key + " " + i.result + " " + i.reason + "\n";
    return s;
  }
};

class ValidateSetup : public ::testing::Test {
 protected:
  void SetUp() override {
    root_ = dir_.path();
    fs::create_directories(root_ / "vol");
    writeFile(root_ / "admin.pw", kGoodPassword);
    // 모두 정상인 값(설치 관리자 InitServerValues 의 기본값 꼴). 포트는 슬롯 헬퍼로 빈 것을 받는다.
    v_ = {{"InstallType", "single"},
          {"Profile", "standard"},
          {"InstallDir", utf8Path(root_ / "app")},
          {"DataDir", utf8Path(root_ / "data")},
          {"Volume1", utf8Path(root_ / "vol") + ";1"},
          {"RetentionDays", "30"},
          {"ApiPort", std::to_string(nvr::test::allocatePort())},
          {"MediaPort", std::to_string(nvr::test::allocatePort())},
          {"PeerPort", std::to_string(nvr::test::allocatePort())},
          {"Firewall", "1"},
          {"ClientCidrs", "192.168.10.0/24, 10.0.0.0/16"},
          {"CameraCidrs", "10.20.0.0/16"},
          {"TlsMode", "self"},
          {"TlsPfx", ""},
          {"TlsCert", ""},
          {"TlsKey", ""},
          {"TlsSan", ""},
          {"AdminUser", "nvrop"},  // 금지 이름(admin 등)이 아닌 정상 ID
          {"AdminPasswordFile", utf8Path(root_ / "admin.pw")},
          {"PfxPasswordFile", ""},
          {"JoinTokenFile", ""},
          {"AdminMustChange", "1"},
          {"KeyProvider", platformKwkProvider()},
          {"EscrowDir", ""},
          {"NodeName", ""},
          {"Priority", "100"},
          {"Peers", ""},
          {"Witness", ""},
          {"AutoFailback", "0"},
          {"NtpServers", ""},
          {"MgmtIps", "192.168.10.5"},
          {"LogLevel", "info"},
          {"Upgrade", "0"},
          {"Scope", "*"}};
  }

  // 값 JSON 을 쓰고 명령을 부른 뒤 결과 파일을 읽는다.
  Outcome run(const Values& v) {
    const fs::path in = root_ / "setup-values.json", out = root_ / "setup-validate.json";
    fs::remove(out);
    writeFile(in, nlohmann::json(v).dump());
    Outcome r;
    r.code = runValidateSetup({utf8Path(in), "--out", utf8Path(out)});
    r.has_out = fs::exists(out);
    if (r.has_out) {
      r.text = readFile(out);
      const auto j = nlohmann::json::parse(r.text);
      for (const auto& i : j.at("items"))
        r.items.push_back({i.at("key").get<std::string>(), i.at("result").get<std::string>(), i.at("reason").get<std::string>()});
    }
    return r;
  }
  // 키 하나만 바꾸고 그 Scope 로 부른다.
  Outcome runOne(const std::string& scope, Values changes) {
    Values v = v_;
    for (auto& [k, x] : changes) v[k] = x;
    v["Scope"] = scope;
    return run(v);
  }
  // 한 키의 실패: error 항목과 사유가 있고 종료 코드 1.
  void expectFail(const std::string& scope, Values changes, const std::string& key) {
    SCOPED_TRACE(scope + " → " + key);
    const Outcome r = runOne(scope, std::move(changes));
    EXPECT_EQ(r.code, 1) << r.dump();
    EXPECT_TRUE(r.hasError(key)) << r.dump();
  }

  // 자체 서명 PEM(nvrtls 가 만든다) 두 파일. 경로를 v_ 에 넣고 TlsMode=pem.
  void pem(const std::vector<std::string>& san, int days) {
    NoWrap wrap;
    nvr::tls::CertStore store(root_ / "tls", wrap);
    const auto b = store.selfSign({"nvr-test", san}, days);
    writeFile(root_ / "cert.pem", b.chain_pem);
    writeFile(root_ / "key.pem", std::string_view(reinterpret_cast<const char*>(b.key_pem.data()), b.key_pem.size()));
    v_["TlsMode"] = "pem";
    v_["TlsCert"] = utf8Path(root_ / "cert.pem");
    v_["TlsKey"] = utf8Path(root_ / "key.pem");
  }

  nvr::test::TempDir dir_;
  fs::path root_;
  Values v_;
};

// RSA 2048(R17.4 의 키 강도 미달) 자체 서명 인증서 · 키 PEM.
void weakRsaPem(const fs::path& cert, const fs::path& key) {
  EVP_PKEY* pkey = EVP_RSA_gen(2048);
  X509* x = X509_new();
  X509_set_version(x, 2);
  ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
  X509_gmtime_adj(X509_getm_notBefore(x), -3600);
  X509_gmtime_adj(X509_getm_notAfter(x), 3600L * 24 * 365);
  X509_set_pubkey(x, pkey);
  X509_NAME_add_entry_by_txt(X509_get_subject_name(x), "CN", MBSTRING_ASC,
                             reinterpret_cast<const unsigned char*>("weak"), -1, -1, 0);
  X509_set_issuer_name(x, X509_get_subject_name(x));
  X509_sign(x, pkey, EVP_sha256());


  BIO* bc = BIO_new_file(utf8Path(cert).c_str(), "wb");
  PEM_write_bio_X509(bc, x);
  BIO_free(bc);
  BIO* bk = BIO_new_file(utf8Path(key).c_str(), "wb");
  PEM_write_bio_PrivateKey(bk, pkey, nullptr, nullptr, 0, nullptr, nullptr);
  BIO_free(bk);


  X509_free(x);
  EVP_PKEY_free(pkey);
}

}  // namespace

TEST_F(ValidateSetup, AllValidIsZero) {
  const Outcome r = run(v_);
  EXPECT_EQ(r.code, 0) << r.dump();
  EXPECT_EQ(r.errors(), 0) << r.dump();
  // 검사한 키는 ok(또는 경고)로 나온다.
  for (const char* k : {"InstallType", "DataDir", "Volumes", "ApiPort", "MediaPort", "ClientCidrs", "AdminUser",
                        "AdminPassword", "KeyProvider", "MgmtIps", "LogLevel"})
    EXPECT_TRUE(r.touched(k)) << k << "\n" << r.dump();
  // 단일 서버는 노드 간 포트 · 이중화 항목을 보지 않는다(기본 검사 IsHa 와 같다).
  EXPECT_FALSE(r.touched("PeerPort"));
  EXPECT_FALSE(r.touched("NodeName"));
}

TEST_F(ValidateSetup, ChoiceAndIntegerItems) {
  expectFail("InstallType", {{"InstallType", "cluster"}}, "InstallType");
  expectFail("Profile", {{"Profile", "lab"}}, "Profile");
  expectFail("RetentionDays", {{"RetentionDays", "0"}}, "RetentionDays");
  expectFail("RetentionDays", {{"RetentionDays", "3651"}}, "RetentionDays");
  expectFail("Firewall", {{"Firewall", "yes"}}, "Firewall");
  expectFail("KeyProvider", {{"KeyProvider", "tpm"}}, "KeyProvider");
  expectFail("LogLevel", {{"LogLevel", "trace"}}, "LogLevel");
  expectFail("AdminUser", {{"AdminMustChange", "2"}}, "AdminMustChange");
  // 증인은 보존 일수를 보지 않는다.
  EXPECT_FALSE(runOne("RetentionDays", {{"InstallType", "witness"}, {"RetentionDays", "0"}}).touched("RetentionDays"));
  const Outcome r = runOne("InstallType", {{"InstallType", "cluster"}});
  EXPECT_NE(r.items.at(0).reason.find("single,ha-first,ha-join,witness"), std::string::npos) << r.dump();
}

TEST_F(ValidateSetup, PortItems) {
  expectFail("ApiPort", {{"ApiPort", "80"}}, "ApiPort");
  expectFail("ApiPort", {{"ApiPort", "70000"}}, "ApiPort");
  expectFail("ApiPort", {{"ApiPort", "abc"}}, "ApiPort");
  expectFail("ApiPort", {{"ApiPort", v_["MediaPort"]}}, "ApiPort");
  expectFail("PeerPort", {{"InstallType", "ha-first"}, {"PeerPort", v_["ApiPort"]}}, "PeerPort");

  // 다른 프로그램이 듣고 있는 포트: 슬롯 헬퍼로 받은 포트를 직접 bind 해 둔다.
  const uint16_t busy = nvr::test::allocatePort();
  asio::io_context io;
  asio::ip::tcp::acceptor holder(io, {asio::ip::address_v4::loopback(), busy});
  expectFail("ApiPort", {{"ApiPort", std::to_string(busy)}}, "ApiPort");
  const Outcome r = runOne("ApiPort", {{"ApiPort", std::to_string(busy)}});
  EXPECT_NE(r.dump().find(std::to_string(busy)), std::string::npos);
  // 업그레이드 때는 자기 서비스가 쓰고 있을 수 있어 사용 중을 보지 않는다.
  EXPECT_EQ(runOne("ApiPort", {{"ApiPort", std::to_string(busy)}, {"Upgrade", "1"}}).code, 0);
}

TEST_F(ValidateSetup, DevPortRangeIsWarning) {
  const auto dev = nvr::Edition(nvr::EditionKind::Dev).defaultPorts();
  const Outcome r = runOne("ApiPort", {{"ApiPort", std::to_string(dev.rest - 1)}, {"Upgrade", "1"}});
  EXPECT_EQ(r.code, 0) << r.dump();
  EXPECT_TRUE(r.has("ApiPort", "warn")) << r.dump();
}

TEST_F(ValidateSetup, PathItems) {
  expectFail("DataDir", {{"DataDir", "data/nvr"}}, "DataDir");
  expectFail("DataDir", {{"DataDir", utf8Path(root_ / "app" / "data")}}, "DataDir");  // 프로그램 폴더 안
  expectFail("DataDir", {{"DataDir", utf8Path(root_ / "OpenNVR-Dev" / "a")}}, "DataDir");  // 개발 판 데이터 폴더


  expectFail("Volumes", {{"Volume1", "relative;10"}}, "Volumes");
  expectFail("Volumes", {{"Volume1", utf8Path(root_ / "vol")}}, "Volumes");           // 할당 없음
  expectFail("Volumes", {{"Volume1", utf8Path(root_ / "vol") + ";101%"}}, "Volumes");
  expectFail("Volumes", {{"Volume1", utf8Path(root_ / "vol") + ";9999999"}}, "Volumes");  // 여유 공간 부족
  expectFail("Volumes", {{"Volume1", ""}}, "Volumes");                                // 하나 이상
  expectFail("Volumes", {{"Volume2", utf8Path(root_ / "vol" / "in") + ";1"}}, "Volumes");  // 볼륨끼리 겹침
  expectFail("Volumes", {{"Volume1", utf8Path(root_ / "app" / "v") + ";1"}}, "Volumes");   // 프로그램 폴더와 겹침
  EXPECT_EQ(runOne("Volumes", {{"Volume1", utf8Path(root_ / "vol") + ";90%"}}).code, 0);
  EXPECT_EQ(runOne("Volumes", {{"InstallType", "witness"}, {"Volume1", ""}}).code, 0);

  expectFail("EscrowDir", {{"EscrowDir", "escrow"}}, "EscrowDir");
  // 데이터 폴더와 같은 드라이브는 경고만.
  const Outcome r = runOne("EscrowDir", {{"EscrowDir", utf8Path(root_ / "escrow")}});
  EXPECT_EQ(r.code, 0) << r.dump();
  EXPECT_TRUE(r.has("EscrowDir", "warn")) << r.dump();
  EXPECT_FALSE(runOne("EscrowDir", {}).touched("EscrowDir"));  // 비우면 보지 않는다
  // 검사는 폴더를 만들지 않는다.
  EXPECT_FALSE(fs::exists(root_ / "data"));
  EXPECT_FALSE(fs::exists(root_ / "escrow"));
}

TEST_F(ValidateSetup, AddressItems) {
  expectFail("CameraCidrs", {{"CameraCidrs", "0.0.0.0/0"}}, "CameraCidrs");
  expectFail("CameraCidrs", {{"CameraCidrs", "300.1.1.0/24"}}, "CameraCidrs");
  expectFail("ClientCidrs", {{"ClientCidrs", "10.0.0.1"}}, "ClientCidrs");
  expectFail("ClientCidrs", {{"ClientCidrs", "fd00::/129"}}, "ClientCidrs");
  EXPECT_EQ(runOne("ClientCidrs", {{"ClientCidrs", "fd00::/8, 10.0.0.0/8"}}).code, 0);
  expectFail("MgmtIps", {{"MgmtIps", "10.0.0.0/24"}}, "MgmtIps");
  expectFail("MgmtIps", {{"MgmtIps", ""}}, "MgmtIps");
  expectFail("MgmtIps", {{"MgmtIps", "nvr-pc"}}, "MgmtIps");
  EXPECT_EQ(runOne("MgmtIps", {{"MgmtIps", "10.0.0.5, 10.0.0.6, fe80::1"}}).code, 0);
  expectFail("NtpServers", {{"NtpServers", "ntp://x"}}, "NtpServers");
  EXPECT_EQ(runOne("NtpServers", {{"NtpServers", "time.windows.com, 10.0.0.1:123, [::1]:123"}}).code, 0);
}

TEST_F(ValidateSetup, RedundancyItems) {
  expectFail("NodeName", {{"InstallType", "ha-join"}, {"NodeName", ""}}, "NodeName");
  expectFail("NodeName", {{"InstallType", "ha-first"}, {"NodeName", "노드"}}, "NodeName");
  expectFail("Priority", {{"InstallType", "ha-first"}, {"Priority", "0"}}, "Priority");
  expectFail("Peers", {{"InstallType", "ha-join"}, {"Peers", ""}}, "Peers");
  expectFail("Peers", {{"InstallType", "ha-first"}, {"Peers", "nvr-b:99999"}}, "Peers");
  expectFail("Witness", {{"InstallType", "ha-first"}, {"Witness", "a b"}}, "Witness");
  expectFail("AutoFailback", {{"InstallType", "ha-first"}, {"AutoFailback", "2"}}, "AutoFailback");
  expectFail("JoinTokenFile", {{"InstallType", "ha-join"}}, "JoinToken");
  writeFile(root_ / "join.token", "tok");
  EXPECT_EQ(runOne("JoinTokenFile", {{"InstallType", "ha-join"}, {"JoinTokenFile", utf8Path(root_ / "join.token")}}).code, 0);
  EXPECT_EQ(runOne("NodeName,Priority,Peers,Witness,AutoFailback",
                   {{"InstallType", "ha-first"}, {"NodeName", "nvr-a"}, {"Peers", "nvr-b:7000"}, {"Witness", "w:7000"}})
                .code,
            0);
}

TEST_F(ValidateSetup, PasswordUsesServerPolicyAndNeverEchoes) {
  struct Case {
    const char* pw;
    const char* why;
  } cases[] = {{"Ab1#xyz", "9자"},          {"NvrInstall9x", "특수문자"}, {"Nvrop#9Qxz", "사용자 ID"},
               {"Nvr#Insttt9x", "3번"},     {"Nvr#Abc9xyQ", "연속"},      {"Nvr#Qwe9xQz", "연속"}};
  for (const auto& c : cases) {
    SCOPED_TRACE(c.why);
    writeFile(root_ / "bad.pw", c.pw);
    const Outcome r = runOne("AdminUser", {{"AdminPasswordFile", utf8Path(root_ / "bad.pw")}});
    EXPECT_EQ(r.code, 1);
    EXPECT_TRUE(r.hasError("AdminPassword")) << r.dump();
    EXPECT_NE(r.dump().find(c.why), std::string::npos) << r.dump();
    EXPECT_EQ(r.text.find(c.pw), std::string::npos);
  }
  const Outcome ok = runOne("AdminUser", {});
  EXPECT_EQ(ok.code, 0) << ok.dump();
  EXPECT_EQ(ok.text.find(kGoodPassword), std::string::npos);
  expectFail("AdminUser", {{"AdminPasswordFile", utf8Path(root_ / "missing.pw")}}, "AdminPassword");
  expectFail("AdminUser", {{"AdminUser", "1admin"}}, "AdminUser");
  // 금지 이름은 마법사에서 막는다 — 시작 검사(usernameViolation)와 같은 규칙, 대소문자 무시(V3 A)
  for (const char* reserved : {"admin", "Administrator", "ROOT"}) {
    SCOPED_TRACE(reserved);
    const Outcome r = runOne("AdminUser", {{"AdminUser", reserved}});
    EXPECT_EQ(r.code, 1);
    EXPECT_TRUE(r.hasError("AdminUser")) << r.dump();
    EXPECT_NE(r.dump().find("금지 이름"), std::string::npos) << r.dump();
  }
  // 비밀번호 파일이 없으면(조용한 설치 — 부트스트랩 비밀번호) 규칙을 보지 않는다. 업그레이드는 첫 관리자를 보지 않는다.
  EXPECT_EQ(runOne("AdminUser", {{"AdminPasswordFile", ""}}).code, 0);
  EXPECT_FALSE(runOne("AdminUser", {{"AdminUser", "1admin"}, {"Upgrade", "1"}}).touched("AdminUser"));
  // 검사는 비밀번호 파일을 지우지 않는다(설치 관리자가 지운다).
  EXPECT_TRUE(fs::exists(root_ / "admin.pw"));
}

TEST_F(ValidateSetup, CertificateItems) {
  expectFail("TlsMode", {{"TlsMode", "acme"}}, "TlsMode");
  expectFail("TlsMode", {{"TlsMode", "pem"}}, "TlsCert");
  expectFail("TlsMode", {{"TlsMode", "pfx"}}, "PfxPassword");
  expectFail("TlsMode", {{"TlsSan", "nvr test"}}, "TlsSan");

  // 정상: SAN 에 입력한 주소가 모두 있다 · 이 컴퓨터 이름(TlsSan 을 비우면).
  pem({"nvr.test", "127.0.0.1"}, 397);
  const Outcome listed = runOne("TlsMode", {{"TlsSan", "nvr.test, 127.0.0.1"}});
  EXPECT_EQ(listed.code, 0) << listed.dump();
  pem({asio::ip::host_name()}, 397);
  const Outcome host = runOne("TlsMode", {});
  EXPECT_EQ(host.code, 0) << host.dump();
  // SAN 에 없는 주소
  expectFail("TlsMode", {{"TlsSan", "other.test"}}, "TlsCert");
  // 30일 안에 만료
  pem({"nvr.test"}, 10);
  expectFail("TlsMode", {{"TlsSan", "nvr.test"}}, "TlsCert");
  // 키 강도(RSA 2048)
  weakRsaPem(root_ / "cert.pem", root_ / "key.pem");
  expectFail("TlsMode", {{"TlsSan", ""}}, "TlsCert");
  // 키 쌍 불일치: 다른 인증서의 키
  pem({"nvr.test"}, 397);
  const std::string key1 = readFile(root_ / "key.pem");
  pem({"nvr.test"}, 397);
  writeFile(root_ / "key.pem", key1);
  expectFail("TlsMode", {{"TlsSan", "nvr.test"}}, "TlsCert");
  // 업그레이드는 인증서 창이 없다.
  EXPECT_FALSE(runOne("TlsMode", {{"TlsMode", "acme"}, {"Upgrade", "1"}}).touched("TlsMode"));
}

TEST_F(ValidateSetup, PfxCertificate) {
  pem({"nvr.test"}, 397);
  // PEM 두 파일을 PKCS#12 로 묶는다.
  BIO* bc = BIO_new_file(utf8Path(root_ / "cert.pem").c_str(), "rb");
  X509* x = PEM_read_bio_X509(bc, nullptr, nullptr, nullptr);
  BIO_free(bc);
  BIO* bk = BIO_new_file(utf8Path(root_ / "key.pem").c_str(), "rb");
  EVP_PKEY* k = PEM_read_bio_PrivateKey(bk, nullptr, nullptr, nullptr);
  BIO_free(bk);
  const char* pfx_pw = "Pfx#Secret77";
  PKCS12* p12 = PKCS12_create(pfx_pw, "nvr", k, x, nullptr, 0, 0, 0, 0, 0);
  ASSERT_NE(p12, nullptr);
  BIO* bp = BIO_new_file(utf8Path(root_ / "server.pfx").c_str(), "wb");
  i2d_PKCS12_bio(bp, p12);
  BIO_free(bp);
  PKCS12_free(p12);
  X509_free(x);
  EVP_PKEY_free(k);
  writeFile(root_ / "pfx.pw", pfx_pw);
  writeFile(root_ / "wrong.pw", "Wrong#Pass12");

  const Values pfx = {{"TlsMode", "pfx"}, {"TlsPfx", utf8Path(root_ / "server.pfx")}, {"TlsSan", "nvr.test"}};
  Values good = pfx, wrong = pfx;
  good["PfxPasswordFile"] = utf8Path(root_ / "pfx.pw");
  wrong["PfxPasswordFile"] = utf8Path(root_ / "wrong.pw");
  const Outcome ok = runOne("TlsMode", good);
  EXPECT_EQ(ok.code, 0) << ok.dump();
  const Outcome bad = runOne("TlsMode", wrong);
  EXPECT_EQ(bad.code, 1);
  EXPECT_TRUE(bad.hasError("TlsPfx")) << bad.dump();
  EXPECT_EQ(bad.text.find("Wrong#Pass12"), std::string::npos);
  EXPECT_EQ(ok.text.find(pfx_pw), std::string::npos);
}

TEST_F(ValidateSetup, LogLevelDebugIsWarning) {
  const Outcome r = runOne("LogLevel", {{"LogLevel", "debug"}});
  EXPECT_EQ(r.code, 0) << r.dump();
  EXPECT_TRUE(r.has("LogLevel", "warn")) << r.dump();
}

TEST_F(ValidateSetup, KeysOutsideScopeAreNotChecked) {
  Values bad = {{"InstallType", "cluster"}, {"ApiPort", "80"}, {"LogLevel", "trace"}, {"MgmtIps", ""}};
  const Outcome r = runOne("LogLevel", bad);
  EXPECT_TRUE(r.hasError("LogLevel"));
  for (const auto& i : r.items) EXPECT_EQ(i.key, "LogLevel") << r.dump();
  const Outcome none = runOne("MediaPort", bad);
  EXPECT_EQ(none.code, 0) << none.dump();
  for (const auto& i : none.items) EXPECT_EQ(i.key, "MediaPort") << none.dump();
}

TEST_F(ValidateSetup, ArgumentErrorsAreTwoWithoutResultFile) {
  const fs::path in = root_ / "in.json", out = root_ / "out.json";
  writeFile(in, nlohmann::json(v_).dump());
  const std::string i = utf8Path(in), o = utf8Path(out);
  const std::vector<std::vector<std::string>> bad = {
      {}, {i}, {i, "--out"}, {i, "-o", o}, {"--out", o}, {i, "--out", o, "extra"}, {utf8Path(root_ / "none.json"), "--out", o}};
  for (const auto& args : bad) {
    EXPECT_EQ(runValidateSetup(args), 2);
    EXPECT_FALSE(fs::exists(out));
  }
  for (const char* text : {"not json", "[1,2]", "{\"ApiPort\": [1]}"}) {
    writeFile(in, text);
    EXPECT_EQ(runValidateSetup({i, "--out", o}), 2) << text;
    EXPECT_FALSE(fs::exists(out)) << text;
  }
}
