// nvr-server --doctor 의 원격 데스크톱 점검(인증 기준 V12 · D5): 값 → 판정은 플랫폼 무관이라 여기서 모두 본다.
// Windows 레지스트리 조회 자체(doctor_win.cpp)는 Windows 빌드에서만 컴파일된다.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "app/doctor.h"
#include "app/doctor_checks.h"
#include "fake_host_probe.h"
#include "support/test_support.h"

using namespace nvr::server::app;

TEST(DoctorRemoteDesktop, RegistryValueZeroFailsCertifiedAndWarnsStandard) {
  const auto on = remoteDesktopFromRegistry(std::nullopt, 0u);
  ASSERT_TRUE(on.enabled.has_value());
  EXPECT_TRUE(*on.enabled);
  const auto certified = judgeRemoteDesktop(on, true);
  EXPECT_EQ(certified.key, "remote_desktop");
  EXPECT_EQ(certified.result, "fail");
  EXPECT_NE(certified.reason.find("fDenyTSConnections=0"), std::string::npos);
  EXPECT_EQ(judgeRemoteDesktop(on, false).result, "warn");
}

TEST(DoctorRemoteDesktop, RegistryDenyIsOk) {
  const auto off = remoteDesktopFromRegistry(std::nullopt, 1u);
  EXPECT_EQ(judgeRemoteDesktop(off, true).result, "ok");
  EXPECT_EQ(judgeRemoteDesktop(off, false).result, "ok");
}

TEST(DoctorRemoteDesktop, GroupPolicyWinsOverControlValue) {
  EXPECT_EQ(judgeRemoteDesktop(remoteDesktopFromRegistry(1u, 0u), true).result, "ok");
  EXPECT_EQ(judgeRemoteDesktop(remoteDesktopFromRegistry(0u, 1u), true).result, "fail");
}

TEST(DoctorRemoteDesktop, UnreadableWarnsAndNotApplicableIsOk) {
  EXPECT_EQ(judgeRemoteDesktop(remoteDesktopFromRegistry(std::nullopt, std::nullopt), true).result, "warn");
  EXPECT_EQ(judgeRemoteDesktop(RemoteDesktopState{}, true).result, "ok");
}

TEST(DoctorRemoteDesktop, ProcNetTcpListenOnRdpOrVncPort) {
  const std::string head =
      "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n";
  // 3389(0D3D) 수신 대기
  const std::string rdp = head + "   0: 00000000:0D3D 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 1\n";
  // 5901(170D) 수신 대기 — tcp6 표
  const std::string vnc6 =
      head + "   0: 00000000000000000000000000000000:170D 00000000000000000000000000000000:0000 0A 0 0 0 0 0 0 1\n";
  // 3389 이지만 연결됨(01) · 다른 포트 수신 대기(7443 = 1D13)
  const std::string other = head +
                            "   0: 0100007F:0D3D 0100007F:C350 01 00000000:00000000 00:00000000 00000000     0        0 1\n"
                            "   1: 00000000:1D13 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 2\n";

  const auto a = remoteDesktopFromProcNetTcp(rdp, "");
  EXPECT_EQ(judgeRemoteDesktop(a, true).result, "fail");
  EXPECT_NE(a.evidence.find("3389"), std::string::npos);
  EXPECT_EQ(judgeRemoteDesktop(remoteDesktopFromProcNetTcp(head, vnc6), false).result, "warn");
  EXPECT_EQ(judgeRemoteDesktop(remoteDesktopFromProcNetTcp(other, head), true).result, "ok");
  EXPECT_EQ(judgeRemoteDesktop(remoteDesktopFromProcNetTcp("", ""), true).result, "warn");
}

TEST(DoctorCommand, BadArgumentIsUsageError) {
  Config cfg;
  EXPECT_EQ(runDoctorCommand(cfg, {"--bogus"}), 2);
}

// 종료 코드는 항목 가운데 fail 이 하나라도 있으면 1(원격 데스크톱 판정은 이 PC 의 실제 조회 — fail 은 인증 구성에서만).
// R22.2 첫 묶음 점검이 더해져 원격 데스크톱 하나로만 정해지지 않는다 — JSON 의 항목으로 본다.
TEST(DoctorCommand, ExitCodeFollowsFailItems) {
  for (const char* profile : {"certified", "standard"}) {
    Config cfg;
    cfg.product.profile = profile;
    testing::internal::CaptureStdout();
    const int rc = runDoctorCommand(cfg, {"--json"});
    const auto out = nlohmann::json::parse(testing::internal::GetCapturedStdout());
    bool fail = false;
    for (const auto& it : out["items"]) fail = fail || it["result"] == "fail";
    EXPECT_EQ(rc, fail ? 1 : 0) << profile << " " << out.dump();
    const auto& rdp = out["items"].back();
    EXPECT_EQ(rdp["key"], "remote_desktop");
    EXPECT_EQ(rdp["result"], judgeRemoteDesktop(probeRemoteDesktop(), std::string(profile) == "certified").result);
  }
}

// ---- R22.2 첫 묶음(실행 계정 · 폴더 ACL · 금지 설정 · 남은 부트스트랩 비밀 · 암호 모듈) — PRD 2537 계약 items[{key,result,reason}]

namespace {

const std::string kSvc = "NT SERVICE\\open-nvr-server";

// R22.1 표대로 맞춘 호스트 — 모든 점검이 ok.
struct Healthy {
  FakeHostProbe probe;
  DoctorInput in;
  Healthy() {
    probe.account_value = {kSvc, "S-1-5-80-1", false, false, true};
    in.service_account = kSvc;
    in.kc_approved = true;
    in.acl_plan = {{"C:/prog", "Administrators", {{"Administrators", "full"}, {kSvc, "read_execute"}}},
                   {"C:/data", "Administrators", {{"Administrators", "full"}, {kSvc, "modify"}}},
                   {"C:/data/keys", "Administrators", {{kSvc, "modify"}, {"SYSTEM", "full"}}},
                   {"C:/data/logs", "Administrators", {{kSvc, "modify"}, {"Administrators", "read"}}}};
    for (const auto& p : in.acl_plan) probe.acls[p.dir] = FolderAcl{true, false, p.owner, p.entries, 0};
  }
  std::vector<DoctorItem> run() { return runDoctorChecks(in, probe); }
};

const DoctorItem& item(const std::vector<DoctorItem>& r, const std::string& key) {
  for (const auto& c : r)
    if (c.key == key) return c;
  throw std::runtime_error("항목 없음: " + key);
}

}  // namespace

TEST(DoctorChecks, HealthyHostIsOkForEveryCheck) {
  Healthy h;
  const auto r = h.run();
  ASSERT_EQ(r.size(), 8u);
  for (const auto& c : r) EXPECT_EQ(c.result, "ok") << c.key << " " << c.reason;
  EXPECT_EQ(r.front().key, "service_account");
}

TEST(DoctorChecks, ServiceAccountFailsForLocalSystemOrAdminAndWarnsOnConsole) {
  Healthy h;
  h.probe.account_value.local_system = true;
  EXPECT_EQ(item(h.run(), "service_account").result, "fail");
  h.probe.account_value.local_system = false;
  h.probe.account_value.admin = true;
  EXPECT_EQ(item(h.run(), "service_account").result, "fail");
  h.in.console = true;  // 콘솔에서는 서비스 계정을 볼 수 없다
  EXPECT_EQ(item(h.run(), "service_account").result, "warn");
}

TEST(DoctorChecks, KeysAclFailsOtherFoldersWarn) {
  Healthy h;
  // 표 밖 principal(Users) · 표보다 넓은 권한 · 상속 켜짐 · 폴더 없음
  h.probe.acls["C:/data/keys"].entries.push_back({"Users", "read"});
  h.probe.acls["C:/data"].entries[1].access = "full";
  h.probe.acls["C:/prog"].inherits = true;
  h.probe.acls.erase("C:/data/logs");
  const auto r = h.run();
  EXPECT_EQ(item(r, "acl.keys").result, "fail");
  EXPECT_NE(item(r, "acl.keys").reason.find("Users"), std::string::npos);
  EXPECT_NE(item(r, "acl.keys").reason.find("--install-service"), std::string::npos);  // 고칠 방법
  EXPECT_EQ(item(r, "acl.data").result, "warn");
  EXPECT_EQ(item(r, "acl.program").result, "warn");
  EXPECT_NE(item(r, "acl.program").reason.find("상속"), std::string::npos);
  EXPECT_EQ(item(r, "acl.logs").result, "warn");
}

TEST(DoctorChecks, LinuxModeBitsAreJudged) {
  Healthy h;
  h.probe.acls["C:/data/keys"] = FolderAcl{true, false, "nvr", {}, 0750};  // 그룹 읽기 — keys 는 그룹 · other 모두 금지
  h.probe.acls["C:/data"] = FolderAcl{true, false, "nvr", {}, 0755};      // other 쓰기 없음 — ok
  const auto r = h.run();
  EXPECT_EQ(item(r, "acl.keys").result, "fail");
  EXPECT_NE(item(r, "acl.keys").reason.find("0750"), std::string::npos);
  EXPECT_EQ(item(r, "acl.data").result, "ok");
}

TEST(DoctorChecks, ForbiddenConfigBootstrapSecretsAndKcryptoFail) {
  Healthy h;
  h.in.tls_enabled = false;
  h.in.test_mode = true;
  h.in.leftover_files = {"bootstrap-admin-password.txt"};
  h.in.bootstrap_password_in_config = true;
  h.in.kc_approved = false;
  const auto r = h.run();
  EXPECT_EQ(item(r, "forbidden_config").result, "fail");
  EXPECT_NE(item(r, "forbidden_config").reason.find("test_mode"), std::string::npos);
  EXPECT_EQ(item(r, "bootstrap_files").result, "fail");
  EXPECT_NE(item(r, "bootstrap_files").reason.find("bootstrap_admin_password"), std::string::npos);
  EXPECT_EQ(item(r, "kcrypto").result, "fail");
}

// 프로세스: nvr-server --doctor --json 은 PRD 2537 계약 그대로 {"items":[{key,result,reason}]} 한 줄을 내고, 실패가 있으면 1.
TEST(DoctorCommand, ProcessJsonHasFirstBatchAndRemoteDesktopWithoutSecrets) {
  nvr::test::TempDir dir;
  const std::filesystem::path cfg = dir.path() / "nvr-server.json";
  // 남은 부트스트랩 비밀(설정의 bootstrap_admin_password)이 있어 fail 이 하나 이상이다.
  std::ofstream(cfg) << nlohmann::json{{"data_dir", nvr::test::utf8Path(dir.path() / "data")},
                                       {"bootstrap_admin_password", "Boot!pw2026x"}}
                            .dump();
  const auto log = dir.path() / "doctor.out";
  nvr::test::Process p(NVR_SERVER_EXE, {"--config", nvr::test::utf8Path(cfg), "--doctor", "--json"}, log);
  EXPECT_EQ(p.wait(120000).value_or(-1), 1);
  std::ifstream f(log);
  std::string line, all;
  nlohmann::json report;
  while (std::getline(f, line)) {
    all += line + "\n";
    auto j = nlohmann::json::parse(line, nullptr, false);
    if (j.is_object() && j.contains("items")) report = j;
  }
  ASSERT_TRUE(report.is_object()) << all;
  std::vector<std::string> keys;
  for (const auto& it : report["items"]) {
    keys.push_back(it["key"]);
    EXPECT_TRUE(it["result"] == "ok" || it["result"] == "warn" || it["result"] == "fail") << it.dump();
  }
  EXPECT_EQ(keys, (std::vector<std::string>{"service_account", "acl.program", "acl.data", "acl.keys", "acl.logs",
                                            "forbidden_config", "bootstrap_files", "kcrypto", "remote_desktop"}));
  EXPECT_EQ(report["items"][0]["result"], "warn");  // 콘솔 실행
  EXPECT_EQ(report["items"][6]["result"], "fail");  // bootstrap_files
  EXPECT_EQ(report["items"][7]["result"], "ok");    // kcrypto — 자체시험을 지난 프로세스
  EXPECT_EQ(all.find("Boot!pw2026x"), std::string::npos);  // 비밀 값은 싣지 않는다
}
