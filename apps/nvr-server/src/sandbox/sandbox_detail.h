#pragma once
// sandbox 내부 — 플랫폼 파일(sandbox_win.cpp · sandbox_linux.cpp)이 구현하는 자식 하나. 줄 버퍼 · 실행 시간 감시 ·
// 종료 사유 결정은 공용 sandbox.cpp 가 맡는다.
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "sandbox/sandbox.h"

namespace nvr::server::sandbox::detail {

class Child {
 public:
  virtual ~Child() = default;
  virtual bool writeStdin(const uint8_t* data, size_t n) = 0;
  virtual void closeStdin() = 0;
  // 막힌다. 읽은 바이트 수, 0 이면 출력 끝(모든 쓰기 쪽이 닫힘), 음수면 오류.
  virtual long readStdout(char* buf, size_t n) = 0;
  // 끝났으면 code 와 reason(exited | memory | crashed). 시간이 지나면 nullopt. 거둔 뒤에도 같은 값을 돌려준다.
  virtual std::optional<Exit> waitExit(std::chrono::milliseconds timeout) = 0;
  // 자식과 (있다면) 그 자손을 바로 끝낸다. 이미 거뒀으면 아무것도 하지 않는다.
  virtual void terminate() = 0;
  virtual int pid() const = 0;
};

// 실패하면 std::runtime_error
std::unique_ptr<Child> launch(const Spec& spec);
std::string platformIsolation();

}  // namespace nvr::server::sandbox::detail
