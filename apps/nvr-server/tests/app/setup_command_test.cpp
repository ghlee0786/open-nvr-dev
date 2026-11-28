// nvr-server --setup --answers(PRD R22.13 · R22.12 새 설치 PostInstall) — 설치판의 값(평평한 JSON)을 --validate-setup 과 같은
// 검사로 본 뒤 nvr-server.json 에 적용한다. 관리자 비밀번호는 파일로만 오가고 설정 파일 · 결과에 남지 않는다.
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

#include "app/setup_command.h"
#include "cluster/join_token.h"
#include "db/database.h"
#include "db/repos.h"
#include "nvrstore/recindex.h"
#include "onvif/camera_scope.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using nlohmann::json;
using namespace nvr::server;

namespace {

constexpr char kPw[] = "Setup#2026strong!";

std::string u8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

std::string slurp(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

class Setup : public ::testing::Test {
 protected:
  void SetUp() override {
    data_ = tmp_.path() / "data";
    config_ = tmp_.path() / "nvr-server.json";
    pw_ = tmp_.path() / "admin-pw.in";
    std::ofstream(pw_, std::ios::binary) << kPw;
    values_ = {{"Scope", "*"},
               {"InstallType", "single"},
               {"Profile", "certified"},
               {"DataDir", u8(data_)},
               {"Volume1", u8(tmp_.path() / "vol1") + ";10%"},
               {"RetentionDays", "30"},
               {"ApiPort", std::to_string(nvr::test::allocatePort())},
               {"MediaPort", std::to_string(nvr::test::allocatePort())},
               {"PeerPort", std::to_string(nvr::test::allocatePort())},
               {"Firewall", "1"},
               {"TlsMode", "csr"},  // self 는 키 저장소를 열어 인증서를 만든다 — 통합 시험 SetupUpgrade 가 본다(pem · pfx 는 파일이 필요)
               {"AdminUser", "opsadmin"},
               {"AdminPasswordFile", u8(pw_)},
               {"AdminMustChange", "1"},
               {"KeyProvider", "dpapi-machine"},
               {"NtpServers", "time.a.example, time.b.example"},
               {"MgmtIps", "192.168.10.5"},
               {"LogLevel", "info"}};
  }

  int run(json* out = nullptr) {
    const fs::path answers = tmp_.path() / "answers.json";
    std::ofstream(answers, std::ios::binary | std::ios::trunc) << values_.dump();
    std::ostringstream os;
    const int rc = app::runSetupCommand(config_, answers, os);
    if (out) *out = json::parse(os.str(), nullptr, false);
    return rc;
  }

  json config() { return json::parse(slurp(config_), nullptr, false); }

  nvr::test::TempDir tmp_;
  fs::path data_, config_, pw_;
  json values_;
};

}  // namespace

// 값을 nvr-server.json 의 키로 옮긴다. 운영자가 준 관리자 비밀번호 파일은 읽고 지운 뒤 <data>/admin-password.txt 로 넘긴다
// (서버가 첫 시동에 첫 관리자를 만들고 지운다). 설정 파일에는 비밀번호가 없다.
TEST_F(Setup, WritesConfigKeysAndHandsThePasswordOverByFile) {
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  const json c = config();
  ASSERT_TRUE(c.is_object()) << slurp(config_);
  EXPECT_EQ(c["product"]["profile"], "certified");
  EXPECT_EQ(c["cluster"]["role"], "member");
  EXPECT_EQ(c["data_dir"], u8(data_));
  ASSERT_EQ(c["volumes"].size(), 1u);
  EXPECT_EQ(c["volumes"][0]["path"], u8(tmp_.path() / "vol1"));
  EXPECT_EQ(c["api_port"], std::stoi(values_["ApiPort"].get<std::string>()));
  EXPECT_EQ(c["media_port"], std::stoi(values_["MediaPort"].get<std::string>()));
  EXPECT_EQ(c["bootstrap"]["admin_username"], "opsadmin");
  EXPECT_EQ(c["bootstrap"]["mgmt_ips"], json::array({"192.168.10.5"}));
  EXPECT_EQ(c["key_store"]["provider"], "dpapi-machine");
  EXPECT_EQ(c["time"]["ntp_servers"], json::array({"time.a.example", "time.b.example"}));
  EXPECT_EQ(c["log"]["level"], "info");
  EXPECT_FALSE(c.contains("bootstrap_admin_password"));
  EXPECT_EQ(slurp(config_).find(kPw), std::string::npos);
  EXPECT_EQ(r.dump().find(kPw), std::string::npos);
  EXPECT_FALSE(fs::exists(pw_)) << "받은 비밀번호 파일을 지우지 않았다";
  EXPECT_EQ(slurp(data_ / "admin-password.txt"), kPw);
  EXPECT_FALSE(fs::exists(data_ / "bootstrap-admin-password.txt"));
}

// 검사가 하나라도 error 면 아무것도 바꾸지 않고 1 — 설정 파일 · 비밀번호 파일 · 데이터 폴더 모두 그대로.
TEST_F(Setup, AnyErrorChangesNothing) {
  values_["ApiPort"] = "80";
  json r;
  EXPECT_EQ(run(&r), 1);
  bool error = false;
  for (const auto& i : r["items"]) error = error || i["result"] == "error";
  EXPECT_TRUE(error) << r.dump(2);
  EXPECT_FALSE(fs::exists(config_));
  EXPECT_TRUE(fs::exists(pw_));
  EXPECT_FALSE(fs::exists(data_ / "admin-password.txt"));
}

// 있던 설정 파일의 다른 키(site 등)는 그대로 둔다. 증인은 볼륨 · 사용자가 없다 — 비밀번호 파일을 만들지 않는다.
TEST_F(Setup, WitnessKeepsOtherKeysAndHasNoAdmin) {
  std::ofstream(config_, std::ios::binary) << R"({"site":{"name":"관제 1"},"log":{"dir":"D:/logs"}})";
  values_["InstallType"] = "witness";
  values_.erase("Volume1");
  values_.erase("AdminPasswordFile");
  values_["NodeName"] = "witness-1";
  values_["Peers"] = "nvr-a:7444";  // 증인 · 합류 노드는 첫 노드 주소 · auto_failback 이 필수
  values_["AutoFailback"] = "0";
  const fs::path token = tmp_.path() / "join-token.txt";  // 증인 · 합류 노드는 조인 토큰 파일이 필수
  std::ofstream(token, std::ios::binary) << "nvrj1.e30";  // 빈 토큰 — 설정은 쓰고 합류 단계(J3)에서 멈춘다
  values_["JoinTokenFile"] = u8(token);
  json r;
  ASSERT_EQ(run(&r), 1) << r.dump(2);
  EXPECT_EQ(r["error"], "조인 토큰을 읽지 못했다") << r.dump(2);
  EXPECT_FALSE(fs::exists(token));  // 토큰 파일은 읽고 지운다
  const json c = config();
  EXPECT_EQ(c["site"]["name"], "관제 1");
  EXPECT_EQ(c["log"]["dir"], "D:/logs");
  EXPECT_EQ(c["log"]["level"], "info");
  EXPECT_EQ(c["cluster"]["role"], "witness");
  EXPECT_EQ(c["node"]["name"], "witness-1");
  EXPECT_FALSE(c.contains("volumes"));
  EXPECT_FALSE(fs::exists(data_ / "bootstrap-admin-password.txt"));
  EXPECT_FALSE(fs::exists(data_ / "admin-password.txt"));
}

// 비밀번호 파일이 없으면 일회용 비밀번호(16자 이상 · 대소문자 · 숫자 · 기호)를 만들어 <data>/bootstrap-admin-password.txt 에 둔다
// (첫 로그인 때 바꾼다 — 운영자가 읽고 지운다, --doctor 가 남은 파일을 알린다).
TEST_F(Setup, NoPasswordFileMakesAOneTimePassword) {
  values_.erase("AdminPasswordFile");
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  const std::string one = slurp(data_ / "bootstrap-admin-password.txt");
  EXPECT_GE(one.size(), 16u);
  auto has = [&](auto pred) { return std::any_of(one.begin(), one.end(), [&](char ch) { return pred(static_cast<unsigned char>(ch)); }); };
  EXPECT_TRUE(has(::isupper) && has(::islower) && has(::isdigit) && has(::ispunct)) << one;
  EXPECT_FALSE(fs::exists(data_ / "admin-password.txt"));
  EXPECT_EQ(r.dump().find(one), std::string::npos);
}

// 서버 첫 시동이 쓰는 비밀번호: admin-password.txt(운영자가 준 것)는 읽고 지운다, 없으면 bootstrap-admin-password.txt(일회용)는
// 읽기만 한다(운영자가 첫 로그인에 쓴다). 둘 다 없으면 빈 값.
TEST(SetupBootstrap, ServerTakesThePasswordFile) {
  nvr::test::TempDir tmp;
  EXPECT_EQ(app::takeBootstrapPassword(tmp.path()), "");
  std::ofstream(tmp.path() / "bootstrap-admin-password.txt", std::ios::binary) << "one-time";
  EXPECT_EQ(app::takeBootstrapPassword(tmp.path()), "one-time");
  EXPECT_TRUE(fs::exists(tmp.path() / "bootstrap-admin-password.txt"));
  std::ofstream(tmp.path() / "admin-password.txt", std::ios::binary) << "\xEF\xBB\xBF" << kPw << "\r\n";
  EXPECT_EQ(app::takeBootstrapPassword(tmp.path()), kPw);  // 검사와 같은 규칙으로 BOM · 앞뒤 공백 · 줄바꿈을 뺀다(리뷰 dba1 M2)
  EXPECT_FALSE(fs::exists(tmp.path() / "admin-password.txt"));
}

// --setup 2장: 대역 · 볼륨 할당은 설정 파일의 bootstrap 키 · volumes[].max_use_pct 로 적고(서버가 첫 시동에 적용), 할당 % 는
// 볼륨 한도 범위(50~99)로 자른다. 대역은 정규형 CIDR 목록.
TEST_F(Setup, WritesCidrsAndVolumeAllocationForFirstStart) {
  values_["CameraCidrs"] = "192.168.20.0/24, 10.1.0.0/16";
  values_["ClientCidrs"] = "192.168.10.0/24";
  values_["Volume1"] = u8(tmp_.path() / "vol1") + ";90%";
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  const json c = config();
  EXPECT_EQ(c["bootstrap"]["camera_subnets"], json::array({"192.168.20.0/24", "10.1.0.0/16"}));
  EXPECT_EQ(c["bootstrap"]["client_cidrs"], json::array({"192.168.10.0/24"}));
  EXPECT_EQ(c["volumes"][0]["max_use_pct"], 90);
}

// 서버 첫 시동(Active · 사용자 0)의 적용: settings.camera_subnets · netfilter(allow — 클라이언트 대역 + 관리 단말 IP + 루프백,
// 루프백은 설치판의 상태 확인용) · 볼륨 한도. 사용자가 이미 있으면(첫 시동이 아니면) 아무것도 바꾸지 않는다.
TEST(SetupFirstStart, AppliesBootstrapSettingsOnlyOnTheFirstStart) {
  nvr::test::TempDir tmp;
  auto db = db::Database::open(tmp.path() / "nvr.db");
  auto index = nvr::store::RecIndex::open(tmp.path() / "recindex.db");
  const fs::path vol = tmp.path() / "vol1";
  const int64_t vid = index->ensureVolume(vol, "record");
  app::Config cfg;
  cfg.data_dir = tmp.path();
  cfg.volumes = {vol};
  cfg.volume_max_use_pct = {90};
  cfg.bootstrap.mgmt_ips = {"192.168.10.5"};
  cfg.bootstrap.camera_subnets = {"192.168.20.0/24"};
  cfg.bootstrap.client_cidrs = {"192.168.10.0/24"};
  ASSERT_TRUE(app::applyFirstStartSettings(cfg, *db, index.get()));

  EXPECT_EQ(onvif::loadCameraSubnets(*db).subnets, std::vector<std::string>{"192.168.20.0/24"});
  const auto nf = db::SettingsRepo(*db).get("netfilter");
  ASSERT_TRUE(nf);
  EXPECT_EQ((*nf)["mode"], "allow");
  std::set<std::string> cidrs;
  for (const auto& e : (*nf)["entries"]) cidrs.insert(e["cidr"].get<std::string>());
  for (const char* want : {"192.168.10.0/24", "192.168.10.5/32", "127.0.0.1/32", "::1/128"})
    EXPECT_TRUE(cidrs.count(want)) << want << " 가 접속 허용 목록에 없다: " << nf->dump();
  for (const auto& v : index->volumes())
    if (v.id == vid) EXPECT_EQ(v.max_use_pct, 90);

  // 클라이언트 대역이 없으면 접속 허용 목록은 그대로(끔)
  nvr::test::TempDir tmp2;
  auto db2 = db::Database::open(tmp2.path() / "nvr.db");
  app::Config bare;
  bare.data_dir = tmp2.path();
  ASSERT_TRUE(app::applyFirstStartSettings(bare, *db2, nullptr));
  EXPECT_FALSE(db::SettingsRepo(*db2).get("netfilter"));

  // 사용자가 있으면 바꾸지 않는다
  nvr::dto::User u;
  u.id = "u1";
  u.username = "someone";
  db::UserRepo(*db2).put(u, std::nullopt);
  bare.bootstrap.camera_subnets = {"10.9.0.0/16"};
  EXPECT_FALSE(app::applyFirstStartSettings(bare, *db2, nullptr));
  EXPECT_TRUE(onvif::loadCameraSubnets(*db2).subnets.empty());
}

// 리뷰 dba1 M2 — 운영자가 준 비밀번호 파일에 BOM · 끝 줄바꿈이 있어도(echo · 메모장) 검사(--validate-setup)와 같은 규칙으로 잘라
// 넘긴다 — 검사는 통과하고 실제 비밀번호는 줄바꿈까지라 로그인이 안 되는 일이 없게.
TEST_F(Setup, PasswordFileIsTrimmedLikeTheCheck) {
  std::ofstream(pw_, std::ios::binary | std::ios::trunc) << "\xEF\xBB\xBF" << kPw << " \r\n";
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  EXPECT_EQ(slurp(data_ / "admin-password.txt"), kPw);
}

// 리뷰 dba1 M1 — 첫 로그인 때 비밀번호 변경: 일회용 비밀번호면 늘 강제, 운영자가 비밀번호 파일을 줬으면 AdminMustChange 를 따른다.
TEST_F(Setup, FirstLoginPasswordChangeFollowsAdminMustChange) {
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  EXPECT_EQ(config()["bootstrap"]["admin_must_change"], true);  // 기본 1

  fs::remove(config_);
  fs::remove_all(data_);
  std::ofstream(pw_, std::ios::binary) << kPw;
  values_["AdminMustChange"] = "0";
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  EXPECT_EQ(config()["bootstrap"]["admin_must_change"], false);

  fs::remove(config_);
  fs::remove_all(data_);
  values_.erase("AdminPasswordFile");  // 일회용 — AdminMustChange 0 이어도 바꾸게 한다
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  EXPECT_EQ(config()["bootstrap"]["admin_must_change"], true);
}

// J3 — 합류 노드 · 증인의 --setup: 등록 응답(첫 노드 id · 첫 노드가 아는 피어 · 증인)을 설정 cluster.peers · cluster.witness 로 옮긴다.
// 첫 노드는 토큰 주소로, node_id 가 있는 다른 피어는 그대로, 자기 자신은 빼고, 증인은 주소가 있을 때만.
TEST(SetupJoin, JoinedClusterGoesIntoTheConfig) {
  cluster::JoinToken t;
  t.url = "https://nvr-a:7444";
  cluster::JoinOutcome o;
  o.ok = true;
  o.cluster = {{"node_id", "node-a"},
               {"peers", json::array({{{"node_id", "node-b"}, {"url", "https://nvr-b:7444"}},
                                      {{"node_id", "node-self"}, {"url", "https://me:7444"}},
                                      {{"node_id", ""}, {"url", "https://unknown:7444"}}})},
               {"witness", {{"node_id", "w-1"}, {"url", "https://w:7444"}}}};
  nlohmann::ordered_json c = {{"site", {{"name", "x"}}}, {"cluster", {{"role", "witness"}}}};
  app::applyJoinedCluster(c, t, o, "node-self");
  const json peers = c["cluster"]["peers"];
  ASSERT_EQ(peers.size(), 2u) << peers.dump();
  EXPECT_EQ(peers[0], (json{{"node_id", "node-a"}, {"url", "https://nvr-a:7444"}}));
  EXPECT_EQ(peers[1], (json{{"node_id", "node-b"}, {"url", "https://nvr-b:7444"}}));
  EXPECT_EQ(c["cluster"]["witness"]["node_id"], "w-1");
  EXPECT_EQ(c["cluster"]["role"], "witness");
  EXPECT_EQ(c["site"]["name"], "x");

  o.cluster["witness"] = {{"node_id", ""}, {"url", ""}};
  nlohmann::ordered_json m = nlohmann::ordered_json::object();
  app::applyJoinedCluster(m, t, o, "node-self");
  EXPECT_FALSE(m["cluster"].contains("witness"));
}

// --probe-peer 의 주소: 설치판이 준 주소(host[:port]) — 포트가 없으면 토큰의 포트, 비면 토큰 주소.
TEST(SetupJoin, ProbeAddressDefaultsToTheTokenPort) {
  EXPECT_EQ(app::probeUrl("nvr-a:7500", "https://first:7444"), "https://nvr-a:7500");
  EXPECT_EQ(app::probeUrl("nvr-a", "https://first:7444"), "https://nvr-a:7444");
  EXPECT_EQ(app::probeUrl("", "https://first:7444"), "https://first:7444");
  EXPECT_EQ(app::probeUrl("https://nvr-a:7444", "https://first:9"), "https://nvr-a:7444");
}

// 첫 노드 · 합류 노드 결과에 「합류가 끝나면 첫 노드를 한 번 다시 시작」 안내가 늘 붙는다(첫 노드의 피어 목록은 합류 때에야
// node_id 가 생겨 설정에 들어가고, 하트비트 · 임대 대상은 시작할 때 읽는다).
TEST_F(Setup, HaFirstResultCarriesTheRestartNotice) {
  values_["InstallType"] = "ha-first";
  values_["NodeName"] = "nvr-a";
  values_["Priority"] = "100";  // 이중화 첫 노드는 우선순위 · auto_failback 이 필수(검사)
  values_["AutoFailback"] = "0";
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  ASSERT_TRUE(r.contains("notices")) << r.dump(2);
  bool found = false;
  for (const auto& n : r["notices"]) found = found || n.get<std::string>().find("다시 시작") != std::string::npos;
  EXPECT_TRUE(found) << r.dump(2);
}

// --setup 3장: GB 할당은 쓰지 않는다(볼륨 한도는 % 만) — 결과 notices 에 알리고 max_use_pct 를 적지 않는다. pfx · pem · csr 은
// 「설치 뒤 nvr-server --import-cert」 안내.
TEST_F(Setup, GbAllocationAndNonSelfTlsAreReportedNotApplied) {
  values_["Volume1"] = u8(tmp_.path() / "vol1") + ";10";
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  EXPECT_FALSE(config()["volumes"][0].contains("max_use_pct"));
  std::string all;
  for (const auto& n : r["notices"]) all += n.get<std::string>() + "\n";
  EXPECT_NE(all.find("GB"), std::string::npos) << all;
  EXPECT_NE(all.find("--import-cert"), std::string::npos) << all;
}

// RetentionDays → bootstrap.retention_days, 첫 시동이 settings.recording_defaults{retention_days} 로 적용(새 카메라 기본값).
TEST_F(Setup, RetentionDaysBecomesTheNewCameraDefault) {
  values_["RetentionDays"] = "45";
  json r;
  ASSERT_EQ(run(&r), 0) << r.dump(2);
  EXPECT_EQ(config()["bootstrap"]["retention_days"], 45);
  nvr::test::TempDir t;
  auto db = db::Database::open(t.path() / "nvr.db");
  app::Config cfg;
  cfg.data_dir = t.path();
  cfg.bootstrap.retention_days = 45;
  ASSERT_TRUE(app::applyFirstStartSettings(cfg, *db, nullptr));
  const auto d = db::SettingsRepo(*db).get("recording_defaults");
  ASSERT_TRUE(d);
  EXPECT_EQ((*d)["retention_days"], 45);
}
