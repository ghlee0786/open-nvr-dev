#pragma once
// .nvb file_id 할당. file_id 는 파일 이름이자 헤더 필드라, recindex.db 가 지워지거나 이전 판 사본으로 바뀌어도
// 디스크에 있는 번호를 다시 주면 안 된다(BlockWriter 는 배타 생성이라 덮어쓰지는 않지만 그 번호의 녹화가 실패한다).
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <utility>
#include <vector>

namespace nvr::store {

class RecIndex;

// 볼륨의 rec/**/<16hex>.nvb 를 (file_id, 경로)로 모은다. 이름이 16진수 16자리가 아니면 건너뛰고, 읽을 수 없는 폴더는 무시한다.
std::vector<std::pair<uint64_t, std::filesystem::path>> listRecFiles(const std::filesystem::path& volume);

class FileIdAllocator {
 public:
  // 고수위 = max(meta.file_id_hw, rec_files 최대 id, online 볼륨(active · draining · drained)의 .nvb 이름 최댓값).
  // 볼륨은 recindex 의 volumes 표에서 읽으므로 ensureVolume 뒤에 만든다.
  explicit FileIdAllocator(RecIndex& index);

  // 메모리에서 1씩 올린다. recindex 에는 createFile 이 그 id 로 고수위를 늦게 적는다. 스레드 안전하다.
  uint64_t next() { return hw_.fetch_add(1) + 1; }
  uint64_t highWater() const { return hw_.load(); }

 private:
  std::atomic<uint64_t> hw_{0};
};

}  // namespace nvr::store
