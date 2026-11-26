// 공용 부분: 표준 출력 줄 버퍼(읽기 스레드) · 실행 시간 감시(감시 스레드) · 종료 사유 결정.
// 실행 시간은 자식이 아니라 부모가 잰다 — 자식이 멈추거나 시계를 속여도 wall 을 넘으면 끝난다.
#include "sandbox/sandbox.h"

#include <condition_variable>
#include <mutex>
#include <thread>

#include "sandbox/sandbox_detail.h"

namespace nvr::server::sandbox {

namespace {
// 자식은 믿지 않는다 — 줄 바꿈 없이 끝없이 쓰거나 부모가 읽지 않을 때 메모리가 무한히 늘지 않게 한다.
constexpr size_t kMaxLine = 1 << 20;      // 이보다 긴 줄은 잘라서 한 줄로 돌려준다
constexpr size_t kMaxBuffered = 4 << 20;  // 이만큼 쌓이면 읽기를 멈춘다(파이프가 차서 자식 쓰기가 막힌다)
}  // namespace

struct Process::Impl {
  std::unique_ptr<detail::Child> child;
  std::mutex mu;
  std::condition_variable cv;
  std::string out;  // 아직 줄로 꺼내지 않은 표준 출력
  bool eof = false;
  bool stopping = false;
  bool killed = false;
  bool timed_out = false;
  std::optional<Exit> exit;
  std::thread reader, watchdog;

  void readLoop() {
    char tmp[16 * 1024];
    for (;;) {
      {
        std::unique_lock lock(mu);
        cv.wait(lock, [&] { return out.size() < kMaxBuffered || stopping; });
        if (stopping && out.size() >= kMaxBuffered) break;
      }
      long n = child->readStdout(tmp, sizeof tmp);
      std::lock_guard lock(mu);
      if (n <= 0) break;
      out.append(tmp, static_cast<size_t>(n));
      cv.notify_all();
    }
    std::lock_guard lock(mu);
    eof = true;
    cv.notify_all();
  }

  void watchLoop(std::chrono::milliseconds wall) {
    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + wall;
    std::optional<Exit> e;
    while (!e) {
      auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now());
      if (left.count() <= 0) break;
      e = child->waitExit(left);
    }
    if (!e) {
      {
        std::lock_guard lock(mu);
        if (!killed) timed_out = true;
      }
      child->terminate();
      while (!e) e = child->waitExit(std::chrono::seconds(1));
    }
    std::lock_guard lock(mu);
    if (killed) {
      e->reason = "killed";
    } else if (timed_out) {
      e->reason = "timeout";
    }
    exit = e;
    cv.notify_all();
  }

  std::optional<std::string> takeLine() {
    size_t nl = out.find('\n');
    size_t cut = nl;
    if (nl == std::string::npos) {
      if (out.size() >= kMaxLine) {
        cut = kMaxLine;
      } else if (eof && !out.empty()) {
        cut = out.size();
      } else {
        return std::nullopt;
      }
    }
    std::string line = out.substr(0, cut);
    out.erase(0, nl == std::string::npos ? cut : nl + 1);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    cv.notify_all();  // 버퍼가 줄었다 — 읽기 스레드를 깨운다
    return line;
  }
};

Process::Process(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

std::unique_ptr<Process> Process::start(const Spec& spec) {
  auto impl = std::make_unique<Impl>();
  impl->child = detail::launch(spec);
  Impl* p = impl.get();
  p->reader = std::thread([p] { p->readLoop(); });
  p->watchdog = std::thread([p, wall = spec.limits.wall] { p->watchLoop(wall); });
  return std::unique_ptr<Process>(new Process(std::move(impl)));
}

Process::~Process() {
  kill();
  if (impl_->watchdog.joinable()) impl_->watchdog.join();
  impl_->child->closeStdin();
  {
    std::lock_guard lock(impl_->mu);
    impl_->stopping = true;
    impl_->cv.notify_all();
  }
  // 자식(과 자손)이 끝나 쓰기 쪽이 모두 닫혔으므로 읽기는 곧 출력 끝을 본다.
  if (impl_->reader.joinable()) impl_->reader.join();
}

bool Process::writeStdin(std::span<const uint8_t> data) { return impl_->child->writeStdin(data.data(), data.size()); }

void Process::closeStdin() { impl_->child->closeStdin(); }

std::optional<std::string> Process::readStdoutLine(std::chrono::milliseconds timeout) {
  std::unique_lock lock(impl_->mu);
  std::optional<std::string> line;
  impl_->cv.wait_for(lock, timeout, [&] {
    line = impl_->takeLine();
    return line.has_value() || impl_->eof;
  });
  return line;
}

Exit Process::wait(std::chrono::milliseconds timeout) {
  std::unique_lock lock(impl_->mu);
  impl_->cv.wait_for(lock, timeout, [&] { return impl_->exit.has_value(); });
  return impl_->exit.value_or(Exit{});
}

void Process::kill() {
  {
    std::lock_guard lock(impl_->mu);
    if (impl_->exit) return;
    impl_->killed = true;
  }
  impl_->child->terminate();
}

int Process::pid() const { return impl_->child->pid(); }

std::string isolationSummary() { return detail::platformIsolation(); }

}  // namespace nvr::server::sandbox
