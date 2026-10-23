#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

#include <asio.hpp>

#include "support/test_support.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <signal.h>
#include <unistd.h>
#endif

using namespace nvr::test;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

std::string readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void setEnv(const char* k, const std::string& v) {
#ifdef _WIN32
  _putenv_s(k, v.c_str());
#else
  if (v.empty()) unsetenv(k);
  else setenv(k, v.c_str(), 1);
#endif
}

// 시험 동안만 환경 변수를 바꾼다.
struct ScopedEnv {
  const char* key;
  std::string old;
  ScopedEnv(const char* k, const std::string& v) : key(k) {
    if (const char* o = std::getenv(k)) old = o;
    setEnv(k, v);
  }
  ~ScopedEnv() { setEnv(key, old); }
};

int currentPid() {
#ifdef _WIN32
  return static_cast<int>(GetCurrentProcessId());
#else
  return static_cast<int>(getpid());
#endif
}

bool processGone(int pid, std::chrono::milliseconds timeout) {
#ifdef _WIN32
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
  if (!h) return true;
  DWORD r = WaitForSingleObject(h, static_cast<DWORD>(timeout.count()));
  CloseHandle(h);
  return r == WAIT_OBJECT_0;
#else
  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (::kill(pid, 0) == -1 && errno == ESRCH) return true;
    std::this_thread::sleep_for(20ms);
  }
  return false;
#endif
}

#ifdef _WIN32
const fs::path kShell = std::getenv("ComSpec") ? std::getenv("ComSpec") : "C:\\Windows\\System32\\cmd.exe";
const std::vector<std::string> kShellArgs = {"/c", "echo out-line & echo err-line 1>&2 & echo env=%NVR_TEST_VALUE% & exit 3"};
#else
const fs::path kShell = "/bin/sh";
const std::vector<std::string> kShellArgs = {"-c", "echo out-line; echo err-line 1>&2; echo env=$NVR_TEST_VALUE; exit 3"};
#endif

void writePidAndSleep() {
  const char* dir = std::getenv("NVR_TEST_PID_DIR");
  ASSERT_NE(dir, nullptr);
  std::ofstream(fs::path(dir) / (std::to_string(currentPid()) + ".pid")) << currentPid();
  std::this_thread::sleep_for(60s);
}

std::vector<std::string> helperArgs(const char* name) {
  return {"--gtest_also_run_disabled_tests", std::string("--gtest_filter=ProcessHelper.") + name};
}

}  // namespace

// ---------------------------------------------------------------- nvr-deps

TEST(NvrDeps, FindsDepsAndTools) {
  fs::path deps = findNvrDeps();
  EXPECT_TRUE(fs::is_directory(deps)) << deps;
  EXPECT_TRUE(fs::is_regular_file(mediamtxExe()));
  EXPECT_TRUE(fs::is_regular_file(ffmpegExe()));
}

TEST(NvrDeps, SearchRules) {
  TempDir t;
  fs::path deep = t.path() / "a" / "b" / "c" / "d" / "e" / "f" / "g";
  fs::create_directories(deep);
  fs::create_directories(t.path() / "a" / "b" / "nvr-deps");
  // 위로 올라가며 찾는다.
  EXPECT_EQ(findNvrDepsFrom("", {deep}), t.path() / "a" / "b" / "nvr-deps");
  // 환경 변수가 가리키는 폴더가 있으면 그것이 먼저다.
  EXPECT_EQ(findNvrDepsFrom(t.path().string(), {deep}), t.path());
}

TEST(NvrDeps, MissingDepsMessageIsClear) {
  TempDir t;
  fs::path deep = t.path() / "1" / "2" / "3" / "4" / "5" / "6" / "7";
  fs::create_directories(deep);
  try {
    findNvrDepsFrom(utf8Path(t.path() / u8"없는-폴더"), {deep});
    FAIL() << "예외가 나야 한다";
  } catch (const std::runtime_error& e) {
    std::string msg = e.what();
    EXPECT_NE(msg.find("nvr-deps 폴더를 찾지 못했다"), std::string::npos) << msg;
    EXPECT_NE(msg.find("NVR_DEPS"), std::string::npos) << msg;
    EXPECT_NE(msg.find(utf8Path(deep)), std::string::npos) << msg;
  }
}

TEST(NvrDeps, TestCameraFailsClearlyWithoutTools) {
  TempDir empty_deps;  // nvr-deps 처럼 보이지만 아무것도 없는 폴더
  ScopedEnv env("NVR_DEPS", empty_deps.path().string());
  try {
    TestCamera cam({});
    FAIL() << "예외가 나야 한다";
  } catch (const std::runtime_error& e) {
    std::string msg = e.what();
    EXPECT_NE(msg.find("실행 파일이 없다"), std::string::npos) << msg;
    EXPECT_NE(msg.find(utf8Path(empty_deps.path())), std::string::npos) << msg;
  }
  EXPECT_THROW(mediamtxExe(), std::runtime_error);
}

// ---------------------------------------------------------------- 포트 · 임시 폴더

TEST(AllocatePort, NeverRepeatsAndIsBindable) {
  std::set<uint16_t> seen;
  for (int i = 0; i < 300; ++i) {
    uint16_t p = allocatePort();
    EXPECT_NE(p, 0);
    EXPECT_TRUE(seen.insert(p).second) << "중복 포트 " << p;
  }
  asio::io_context io;
  asio::ip::tcp::acceptor a(io, {asio::ip::make_address_v4("127.0.0.1"), allocatePort()});
  EXPECT_TRUE(a.is_open());
}

TEST(TempDir, RemovedOnDestruction) {
  fs::path p;
  {
    TempDir t;
    p = t.path();
    EXPECT_TRUE(fs::is_directory(p));
    std::ofstream(p / "x.txt") << "x";
    fs::create_directories(p / "sub");
  }
  EXPECT_FALSE(fs::exists(p));
}

// ---------------------------------------------------------------- Process

TEST(Process, CapturesOutputEnvAndExitCode) {
  TempDir t;
  fs::path log = t.path() / "out.log";
  {
    Process p(kShell, kShellArgs, log, {{"NVR_TEST_VALUE", "value-42"}});
    auto rc = p.wait(10000);
    ASSERT_TRUE(rc.has_value());
    EXPECT_EQ(*rc, 3);
    EXPECT_FALSE(p.running());
  }
  std::string out = readFile(log);
  EXPECT_NE(out.find("out-line"), std::string::npos) << out;
  EXPECT_NE(out.find("err-line"), std::string::npos) << out;
  EXPECT_NE(out.find("env=value-42"), std::string::npos) << out;
}

TEST(Process, BadExecutableThrows) {
  TempDir t;
  EXPECT_THROW(Process(t.path() / u8"없는-프로그램.exe", {}), std::runtime_error);
}

// 자식(SpawnAndSleep)이 손자(Sleep)를 띄운 뒤 kill 하면 둘 다 끝나야 한다.
TEST(Process, KillTerminatesProcessTree) {
  TempDir t;
  Process p(currentExecutable(), helperArgs("DISABLED_SpawnAndSleep"), t.path() / "helper.log",
            {{"NVR_TEST_PID_DIR", t.path().string()}});
  std::vector<int> pids;
  auto deadline = std::chrono::steady_clock::now() + 20s;
  while (pids.size() < 2 && std::chrono::steady_clock::now() < deadline) {
    pids.clear();
    for (const auto& e : fs::directory_iterator(t.path()))
      if (e.path().extension() == ".pid") pids.push_back(std::stoi(e.path().stem().string()));
    std::this_thread::sleep_for(50ms);
  }
  ASSERT_EQ(pids.size(), 2u) << readFile(t.path() / "helper.log");
  EXPECT_TRUE(p.running());
  p.kill();
  EXPECT_FALSE(p.running());
  for (int pid : pids) EXPECT_TRUE(processGone(pid, 10s)) << "남은 프로세스 " << pid;
}

TEST(Process, DestructorKills) {
  TempDir t;
  int pid = 0;
  {
    Process p(currentExecutable(), helperArgs("DISABLED_Sleep"), {}, {{"NVR_TEST_PID_DIR", t.path().string()}});
    pid = p.pid();
    EXPECT_FALSE(p.wait(300).has_value());
  }
  EXPECT_TRUE(processGone(pid, 10s));
}

TEST(ProcessHelper, DISABLED_Sleep) { writePidAndSleep(); }

TEST(ProcessHelper, DISABLED_SpawnAndSleep) {
  Process child(currentExecutable(), helperArgs("DISABLED_Sleep"));
  writePidAndSleep();
}

// ---------------------------------------------------------------- TestCamera

namespace {
void expectReady(const TestCamera& cam, const char* rtpmap) {
  for (const auto& url : {cam.mainUrl(), cam.subUrl()}) {
    RtspReply r = rtspDescribe(url);
    EXPECT_EQ(r.status, 200) << url << "\n" << r.headers;
    EXPECT_NE(r.body.find(rtpmap), std::string::npos) << r.body;
  }
}
}  // namespace

TEST(TestCamera, H264MainAndSubReady) {
  TestCamera cam({});
  EXPECT_EQ(cam.mainUrl(), "rtsp://127.0.0.1:" + std::to_string(cam.rtspPort()) + "/main");
  EXPECT_EQ(cam.subUrl(), "rtsp://127.0.0.1:" + std::to_string(cam.rtspPort()) + "/sub");
  expectReady(cam, "H264/90000");
}

TEST(TestCamera, H265MainAndSubReady) {
  TestCameraOptions o;
  o.codec = nvr::Codec::H265;
  TestCamera cam(o);
  expectReady(cam, "H265/90000");
}

TEST(TestCamera, RequiresCredentialsWhenUserSet) {
  TestCameraOptions o;
  o.user = "nvr";
  o.password = "p@ss#w0rd!";  // mediamtx 는 자격 증명에 일부 문자(: 공백 따옴표 등)를 받지 않는다
  TestCamera cam(o);
  EXPECT_EQ(rtspDescribe(cam.mainUrl()).status, 401);
  // 틀린 자격 증명에는 mediamtx 가 약 2초 쉬고 401 을 준다(무차별 대입 방지).
  EXPECT_EQ(rtspDescribe(cam.mainUrl(), "nvr", "wrong", 6000).status, 401);
  EXPECT_EQ(rtspDescribe(cam.mainUrl(), o.user, o.password).status, 200);
  EXPECT_EQ(rtspDescribe(cam.subUrl(), o.user, o.password).status, 200);
}

TEST(TestCamera, StopAndRestartPublishers) {
  TestCamera cam({});
  cam.stopPublishers();
  int st = 0;
  auto deadline = std::chrono::steady_clock::now() + 10s;
  while (std::chrono::steady_clock::now() < deadline && (st = rtspDescribe(cam.mainUrl()).status) == 200)
    std::this_thread::sleep_for(100ms);
  EXPECT_EQ(st, 404);
  cam.startPublishers();
  EXPECT_EQ(rtspDescribe(cam.mainUrl()).status, 200);
}

TEST(TestCamera, TwoCamerasUseDifferentPorts) {
  TestCamera a({}), b({});
  EXPECT_NE(a.rtspPort(), b.rtspPort());
  EXPECT_EQ(rtspDescribe(a.subUrl()).status, 200);
  EXPECT_EQ(rtspDescribe(b.subUrl()).status, 200);
}
