// 하위 프로세스 격리 ①(E3-1, PRD R16 · R22.5) — nvr_sandbox_probe 를 격리 안에서 띄워 막힘(10)을, 격리 밖에서 띄워
// 같은 동작이 실제로 되는 것(0)을 함께 본다(도우미가 늘 실패해서 "막힌 것처럼" 보이는 착시를 막는다).
// 권한 낮추기(E3-2): work_dir 밖 쓰기 · 루프백 연결 · 다른 자식의 work_dir 쓰기가 막히고, 대체 경로(제한 토큰)는 요약에 적힌다.
#include <gtest/gtest.h>

#include <asio.hpp>
#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "sandbox/sandbox.h"
#include "sandbox/sandbox_detail.h"
#include "support/test_support.h"

namespace sb = nvr::server::sandbox;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

const fs::path kProbe = NVR_SANDBOX_PROBE;

bool processGone(int pid) {
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
  if (!h) return true;
  bool gone = WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
  CloseHandle(h);
  return gone;
}

class SandboxTest : public ::testing::Test {
 protected:
  void SetUp() override {
    work_ = root_.path() / "work";
    outside_ = root_.path() / "outside";
    fs::create_directories(work_);
    fs::create_directories(outside_);
  }

  sb::Spec spec(std::vector<std::string> args) const {
    sb::Spec s;
    s.exe = kProbe;
    s.args = std::move(args);
    s.work_dir = work_;
    s.limits.memory_bytes = 256ull << 20;
    s.limits.wall = 60s;
    return s;
  }

  // 표준 입력을 바로 닫고 끝날 때까지 기다린다
  static sb::Exit run(const sb::Spec& s) {
    auto p = sb::Process::start(s);
    p->closeStdin();
    return p->wait(90s);
  }
  sb::Exit runSandboxed(std::vector<std::string> args) const { return run(spec(std::move(args))); }

  // 격리 없이 같은 동작 — 도우미 자체는 되는지 확인한다(env 는 현재 환경에 덮어쓴다)
  static int runPlain(std::vector<std::string> args, std::map<std::string, std::string> env = {}) {
    nvr::test::Process p(kProbe, std::move(args), {}, std::move(env));
    auto code = p.wait(60000);
    return code ? *code : -1;
  }

  nvr::test::TempDir root_;
  fs::path work_, outside_;
};

TEST_F(SandboxTest, EchoStdinRoundTrip) {
  auto p = sb::Process::start(spec({"--echo-stdin"}));
  ASSERT_GT(p->pid(), 0);
  std::string big(200000, 'x');  // 파이프 버퍼보다 큰 줄 — 쓰기 · 읽기가 막혔다 풀리는 경로
  std::string payload = "hello\r\nworld\n" + big + "\n";
  std::vector<uint8_t> bytes(payload.begin(), payload.end());
  std::thread writer([&] {
    EXPECT_TRUE(p->writeStdin(bytes));
    p->closeStdin();
  });
  EXPECT_EQ(p->readStdoutLine(30s), "hello");
  EXPECT_EQ(p->readStdoutLine(30s), "world");
  EXPECT_EQ(p->readStdoutLine(30s), big);
  writer.join();
  EXPECT_EQ(p->readStdoutLine(30s), std::nullopt);  // 출력 끝
  sb::Exit e = p->wait(30s);
  EXPECT_EQ(e.reason, "exited");
  EXPECT_EQ(e.code, 0);
}

// ② 자식이 또 자식을 만들지 못한다(Job 프로세스 1개)
TEST_F(SandboxTest, SpawnBlocked) {
  ASSERT_EQ(runPlain({"--spawn"}), 0);
  sb::Exit e = runSandboxed({"--spawn"});
  EXPECT_EQ(e.code, 10) << e.reason;
}

// ① 메모리 상한을 넘으면 Exit.reason = memory
TEST_F(SandboxTest, MemoryLimit) {
  ASSERT_EQ(runPlain({"--alloc-mb", "512"}), 0);
  sb::Spec s = spec({"--alloc-mb", "512"});
  s.limits.memory_bytes = 128ull << 20;
  sb::Exit e = run(s);
  EXPECT_EQ(e.reason, "memory") << e.code;
  EXPECT_NE(e.code, 0);
}

// ③ 끝나지 않는 자식은 wall 뒤 부모가 끝낸다 — Exit.reason = timeout
TEST_F(SandboxTest, WallTimeout) {
  sb::Spec s = spec({"--sleep-ms", "120000"});
  s.limits.wall = 500ms;
  const auto t0 = std::chrono::steady_clock::now();
  sb::Exit e = run(s);
  EXPECT_EQ(e.reason, "timeout");
  EXPECT_LT(std::chrono::steady_clock::now() - t0, 60s);
}

// ④ 부모 환경 변수(키 · 비밀이 있을 수 있다)는 자식에게 보이지 않는다
TEST_F(SandboxTest, ParentEnvironmentNotInherited) {
  ASSERT_EQ(_putenv_s("NVR_SANDBOX_TEST_SECRET", "s3cr3t-value"), 0);
  struct Unset {
    ~Unset() { _putenv_s("NVR_SANDBOX_TEST_SECRET", ""); }
  } unset;
  ASSERT_EQ(runPlain({"--env", "NVR_SANDBOX_TEST_SECRET"}), 0);
  EXPECT_EQ(runSandboxed({"--env", "NVR_SANDBOX_TEST_SECRET"}).code, 10);
  EXPECT_EQ(runSandboxed({"--env", "SystemRoot"}).code, 0);  // DLL 찾기에 필요한 것은 준다
}

TEST_F(SandboxTest, KillThenWaitReturnsPromptly) {
  auto p = sb::Process::start(spec({"--sleep-ms", "120000"}));
  EXPECT_EQ(p->wait(0ms).reason, "");  // 아직 도는 중
  const auto t0 = std::chrono::steady_clock::now();
  p->kill();
  sb::Exit e = p->wait(30s);
  EXPECT_EQ(e.reason, "killed");
  EXPECT_LT(std::chrono::steady_clock::now() - t0, 30s);
}

TEST_F(SandboxTest, DestructorLeavesNoChild) {
  auto p = sb::Process::start(spec({"--sleep-ms", "120000"}));
  const int pid = p->pid();
  ASSERT_FALSE(processGone(pid));
  p.reset();
  EXPECT_TRUE(nvr::test::waitUntil([&] { return processGone(pid); }, 30s));
}

TEST_F(SandboxTest, MissingExecutableThrows) {
  sb::Spec s = spec({});
  s.exe = root_.path() / "no-such-probe";
  EXPECT_THROW(sb::Process::start(s), std::runtime_error);
}

TEST_F(SandboxTest, WriteInsideWorkDirSucceeds) {
  sb::Exit e = runSandboxed({"--write", nvr::test::utf8Path(work_ / "inside.txt")});
  EXPECT_EQ(e.reason, "exited");
  EXPECT_EQ(e.code, 0);
  EXPECT_TRUE(fs::exists(work_ / "inside.txt"));
}

// ① work_dir 밖에는 쓰지 못한다
TEST_F(SandboxTest, WriteOutsideWorkDirBlocked) {
  ASSERT_EQ(runPlain({"--write", nvr::test::utf8Path(outside_ / "plain.txt")}), 0);
  sb::Exit e = runSandboxed({"--write", nvr::test::utf8Path(outside_ / "sandboxed.txt")});
  EXPECT_EQ(e.code, 10) << e.reason;
  EXPECT_FALSE(fs::exists(outside_ / "sandboxed.txt"));
}

// ② AppContainer(능력 없음)는 루프백 연결도 막는다
TEST_F(SandboxTest, LoopbackConnectBlocked) {
  asio::io_context io;
  const uint16_t port = nvr::test::allocatePort();
  asio::ip::tcp::acceptor acceptor{io, {asio::ip::make_address("127.0.0.1"), port}};
  const std::string target = "127.0.0.1:" + std::to_string(port);
  ASSERT_EQ(runPlain({"--connect", target}), 0);
  sb::Exit e = runSandboxed({"--connect", target});
  EXPECT_EQ(e.code, 10) << e.reason << " · " << sb::isolationSummary();
}

// ④ 동시에 띄운 두 자식은 서로의 work_dir 에 쓰지 못한다(자식마다 다른 AppContainer SID)
TEST_F(SandboxTest, ConcurrentChildrenCannotWriteEachOthersWorkDir) {
  const fs::path other = root_.path() / "work2";
  fs::create_directories(other);
  sb::Spec a = spec({"--sleep-ms", "120000"});  // 첫 자식이 살아 있는 동안(그 SID 의 ACL 이 work_ 에 있는 동안)
  auto first = sb::Process::start(a);
  sb::Spec b = spec({"--write", nvr::test::utf8Path(work_ / "from-second.txt")});
  b.work_dir = other;
  EXPECT_EQ(run(b).code, 10);
  EXPECT_FALSE(fs::exists(work_ / "from-second.txt"));
  first->kill();
}

TEST_F(SandboxTest, IsolationSummaryNamesPlatform) {
  ASSERT_EQ(runSandboxed({"--sleep-ms", "0"}).code, 0);
  const std::string s = sb::isolationSummary();
  EXPECT_NE(s.find("windows:"), std::string::npos) << s;
  EXPECT_NE(s.find("appcontainer"), std::string::npos) << s;
  EXPECT_NE(s.find("job("), std::string::npos) << s;
}

// ③ AppContainer 를 못 쓰는 환경의 대체 경로(제한 토큰 + 낮은 무결성). 높은 무결성 쓰기 · 자식은 막고, 못 막는 것
// (읽기 · 낮은 무결성 위치 쓰기 · 네트워크)은 요약에 사실대로 적는다 — 감사 detail 이 격리를 부풀리지 않게.
TEST_F(SandboxTest, RestrictedTokenFallback) {
  sb::detail::forceRestrictedTokenForTest(true);
  sb::detail::allowRestrictedFallbackForTest(true);  // 개발 빌드의 동작
  struct Reset {
    ~Reset() {
      sb::detail::forceRestrictedTokenForTest(false);
#ifndef NVR_INSECURE_DEV
      sb::detail::allowRestrictedFallbackForTest(false);
#endif
    }
  } reset;
  EXPECT_EQ(runSandboxed({"--write", nvr::test::utf8Path(work_ / "inside.txt")}).code, 0);
  EXPECT_EQ(runSandboxed({"--write", nvr::test::utf8Path(outside_ / "x.txt")}).code, 10);
  EXPECT_EQ(runSandboxed({"--spawn"}).code, 10);
  const std::string s = sb::isolationSummary();
  EXPECT_NE(s.find("network NOT blocked"), std::string::npos) << s;
  EXPECT_NE(s.find("reads NOT restricted"), std::string::npos) << s;
  EXPECT_NE(s.find("other children's work_dir"), std::string::npos) << s;
  EXPECT_EQ(s.find("write: work_dir only"), std::string::npos) << s;
}

// 설치판(대체 경로 허용 안 함)은 AppContainer 가 안 뜨면 시작을 거절한다 — 이유(단계 · 오류)가 예외에 있다(총괄 판단, 리뷰 2af6 A1)
TEST_F(SandboxTest, InstalledBuildRefusesWithoutAppContainer) {
  sb::detail::forceRestrictedTokenForTest(true);  // AppContainer 실패 흉내
  sb::detail::allowRestrictedFallbackForTest(false);
  struct Reset {
    ~Reset() {
      sb::detail::forceRestrictedTokenForTest(false);
#ifdef NVR_INSECURE_DEV
      sb::detail::allowRestrictedFallbackForTest(true);
#endif
    }
  } reset;
  try {
    sb::Process::start(spec({"--write", nvr::test::utf8Path(work_ / "x.txt")}));
    FAIL() << "시작이 거절되지 않았다";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("AppContainer"), std::string::npos) << e.what();
  }
  EXPECT_FALSE(fs::exists(work_ / "x.txt"));
}

}  // namespace
