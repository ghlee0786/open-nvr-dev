// 포트 슬롯 시험. 모두 NVR_DEV_LOCK_DIR 를 임시 폴더로 두어 실제 슬롯(%LOCALAPPDATA%\nvr-dev)을 건드리지 않는다.
// 다른 프로세스와의 배타성은 이 실행 파일을 자식으로 띄워(PortSlotHelper.DISABLED_*) 본다.
#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

#include <asio.hpp>

#include "support/port_slot.h"
#include "support/test_support.h"

using namespace nvr::test;
using namespace nvr::test::slots;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

void setEnv(const char* k, const std::string& v) {
#ifdef _WIN32
  _putenv_s(k, v.c_str());
#else
  if (v.empty()) unsetenv(k);
  else setenv(k, v.c_str(), 1);
#endif
}

struct ScopedEnv {
  const char* key;
  std::string old;
  ScopedEnv(const char* k, const std::string& v) : key(k) {
    if (const char* o = std::getenv(k)) old = o;
    setEnv(k, v);
  }
  ~ScopedEnv() { setEnv(key, old); }
};

fs::path slotFile(const fs::path& locks, int slot) {
  std::ostringstream ss;
  ss << "slot-" << (slot < 10 ? "0" : "") << slot << ".lock";
  return locks / "port-slots" / ss.str();
}

fs::path blockFile(const fs::path& locks, int slot, int block) {
  fs::path p = slotFile(locks, slot);
  return p.replace_filename(p.stem().string() + "-block-" + std::to_string(block) + ".lock");
}

bool inBlock(uint16_t port, int slot, int block) {
  return port >= blockBase(slot, block) && port < blockBase(slot, block) + kBlockSize;
}

// 아래 시험들은 임시 잠금 폴더로 할당 규칙을 보면서 슬롯 0 의 블록 0 · 1 과 슬롯 49 의 블록 전부에서 실제 포트를 bind 한다.
// 실제 잠금 폴더는 그 블록이 비었다고 보므로, 동시에 도는 다른 검사의 시험 프로세스(자기 슬롯 블록이 차면 슬롯 0 블록 0 부터
// 넘어온다)가 같은 포트를 받으면 bind 가 부딪친다(예: ValidateSetup 이 '이미 쓰는 포트' 로 오판). 시험 동안 실제 잠금 폴더에서 그
// 블록을 쥔다 — 실제 lockDir() 을 읽어야 하므로 NVR_DEV_LOCK_DIR 를 바꾸기 전에 부른다.
std::vector<FileLock> holdRealTestBlocks() {
  std::vector<std::pair<int, int>> blocks = {{0, 0}, {0, 1}};
  for (int b = 0; b < kBlocksPerSlot; ++b) blocks.emplace_back(kSlotCount - 1, b);
  return reserveBlocks(lockDir(), blocks, std::chrono::seconds(240));
}

// 자식(DISABLED_HoldSlotAndPort)이 슬롯을 잡고 processAllocator 에서 포트 하나를 받은 뒤 쥔 채로 기다린다.
struct Child {
  Process proc;
  int slot = -1;
  uint16_t port = 0;
};

Child startChild(const fs::path& locks, const fs::path& out, const std::string& port_base = "") {
  Child c{Process(currentExecutable(),
                  {"--gtest_also_run_disabled_tests", "--gtest_filter=PortSlotHelper.DISABLED_HoldSlotAndPort"},
                  out / "child.log",
                  {{"NVR_DEV_LOCK_DIR", locks.string()}, {"NVR_TEST_OUT_DIR", out.string()}, {"NVR_PORT_BASE", port_base}})};
  const fs::path result = out / "held.txt";
  EXPECT_TRUE(waitUntil([&] { return fs::exists(result); })) << "자식이 슬롯을 잡지 못했다";
  std::ifstream(result) >> c.slot >> c.port;
  return c;
}

}  // namespace

TEST(PortSlotHelper, DISABLED_HoldSlotAndPort) {
  const char* out = std::getenv("NVR_TEST_OUT_DIR");
  ASSERT_NE(out, nullptr);
  int slot = -1;
  FileLock lock = acquireSlot(&slot);
  uint16_t port = processAllocator().take();
  const fs::path tmp = fs::path(out) / "held.tmp";
  std::ofstream(tmp) << slot << " " << port;
  fs::rename(tmp, fs::path(out) / "held.txt");  // 부모가 반쯤 쓴 파일을 읽지 않게
  std::this_thread::sleep_for(60s);
}

TEST(PortSlot, LayoutAvoidsExcludedAndDynamicPorts) {
  EXPECT_EQ(slotBase(0), 20000);
  EXPECT_EQ(slotBase(7), 22800);
  EXPECT_EQ(blockBase(7, 0), 22900);
  EXPECT_EQ(blockBase(7, 5), 23150);
  EXPECT_EQ(blockBase(7, kBlocksPerSlot - 1) + kBlockSize, slotBase(8));
  EXPECT_EQ(slotBase(kSlotCount - 1) + kSlotSize - 1, 39999);  // 동적 포트(49152~) · 제외 범위(50000~)보다 아래
}

TEST(PortSlot, LockDirFollowsEnv) {
  TempDir t;
  ScopedEnv env("NVR_DEV_LOCK_DIR", t.path().string());
  EXPECT_EQ(lockDir(), t.path());
}

TEST(PortSlot, EnvPortBase) {
  {
    ScopedEnv env("NVR_PORT_BASE", "22800");
    EXPECT_EQ(envPortBase(), std::optional<uint16_t>(22800));
  }
  {
    ScopedEnv env("NVR_PORT_BASE", "abc");
    EXPECT_EQ(envPortBase(), std::nullopt);
  }
  ScopedEnv env("NVR_PORT_BASE", "");
  EXPECT_EQ(envPortBase(), std::nullopt);
}

TEST(PortSlot, FileLockIsExclusiveAndKeepsFile) {
  TempDir t;
  const fs::path p = slotFile(t.path(), 3);
  {
    auto a = FileLock::tryAcquire(p);
    ASSERT_TRUE(a.has_value());
    EXPECT_FALSE(FileLock::tryAcquire(p).has_value()) << "같은 프로세스의 두 번째 열기도 사용 중이어야 한다";
    FileLock moved = std::move(*a);
    EXPECT_FALSE(FileLock::tryAcquire(p).has_value()) << "옮긴 뒤에도 쥐고 있어야 한다";
  }
  EXPECT_TRUE(fs::exists(p)) << "잠금 파일은 지우지 않는다";
  EXPECT_TRUE(FileLock::tryAcquire(p).has_value());
}

TEST(PortSlot, AcquireSlotSkipsHeldAndFailsWhenFull) {
  TempDir t;
  ScopedEnv env("NVR_DEV_LOCK_DIR", t.path().string());
  std::vector<FileLock> held;
  for (int expect = 1; expect < kSlotCount; ++expect) {
    int s = -1;
    held.push_back(acquireSlot(&s));
    EXPECT_EQ(s, expect);  // 슬롯 0 은 사람이 돌리는 데모 몫이라 기본으로는 잡지 않는다
  }
  try {
    int s = -1;
    acquireSlot(&s);
    FAIL() << "모든 슬롯이 사용 중이면 예외가 나야 한다";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("slot-49.lock"), std::string::npos) << e.what();
  }
  int s = -1;
  FileLock zero = acquireSlot(&s, 0);
  EXPECT_EQ(s, 0);
}

// 자식이 슬롯 · 블록을 쥔 동안 부모는 다른 슬롯 · 블록을 받고, 자식을 kill 하면 그 슬롯 · 블록을 다시 잡을 수 있다.
TEST(PortSlot, ChildProcessHoldsUntilKilled) {
  const auto real = holdRealTestBlocks();
  TempDir locks, out;
  ScopedEnv env("NVR_DEV_LOCK_DIR", locks.path().string());
  Child c = startChild(locks.path(), out.path());
  ASSERT_EQ(c.slot, 1);
  ASSERT_TRUE(inBlock(c.port, 0, 0)) << c.port;

  int s = -1;
  FileLock mine = acquireSlot(&s);
  EXPECT_EQ(s, 2);
  EXPECT_FALSE(FileLock::tryAcquire(slotFile(locks.path(), c.slot)).has_value());
  PortAllocator alloc(locks.path(), std::nullopt);
  uint16_t p = alloc.take();
  EXPECT_TRUE(inBlock(p, 0, 1)) << "자식이 쥔 블록을 건너뛰어야 한다: " << p;

  c.proc.kill();
  EXPECT_TRUE(waitUntil([&] { return FileLock::tryAcquire(slotFile(locks.path(), c.slot)).has_value(); }, 10s));
  EXPECT_TRUE(waitUntil([&] { return FileLock::tryAcquire(blockFile(locks.path(), 0, 0)).has_value(); }, 10s));
}

TEST(PortSlot, AlignedPortBasePrefersThatSlotsBlocks) {
  const auto real = holdRealTestBlocks();
  TempDir locks, out;
  Child c = startChild(locks.path(), out.path(), std::to_string(slotBase(kSlotCount - 1)));
  EXPECT_TRUE(inBlock(c.port, kSlotCount - 1, 0)) << c.port;
}

TEST(PortSlot, UnalignedPortBaseUsesSlotOrder) {
  const auto real = holdRealTestBlocks();
  TempDir locks, out;
  Child c = startChild(locks.path(), out.path(), std::to_string(slotBase(kSlotCount - 1) + 1));
  EXPECT_TRUE(inBlock(c.port, 0, 0)) << c.port;
}

// 블록이 차면 다음 블록을 잡는다 — 선호 슬롯의 블록을 다 쓰면 슬롯 0 부터 차례로.
TEST(PortAllocator, NeverRepeatsAndMovesToNextBlock) {
  const auto real = holdRealTestBlocks();
  TempDir locks;
  const int slot = kSlotCount - 1;  // 다른 실행이 거의 쓰지 않는 끝 슬롯 — 실제 할당기와 bind 확인이 겹치지 않게
  PortAllocator alloc(locks.path(), slot);
  std::set<uint16_t> seen;
  std::set<std::pair<int, int>> blocks;
  for (int i = 0; i < kBlockSize * kBlocksPerSlot + 10; ++i) {
    uint16_t p = alloc.take();
    EXPECT_TRUE(seen.insert(p).second) << "중복 포트 " << p;
    int s = (p - kFirstPort) / kSlotSize, b = (p - kFirstPort) % kSlotSize;
    ASSERT_GE(b, kScriptPorts) << "스크립트 구역의 포트를 내주었다: " << p;
    blocks.insert({s, (b - kScriptPorts) / kBlockSize});
  }
  for (int b = 0; b < kBlocksPerSlot; ++b) EXPECT_TRUE(blocks.contains({slot, b})) << "블록 " << b;
  EXPECT_TRUE(blocks.contains({0, 0})) << "선호 슬롯이 차면 슬롯 0 의 블록으로 넘어가야 한다";
  for (const auto& [s, b] : blocks) EXPECT_FALSE(FileLock::tryAcquire(blockFile(locks.path(), s, b)).has_value());
}

TEST(PortAllocator, SkipsPortsInUse) {
  const auto real = holdRealTestBlocks();
  TempDir locks;
  PortAllocator alloc(locks.path(), kSlotCount - 1);
  uint16_t first = alloc.take();
  asio::io_context io;
  const auto addr = asio::ip::make_address_v4("127.0.0.1");
  asio::ip::tcp::acceptor tcp(io);
  tcp.open(asio::ip::tcp::v4());
  tcp.bind({addr, static_cast<uint16_t>(first + 1)});
  asio::ip::udp::socket udp(io);
  udp.open(asio::ip::udp::v4());
  udp.bind({addr, static_cast<uint16_t>(first + 2)});
  EXPECT_EQ(alloc.take(), first + 3) << "TCP · UDP 어느 쪽이든 bind 중인 포트는 건너뛴다";
  // 연속 count 개: 가운데에 쓰는 포트가 끼면 그 뒤에서 다시 찾는다.
  uint16_t next = first + 4;
  asio::ip::tcp::acceptor mid(io);
  mid.open(asio::ip::tcp::v4());
  mid.bind({addr, static_cast<uint16_t>(next + 2)});
  EXPECT_EQ(alloc.take(5), next + 3);
}

// 다른 프로그램이 0.0.0.0:P 로 듣는 포트도 건너뛴다 — Windows 는 그때도 127.0.0.1:P bind 를 허락하지만 그 포트로 연결하면
// 그 프로그램에 닿는다('죽은 포트' 로 받은 포트가 살아 있었다).
TEST(PortAllocator, SkipsPortsWithWildcardListener) {
  const auto real = holdRealTestBlocks();
  TempDir locks;
  PortAllocator alloc(locks.path(), kSlotCount - 1);
  uint16_t first = alloc.take();
  asio::io_context io;
  asio::ip::tcp::acceptor any(io);
  any.open(asio::ip::tcp::v4());
  // listen 은 하지 않는다 — 0.0.0.0 에서 들으면 방화벽 확인 창이 뜰 수 있다. bind 만으로 같은 충돌이 난다.
  any.bind({asio::ip::address_v4::any(), static_cast<uint16_t>(first + 1)});
  EXPECT_EQ(alloc.take(), first + 2);
}

TEST(PortAllocator, ThreadSafe) {
  const auto real = holdRealTestBlocks();
  TempDir locks;
  PortAllocator alloc(locks.path(), kSlotCount - 1);
  std::vector<uint16_t> got[4];
  std::vector<std::thread> threads;
  for (auto& g : got) threads.emplace_back([&alloc, v = &g] { for (int i = 0; i < 40; ++i) v->push_back(alloc.take()); });
  for (auto& t : threads) t.join();
  std::set<uint16_t> all;
  for (auto& g : got) all.insert(g.begin(), g.end());
  EXPECT_EQ(all.size(), 160u);
}
