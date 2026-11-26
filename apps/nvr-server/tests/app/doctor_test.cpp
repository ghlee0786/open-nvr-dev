// nvr-server --doctor 의 원격 데스크톱 점검(인증 기준 V12 · D5): 값 → 판정은 플랫폼 무관이라 여기서 모두 본다.
// Windows 레지스트리 조회 자체(doctor_win.cpp)는 Windows 빌드에서만 컴파일된다.
#include <gtest/gtest.h>

#include "app/doctor.h"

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

TEST(DoctorCommand, ExitCodeFollowsRemoteDesktopProbe) {
  // 이 PC 의 실제 조회 결과에 따라 종료 코드가 정해진다 — fail 은 인증 구성에서만.
  Config cfg;
  cfg.product.profile = "certified";
  const auto item = judgeRemoteDesktop(probeRemoteDesktop(), true);
  EXPECT_EQ(runDoctorCommand(cfg, {"--json"}), item.result == "fail" ? 1 : 0);
  cfg.product.profile = "standard";
  EXPECT_EQ(runDoctorCommand(cfg, {}), 0);
}
