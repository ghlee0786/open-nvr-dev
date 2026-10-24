// 코퍼스 재생(기본 빌드의 ctest fuzz.<대상>.corpus): 인자로 받은 폴더 · 파일 아래의 모든 파일을 LLVMFuzzerTestOneInput 에
// 한 번씩 넣는다. 충돌이면 프로세스가 죽어 시험이 실패한다. 파일이 하나도 없으면 씨앗이 빠진 것이므로 실패로 본다.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

namespace fs = std::filesystem;

int main(int argc, char** argv) {
  size_t files = 0;
  auto run = [&](const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::vector<uint8_t> buf{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    LLVMFuzzerTestOneInput(buf.data(), buf.size());
    ++files;
  };
  for (int i = 1; i < argc; ++i) {
    fs::path root(argv[i]);
    if (fs::is_regular_file(root)) {
      run(root);
      continue;
    }
    if (!fs::is_directory(root)) {
      std::fprintf(stderr, "코퍼스 경로가 없다: %s\n", argv[i]);
      return 2;
    }
    for (const auto& e : fs::recursive_directory_iterator(root))
      if (e.is_regular_file()) run(e.path());
  }
  std::printf("재생한 입력: %zu\n", files);
  return files > 0 ? 0 : 1;
}
