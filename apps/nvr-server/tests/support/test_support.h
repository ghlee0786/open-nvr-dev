#pragma once
// 시험 지원(계약 3): nvr-deps 찾기 · 포트 할당 · 임시 폴더 · 자식 프로세스 · 시험 카메라(mediamtx + ffmpeg).
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nvrcore/types.h"

namespace nvr::test {

// pred 가 참이 될 때까지 짧은 간격으로 확인한다. timeout 이 지나면 마지막으로 한 번 더 보고 그 값을 돌려준다.
// "고정 시간 쉬고 단언" 은 다른 빌드와 겹친 PC 에서 흔들리므로 이것으로 기다린다 — timeout 은 실패를 알리는 상한일 뿐이다.
template <class Pred>
bool waitUntil(Pred pred, std::chrono::milliseconds timeout = std::chrono::seconds(30)) {
  const auto end = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < end) {
    if (pred()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return pred();
}

// NVR_DEPS 환경 변수 → NVR_SOURCE_DIR · 실행 파일 폴더에서 위로 6단계까지 nvr-deps. 없으면 std::runtime_error.
std::filesystem::path findNvrDeps();
// findNvrDeps 의 규칙을 주어진 값으로 돈다(시험용). env 가 비면 환경 변수를 보지 않는다.
std::filesystem::path findNvrDepsFrom(const std::string& env, const std::vector<std::filesystem::path>& roots);
// <deps>/mediamtx/mediamtx(.exe) · <deps>/ffmpeg/bin/ffmpeg(.exe). 파일이 없으면 std::runtime_error.
std::filesystem::path mediamtxExe();
std::filesystem::path ffmpegExe();
std::filesystem::path currentExecutable();
// 경로를 UTF-8 문자열로. Windows 의 path::string() 은 ANSI 코드 페이지라 한글 경로가 깨지거나 예외가 나므로
// Process 인자 · 메시지에는 이것을 쓴다.
std::string utf8Path(const std::filesystem::path& p);

// 포트 슬롯 블록(support/port_slot.h, slots::processAllocator().take(1))에서 127.0.0.1 에 TCP · UDP 둘 다 bind 되는
// 포트 하나. 블록 잠금이 기계 전체에서 배타적이라 다른 시험 프로세스 · 다른 worktree 와 겹치지 않고, 한 프로세스 안에서도
// 같은 포트를 두 번 주지 않는다. 받은 포트는 자식 프로세스(mediamtx · nvr-server)에 넘겨도 된다.
uint16_t allocatePort();
// 짝수 RTP 포트 p 와 RTCP p+1 을 함께 잡아 p 를 돌려준다(mediamtx 의 rtpAddress · rtcpAddress 는 짝수 · 연속이어야 한다).
uint16_t allocateRtpPortPair();

class TempDir {
 public:
  TempDir();
  ~TempDir();
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

// 자식 프로세스. 표준 출력과 오류는 log_file 로(비면 버린다), env 는 현재 환경에 덮어쓴다.
// Windows 는 Job 객체(KILL_ON_JOB_CLOSE)에 넣어 kill 이 손자까지 끝내고, 시험 프로세스가 죽어도 정리된다.
class Process {
 public:
  Process(std::filesystem::path exe, std::vector<std::string> args, std::filesystem::path log_file = {},
          std::map<std::string, std::string> env = {});
  ~Process();  // kill
  Process(const Process&) = delete;
  Process& operator=(const Process&) = delete;
  Process(Process&&) noexcept;
  Process& operator=(Process&&) noexcept;

  bool running();
  void kill();
  // ms < 0 이면 끝날 때까지. 끝났으면 종료 코드, 시간이 지나면 nullopt.
  std::optional<int> wait(int ms);
  int pid() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

struct RtspReply {
  int status = 0;  // 연결 · 응답 실패면 0
  std::string headers, body;
};
// DESCRIBE 한 번. user 가 있고 401 이면 같은 연결에서 challenge(Digest MD5 → Basic)로 한 번 더 묻는다. 기본 timeout 은 한 번 묻고 바로 단언하는 시험이
// 부하로 늦은 응답에 깨지지 않도록 넉넉히 둔다(준비를 되풀이해 묻는 곳은 짧은 값을 따로 준다).
RtspReply rtspDescribe(const std::string& url, const std::string& user = {}, const std::string& password = {},
                       int timeout_ms = 10000);

// ffmpeg -encoders 와 1프레임 시험 인코딩으로 고른다. H.264: libx264 → libopenh264 → h264_mf,
// H.265: libx265 → hevc_mf → libkvazaar. 없으면 std::runtime_error. 결과는 프로세스 안에서 캐시한다.
std::string pickEncoder(nvr::Codec codec);
// 고른 인코더로 GOP 마다 IDR(+파라미터셋) · B 프레임 없음을 만드는 ffmpeg 인자
std::vector<std::string> encoderArgs(const std::string& encoder, int gop);

struct TestCameraOptions {
  nvr::Codec codec = nvr::Codec::H264;
  int main_w = 1280, main_h = 720, sub_w = 640, sub_h = 360, fps = 30, gop = 30;
  std::string user, password;
  bool udp = false;  // RTP/RTCP UDP 전송도 받는다(rtspTransports [udp, tcp]). 기본은 TCP 전용
  // 둘 다 있으면 RTSPS(RTSP over TLS, V10)도 연다 — 평문 RTSP 와 함께(rtspEncryption "optional"). udp 와 함께 쓰지 않는다.
  std::filesystem::path tls_cert, tls_key;
};

// mediamtx(RTSP 서버) + ffmpeg 게시자 두 개(/main · /sub). 생성자는 두 경로가 준비될 때까지(단계마다 최대 60초)
// 기다리고, 띄우지 못하면 새 포트로 처음부터 다시 띄운다(모두 3번).
class TestCamera {
 public:
  explicit TestCamera(TestCameraOptions opts);
  ~TestCamera();
  TestCamera(const TestCamera&) = delete;
  TestCamera& operator=(const TestCamera&) = delete;

  // rtsp://127.0.0.1:<port>/main · /sub (자격 증명은 넣지 않는다)
  std::string mainUrl() const;
  std::string subUrl() const;
  // rtsps://127.0.0.1:<tls 포트>/main · /sub(tls_cert · tls_key 를 준 경우만)
  std::string mainUrlTls() const;
  std::string subUrlTls() const;
  uint16_t rtspPort() const { return port_; }
  void stopPublishers();
  // 게시자를 다시 띄우고 두 경로가 준비될 때까지(최대 60초) 기다린다. 준비되지 않으면 같은 포트로 3번까지 다시 띄운다.
  void startPublishers();

 private:
  bool startServer();
  // 게시자를 한 번 띄우고 기다린다. 실패하면 false 와 함께 why 에 로그 꼬리를 덧붙인다.
  bool launchPublishers(std::string& why);
  bool waitReady(int timeout_ms);

  TestCameraOptions opts_;
  TempDir dir_;
  std::filesystem::path ffmpeg_;
  std::string encoder_;
  uint16_t port_ = 0, rtp_port_ = 0, tls_port_ = 0;
  std::unique_ptr<Process> server_;
  std::vector<std::unique_ptr<Process>> publishers_;
  int publish_round_ = 0;
};

}  // namespace nvr::test
