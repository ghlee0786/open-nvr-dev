// 포트 슬롯 · 블록 잠금(계약 1 · 3). 잠금은 Windows CreateFileW(공유 모드 0), POSIX open + flock(LOCK_EX|LOCK_NB).
#include "support/port_slot.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>

#include <asio.hpp>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace nvr::test::slots {

namespace fs = std::filesystem;

namespace {

std::string u8(const fs::path& p) {
  auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

// 넓은 문자로 읽는다 — Windows 의 getenv 는 ANSI 코드 페이지라 한글 경로가 깨진다.
std::optional<fs::path> envPath(const char* name) {
#ifdef _WIN32
  std::wstring w(name, name + std::strlen(name));
  const wchar_t* v = _wgetenv(w.c_str());
#else
  const char* v = std::getenv(name);
#endif
  if (!v || !*v) return std::nullopt;
  return fs::path(v);
}

std::string twoDigits(int n) {
  char buf[8];
  std::snprintf(buf, sizeof buf, "%02d", n);
  return buf;
}

fs::path slotLockPath(const fs::path& lock_dir, int slot) {
  return lock_dir / "port-slots" / ("slot-" + twoDigits(slot) + ".lock");
}

fs::path blockLockPath(const fs::path& lock_dir, int slot, int block) {
  return lock_dir / "port-slots" / ("slot-" + twoDigits(slot) + "-block-" + std::to_string(block) + ".lock");
}

// SO_REUSEADDR 없이 bind 해 본다(acceptor 생성자는 reuse_address 를 켜므로 open · bind 를 따로 부른다).
// TCP 는 0.0.0.0 으로도 본다 — Windows 는 다른 프로그램이 0.0.0.0:P 로 듣고 있어도 127.0.0.1:P bind 를 허락하고,
// 그 포트로 연결하면 그 프로그램에 닿는다(슬롯 범위 안에서 듣는 상주 프로그램 때문에 '죽은 포트' 시험이 연결에 성공했다).
// 와일드카드 bind 는 127.0.0.1:P 를 쥔 소켓과도 부딪치므로 이것 하나로 둘 다 걸러지지만, 계약(127.0.0.1 TCP · UDP)도 그대로 본다.
bool bindable(uint16_t port) {
  static asio::io_context io;
  const auto addr = asio::ip::make_address_v4("127.0.0.1");
  std::error_code ec;
  {
    asio::ip::tcp::acceptor any(io);
    any.open(asio::ip::tcp::v4(), ec);
    if (!ec) any.bind({asio::ip::address_v4::any(), port}, ec);
    if (ec) return false;
  }
  asio::ip::tcp::acceptor tcp(io);
  tcp.open(asio::ip::tcp::v4(), ec);
  if (!ec) tcp.bind({addr, port}, ec);
  if (ec) return false;
  asio::ip::udp::socket udp(io);
  udp.open(asio::ip::udp::v4(), ec);
  if (!ec) udp.bind({addr, port}, ec);
  return !ec;
}

}  // namespace

uint16_t slotBase(int slot) { return static_cast<uint16_t>(kFirstPort + slot * kSlotSize); }

uint16_t blockBase(int slot, int block) {
  return static_cast<uint16_t>(slotBase(slot) + kScriptPorts + block * kBlockSize);
}

fs::path lockDir() {
  if (auto d = envPath("NVR_DEV_LOCK_DIR")) return *d;
#ifdef _WIN32
  if (auto d = envPath("LOCALAPPDATA")) return *d / "nvr-dev";
  throw std::runtime_error("포트 슬롯 잠금 폴더를 정하지 못했다 — LOCALAPPDATA 도 NVR_DEV_LOCK_DIR 도 없다");
#else
  if (auto d = envPath("XDG_RUNTIME_DIR")) return *d / "nvr-dev";
  if (auto d = envPath("HOME")) return *d / ".cache" / "nvr-dev";
  throw std::runtime_error("포트 슬롯 잠금 폴더를 정하지 못했다 — XDG_RUNTIME_DIR · HOME · NVR_DEV_LOCK_DIR 가 모두 없다");
#endif
}

// ---------------------------------------------------------------- FileLock

std::optional<FileLock> FileLock::tryAcquire(const fs::path& path) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
#ifdef _WIN32
  // 보안 속성 nullptr — 상속되지 않는 핸들이라 자식 프로세스가 잠금을 물려 쥐지 않는다.
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    DWORD err = GetLastError();
    if (err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION) return std::nullopt;
    throw std::runtime_error("잠금 파일 열기 실패(GetLastError=" + std::to_string(err) + "): " + u8(path));
  }
  return FileLock(path, reinterpret_cast<std::intptr_t>(h));
#else
  int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0666);
  if (fd < 0) throw std::runtime_error("잠금 파일 열기 실패(errno=" + std::to_string(errno) + " " + std::strerror(errno) + "): " + u8(path));
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    int err = errno;
    ::close(fd);
    if (err == EWOULDBLOCK) return std::nullopt;
    throw std::runtime_error("flock 실패(errno=" + std::to_string(err) + " " + std::strerror(err) + "): " + u8(path));
  }
  return FileLock(path, fd);
#endif
}

void FileLock::release() {
  if (handle_ == -1) return;
#ifdef _WIN32
  CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
  ::close(static_cast<int>(handle_));
#endif
  handle_ = -1;
}

FileLock::~FileLock() { release(); }

FileLock::FileLock(FileLock&& o) noexcept : path_(std::move(o.path_)), handle_(o.handle_) { o.handle_ = -1; }

FileLock& FileLock::operator=(FileLock&& o) noexcept {
  if (this != &o) {
    release();
    path_ = std::move(o.path_);
    handle_ = o.handle_;
    o.handle_ = -1;
  }
  return *this;
}

// ---------------------------------------------------------------- 슬롯 · 할당기

std::optional<uint16_t> envPortBase() {
  const char* v = std::getenv("NVR_PORT_BASE");
  if (!v || !*v) return std::nullopt;
  char* end = nullptr;
  long n = std::strtol(v, &end, 10);
  if (*end != '\0' || n <= 0 || n > 65535) return std::nullopt;
  return static_cast<uint16_t>(n);
}

FileLock acquireSlot(int* slot_out, int first) {
  const fs::path dir = lockDir();
  for (int s = first; s < kSlotCount; ++s) {
    if (auto lock = FileLock::tryAcquire(slotLockPath(dir, s))) {
      if (slot_out) *slot_out = s;
      return std::move(*lock);
    }
  }
  throw std::runtime_error("빈 포트 슬롯이 없다 — " + u8(dir / "port-slots") + " 의 slot-" + twoDigits(first) +
                           ".lock ~ slot-" + twoDigits(kSlotCount - 1) + ".lock 이 모두 사용 중이다");
}

std::optional<std::vector<FileLock>> tryReserveBlocks(const fs::path& lock_dir,
                                                      const std::vector<std::pair<int, int>>& blocks) {
  std::vector<FileLock> got;
  for (auto [s, b] : blocks) {
    auto lock = FileLock::tryAcquire(blockLockPath(lock_dir, s, b));
    if (!lock) return std::nullopt;  // 잡은 것은 got 이 풀린다 — 일부만 쥔 채 기다리면 서로 기다리다 멈출 수 있다
    got.push_back(std::move(*lock));
  }
  return got;
}

std::vector<FileLock> reserveBlocks(const fs::path& lock_dir, const std::vector<std::pair<int, int>>& blocks,
                                    std::chrono::seconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  for (;;) {
    if (auto got = tryReserveBlocks(lock_dir, blocks)) return std::move(*got);
    if (std::chrono::steady_clock::now() > deadline)
      throw std::runtime_error("포트 블록을 " + std::to_string(timeout.count()) + "초 안에 잡지 못했다 — 다른 시험 프로세스가 " +
                               u8(lock_dir / "port-slots") + " 의 블록 잠금을 놓지 않는다");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
}

PortAllocator::PortAllocator(fs::path lock_dir, std::optional<int> prefer_slot)
    : dir_(std::move(lock_dir)), prefer_(prefer_slot) {}

bool PortAllocator::acquireBlock() {
  std::vector<std::pair<int, int>> order;
  if (prefer_ && *prefer_ >= 0 && *prefer_ < kSlotCount)
    for (int b = 0; b < kBlocksPerSlot; ++b) order.emplace_back(*prefer_, b);
  for (int s = 0; s < kSlotCount; ++s)
    for (int b = 0; b < kBlocksPerSlot; ++b) order.emplace_back(s, b);
  for (auto [s, b] : order) {
    if (held_.contains({s, b})) continue;
    if (auto lock = FileLock::tryAcquire(blockLockPath(dir_, s, b))) {
      locks_.push_back(std::move(*lock));
      held_.insert({s, b});
      next_ = blockBase(s, b);
      end_ = static_cast<uint16_t>(next_ + kBlockSize);
      return true;
    }
  }
  return false;
}

uint16_t PortAllocator::take(int count) {
  if (count < 1 || count > kBlockSize)
    throw std::invalid_argument("PortAllocator::take: count 는 1.." + std::to_string(kBlockSize) + " 이다");
  std::lock_guard lk(mu_);
  for (;;) {
    while (next_ + count <= end_) {
      int ok = 0;
      while (ok < count && bindable(static_cast<uint16_t>(next_ + ok))) ++ok;
      if (ok == count) {
        uint16_t first = next_;
        next_ = static_cast<uint16_t>(next_ + count);
        return first;
      }
      next_ = static_cast<uint16_t>(next_ + ok + 1);  // bind 되지 않은 포트 다음부터 다시 본다
    }
    if (!acquireBlock())
      throw std::runtime_error("빈 포트 블록이 없다 — " + u8(dir_ / "port-slots") + " 의 slot-NN-block-B.lock 이 모두 사용 중이다");
  }
}

PortAllocator& processAllocator() {
  static PortAllocator alloc = [] {
    std::optional<int> prefer;
    if (auto base = envPortBase(); base && *base >= kFirstPort && (*base - kFirstPort) % kSlotSize == 0 &&
                                   (*base - kFirstPort) / kSlotSize < kSlotCount)
      prefer = (*base - kFirstPort) / kSlotSize;
    return PortAllocator(lockDir(), prefer);
  }();
  return alloc;
}

}  // namespace nvr::test::slots
