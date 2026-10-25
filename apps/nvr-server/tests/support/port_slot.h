#pragma once
// 포트 슬롯(계약 1 · 3): 한 PC 에서 시험 · 데모 · E2E 가 동시에 돌아도 포트가 겹치지 않게 잠금 파일로 포트 범위를 나눈다.
// scripts/lib/NvrPortSlot.psm1 · tools/onvif-sim/portslot.py 와 같은 잠금 파일 · 같은 공유 모드를 쓴다 — 셋이 서로 배타적이다.
//   잠금 폴더 = NVR_DEV_LOCK_DIR → Windows %LOCALAPPDATA%\nvr-dev · Linux $XDG_RUNTIME_DIR/nvr-dev → $HOME/.cache/nvr-dev
//   슬롯 N(0..49) = 포트 [20000 + 400N, +400), 잠금 <잠금 폴더>/port-slots/slot-NN.lock
//   오프셋 [0,100) 은 스크립트의 이름 붙은 포트, [100,400) 은 시험 프로세스용 블록 6개(slot-NN-block-B.lock, 50개씩)
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

namespace nvr::test::slots {

constexpr int kFirstPort = 20000;
constexpr int kSlotSize = 400;
constexpr int kSlotCount = 50;
constexpr int kScriptPorts = 100;
constexpr int kBlockSize = 50;
constexpr int kBlocksPerSlot = 6;

uint16_t slotBase(int slot);
uint16_t blockBase(int slot, int block);
std::filesystem::path lockDir();

// 배타적으로 연 잠금 파일(Windows 공유 모드 0 · Linux flock). 프로세스가 죽으면 OS 가 푼다. 파일은 지우지 않는다.
class FileLock {
 public:
  // 다른 곳(이 프로세스 포함)이 쥐고 있으면 nullopt. 폴더가 없으면 만든다. 그 밖의 열기 실패는 std::runtime_error.
  static std::optional<FileLock> tryAcquire(const std::filesystem::path& path);
  ~FileLock();
  FileLock(const FileLock&) = delete;
  FileLock& operator=(const FileLock&) = delete;
  FileLock(FileLock&&) noexcept;
  FileLock& operator=(FileLock&&) noexcept;
  const std::filesystem::path& path() const { return path_; }

 private:
  FileLock(std::filesystem::path path, std::intptr_t handle) : path_(std::move(path)), handle_(handle) {}
  void release();
  std::filesystem::path path_;
  std::intptr_t handle_ = -1;
};

// NVR_PORT_BASE(부모가 잡은 슬롯 시작 포트). 없거나 숫자가 아니면 nullopt.
std::optional<uint16_t> envPortBase();

// 블록 잠금으로 포트를 내준다. 처음 쓸 때 블록 하나를 잡고(prefer_slot 의 블록 0..5 → 슬롯 0..49 의 블록 차례로),
// 블록을 다 쓰면 하나 더 잡는다. 같은 포트를 두 번 주지 않는다. 스레드 안전.
class PortAllocator {
 public:
  PortAllocator(std::filesystem::path lock_dir, std::optional<int> prefer_slot);
  // 연속된 count(≤ kBlockSize)개가 모두 127.0.0.1 에 TCP · UDP bind 되는 첫 포트. 빈 블록이 없으면 std::runtime_error.
  uint16_t take(int count = 1);

 private:
  bool acquireBlock();

  std::filesystem::path dir_;
  std::optional<int> prefer_;
  std::mutex mu_;
  std::vector<FileLock> locks_;
  std::set<std::pair<int, int>> held_;
  uint16_t next_ = 0, end_ = 0;  // 지금 블록에서 아직 내주지 않은 [next_, end_)
};

// 프로세스 전역 할당기 — lockDir() 과 envPortBase() 가 슬롯 정렬이면 그 슬롯을 먼저 쓰도록 처음 쓸 때 만든다.
PortAllocator& processAllocator();

// 슬롯 first..49 중 빈 첫 슬롯을 잠근다. 모두 사용 중이면 std::runtime_error.
FileLock acquireSlot(int* slot_out, int first = 1);

// 블록 (슬롯, 블록) 들의 잠금을 모두 잡거나(전부) 하나도 잡지 않는다(nullopt — 잡은 것은 바로 푼다).
std::optional<std::vector<FileLock>> tryReserveBlocks(const std::filesystem::path& lock_dir,
                                                      const std::vector<std::pair<int, int>>& blocks);
// tryReserveBlocks 가 될 때까지 기다린다(다른 시험 프로세스가 그 블록을 다 쓰고 놓을 때까지). timeout 이 지나면 std::runtime_error.
// 임시 잠금 폴더(NVR_DEV_LOCK_DIR)로 할당 규칙을 시험하면서 실제 포트를 bind 해 보는 시험이, 동시에 도는 다른 검사의 시험
// 프로세스와 같은 포트를 쓰지 않게 실제 잠금 폴더의 그 블록을 먼저 쥐는 데 쓴다.
std::vector<FileLock> reserveBlocks(const std::filesystem::path& lock_dir, const std::vector<std::pair<int, int>>& blocks,
                                    std::chrono::seconds timeout);

}  // namespace nvr::test::slots
