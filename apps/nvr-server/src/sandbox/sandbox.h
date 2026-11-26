#pragma once
// 하위 프로세스 격리(PRD R16 · R22.5) — 믿지 않는 자식(nvr-export --mux-stdio 등)을 쓰기 · 네트워크 · 자식 생성 ·
// 메모리 · CPU · 실행 시간을 막은 채로 띄우고, 표준 입출력은 익명 파이프로만 주고받는다.
// Windows: AppContainer(능력 없음) 또는 제한 토큰 + 낮은 무결성 · work_dir 만 쓰기 ACL(E3-2), Job 객체(메모리 · CPU ·
// 프로세스 1개 · 닫으면 종료 · 처리 안 된 예외 즉시 종료) · 최소 환경 변수 · 부모가 재는 wall(E3-1). Linux 는 E3-2L.
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nvr::server::sandbox {

struct Limits {
  uint64_t memory_bytes = 1ull << 30;
  int cpu_percent = 50;
  std::chrono::milliseconds wall{30 * 60 * 1000};  // 부모가 재고, 넘으면 끝낸다(Exit.reason = timeout)
};

struct Spec {
  std::filesystem::path exe;
  std::vector<std::string> args;  // UTF-8
  std::filesystem::path work_dir;  // 유일하게 쓸 수 있는 폴더, cwd
  Limits limits;
};

struct Exit {
  int code = -1;
  std::string reason;  // exited | timeout | memory | killed | crashed. wait 가 시간 안에 못 끝나면 빈 문자열
};

class Process {
 public:
  // 실패하면 std::runtime_error. 자식은 표준 입력 · 출력만 파이프로 받고 표준 오류는 버린다.
  static std::unique_ptr<Process> start(const Spec&);
  ~Process();  // 살아 있으면 kill
  Process(const Process&) = delete;
  Process& operator=(const Process&) = delete;

  // 자식이 읽을 때까지 막힐 수 있다. 자식이 끝났거나 closeStdin 뒤면 false.
  bool writeStdin(std::span<const uint8_t> data);
  void closeStdin();
  // 줄 끝(\n, 앞의 \r 도 뺀다)까지 한 줄. 시간이 지나거나 출력이 끝났으면 nullopt.
  std::optional<std::string> readStdoutLine(std::chrono::milliseconds timeout);
  // 끝날 때까지 최대 timeout 기다린다. 못 끝나면 Exit{} (code -1, reason 빈 문자열).
  Exit wait(std::chrono::milliseconds timeout);
  void kill();
  int pid() const;

  struct Impl;

 private:
  explicit Process(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

// 이 플랫폼에서 실제로 건 격리 한 줄(감사 detail 용). 못 건 격리(Landlock 없음 · 네트워크 미차단 등)도 적는다.
std::string isolationSummary();

}  // namespace nvr::server::sandbox
