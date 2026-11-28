#pragma once
// 녹화기(PRD R2.1 · R2.2 · R2.3 · R6, 계약 7). 녹화 채널(stream 0)의 프레임을 IDR 정렬 세그먼트로 .nvb 에 암호화해
// 쓰고 recindex.db 에 세그먼트 · span · 파일을 남긴다.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <stdexcept>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "common/common/interfaces.h"
#include "db/database.h"
#include "nvrcore/uuid.h"
#include <nlohmann/json.hpp>
#include "nvrstore/block.h"
#include "nvrstore/file_id_allocator.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::record {

struct RecorderOptions {
  std::vector<std::filesystem::path> volumes;
  nvr::Uuid node;
  // role spare 볼륨 — 처음 카메라를 나눠 붙일 때는 쓰지 않고, record 볼륨이 장애일 때 받는다(PRD R2.6)
  std::vector<std::filesystem::path> spare_volumes;
  nvr::store::FsyncPolicy fsync = nvr::store::FsyncPolicy::Segment;
  auth::AuditLog* audit = nullptr;  // 볼륨 offline · 받아들이기 감사(없으면 로그 · 이벤트만)
  // 녹화 상태 판정의 지금 시각(비면 nvr::nowUs — 시험이 바꾼다)
  std::function<int64_t()> now_us;
  // 녹화 상태가 바뀔 때(recording · gap · not_recording) {camera, state, reason?, since_us} — 서버가 SSE recording_state 로 잇는다
  std::function<void(const nlohmann::json&)> on_recording_state;
  // 프레임을 쓰기 전에 그 볼륨 경로로 부른다 — 시험이 디스크 쓰기 오류(store::IoError)를 넣는다
  std::function<void(const std::filesystem::path& volume)> before_write;
  // 시험 전용 — 파일을 닫기 전에(마지막 세그먼트 · FILE_END 를 쓰기 앞) 그 볼륨 경로로 부른다. 닫기조차 실패하는 디스크 장애를 넣는다.
  std::function<void(const std::filesystem::path& volume)> before_close;
  // 시험 전용 — drainVolume 이 열린 파일을 센 직후(mu_ 안) 부른다. 세는 동안 파일이 닫히는 경합을 시험이 만든다.
  std::function<void()> after_drain_count;
};

// 교체한 디스크를 그 볼륨으로 받아들인 결과
struct VolumeAcceptResult {
  static constexpr size_t kListedFiles = 20;
  int lost = 0;                     // 파일이 없어 타임라인 · 재생에서 뺀(세그먼트를 지운) 행 — 행 자체는 남긴다
  std::vector<int64_t> lost_files;  // 그 행의 file_id(앞 kListedFiles 개만)
  int kept_locked = 0;              // 파일이 없지만 증거 잠금이라 그대로 둔 행
};

// 볼륨 비우기(drain) 결과 — state: draining(열린 파일이 남음) · drained
struct VolumeDrainResult {
  std::string state;
  int open_files = 0;
};
// 비우는 볼륨의 카메라를 받을 다른 볼륨(active record · spare)이 없다(REST 409 no_target_volume)
struct NoTargetVolume : std::logic_error {
  using std::logic_error::logic_error;
};

class Recorder : public IFrameSink {
 public:
  Recorder(db::Database& db, nvr::store::RecIndex& index, nvr::store::KeyRing& keys, RecorderOptions opts);
  ~Recorder() override;  // stop
  Recorder(const Recorder&) = delete;
  Recorder& operator=(const Recorder&) = delete;

  // 볼륨을 등록하고 state=open 파일을 복구 스캔한 뒤 쓰기 스레드(볼륨마다 1개)를 띄운다. 볼륨 표식(volume_marker.h)의
  // volume_id 가 그 볼륨과 같을 때만 쓴다. 표식이 없고 녹화 행이 있으며 rec/ 가 비었거나(교체 · 마운트 빠짐), 표식이 다른
  // 볼륨 것이면 offline 으로 두고 쓰지 않으며 경보한다 — 행 · 잠금 · DEK 는 그대로다. 행이 없는 새 볼륨 · 녹화가 있는
  // 표식 전 판의 볼륨에는 표식을 만든다. 실행 중에도 세그먼트를 열 때(1초에 한 번까지) 표식을 다시 보고, 사라지면 그
  // 볼륨 쓰기를 멈추고 경보한다(표식이 돌아오면 다시 쓴다).
  // 암호 모듈이 APPROVED 가 아니면 쓰기를 멈추고 큐를 두었다가 복귀 뒤 쓴다 — 그 동안 큐 합계는 모든 카메라를 합쳐
  // 64 MiB 이고(카메라마다 몫을 넘으면 그 카메라의 가장 오래된 GOP 부터 버린다), 버린 양은 복귀 때 recording.gap 으로
  // 알린다. 그때 열려 있던 파일과 쓰기 오류로 버린 파일은 state open 으로 남기고 쓰기가 다시 되면 recoverFile 로 닫는다.
  void start();
  // 큐에 남은 프레임을 다 쓰고 열린 세그먼트 · 파일을 닫는다.
  void stop();

  // 큐에 넣기만 한다(수집 io 스레드를 막지 않는다). stream 0 의 비디오만 받는다.
  void onStreamInfo(const std::string& camera_id, int stream, const nvr::StreamParams& params) override;
  void onFrame(const std::string& camera_id, int stream, std::shared_ptr<const nvr::Frame> frame) override;
  void onChannelDown(const std::string& camera_id, int stream) override;

  // 자체시험(V8 record 항목): 시작했고 볼륨마다 쓰기 스레드가 있으며 볼륨에 시험 파일을 쓰고 지울 수 있는가.
  // detail 에 사람이 읽는 요약(실패면 사유)을 둔다.
  bool selfTest(std::string* detail);

  // 파일에 쓴 프레임 바이트 누적(노드 부하 write_mbs — S14b).
  int64_t writtenBytes() const { return written_bytes_; }

  // offline 볼륨(교체 · 포맷한 디스크)을 그 볼륨으로 받아들인다: 표식을 먼저 쓰고(실패하면 std::runtime_error · 행은 그대로),
  // 디스크에 파일이 없는 행은 세그먼트 · span 을 지워 타임라인에서 뺀다(행 · 상태는 남김, 잠긴 행은 그대로), active 로 돌려
  // 쓰기 시작한다. 없는 볼륨은 std::out_of_range, 이미 쓰는 볼륨 · 다른 볼륨/노드의 표식이 있는 디스크 · 경로가 없는
  // 볼륨(마운트 빠짐)은 std::logic_error.
  VolumeAcceptResult acceptVolume(int64_t volume_id);
  // 볼륨 비우기(PRD R12.5): 이 볼륨에 새 파일을 만들지 않고, 열린 파일은 다음 세그먼트 경계에서 닫아 그 카메라를 다른 볼륨으로
  // 옮긴다. 열린 파일이 다 닫히면 drained. 없는 볼륨은 std::out_of_range, 받을 볼륨이 없으면 NoTargetVolume, 이미 비우는 중 ·
  // 쓰지 않는(offline · failed) 볼륨은 std::logic_error.
  VolumeDrainResult drainVolume(int64_t volume_id);
  // 다시 쓰기 대상으로(active). 옮긴 카메라는 그대로 둔다. 비우는 중이 아니면 std::logic_error.
  void undrainVolume(int64_t volume_id);
  // 녹화 큐에 들어 있는 바이트 합계(모든 카메라)
  size_t queuedBytes();
  // 녹화 상태(PRD R15 녹화 무결성 감시 · S5 R6): 녹화해야 하는 카메라(사용 · 녹화 끔 아님)에서 지금 − durable_us(디스크에 확인된
  // 마지막 프레임 시각) > 10초면 gap(reason: crypto · disk · camera · unknown), 아니면 recording. 녹화를 끈 카메라는 not_recording,
  // 녹화기가 아직 모르는 카메라는 unknown. {camera, state, reason?, since_us, durable_us}
  nlohmann::json recordingStatus(const std::string& camera_id);
  // 카메라마다 상태를 다시 보고 바뀐 것만 알린다 — gap 이면 events.db recording.gap(심각), 돌아오면 recording.resumed,
  // on_recording_state. 감시 스레드가 1초마다 부른다(시험은 직접).
  void checkRecording();
  // 마지막 start 의 시작 복구(reconcile) 결과 — 감사 rec.recover 용. files 는 recoverFile 을 부른 파일이고, DEK 가 없어(파기됨)
  // 읽지 못한 고아는 그 목록 밖이라 key_missing 으로 따로 센다.
  nvr::store::ScanStats startupRecovery();

 private:
  struct Item;
  struct Camera;
  struct Volume;

  void recover();
  nvr::store::KeyResolver resolver();
  void recoverFile(const nvr::store::FileRow& f);
  // 시작 때 볼륨 판정. 쓸 수 없으면 reason 을 채우고 false.
  bool attachVolume(Volume& v, const std::vector<nvr::store::FileRow>& files, std::string& reason);
  // 실행 중 표식 확인(쓰기 스레드, 1초에 한 번까지)
  bool volumeUsable(Volume& v);
  void dropOldestGop(Camera& cam);
  void suspend(Volume& vol);
  void abandon(Camera& cam);
  void recoverAbandoned(Volume& vol);
  void enqueue(const std::string& camera_id, Item item);
  void run(Volume& vol);
  void process(Camera& cam, const Item& item);
  void handleFrame(Camera& cam, const nvr::Frame& f);
  bool openSegment(Camera& cam, const nvr::Frame& f);
  void openFile(Camera& cam, int64_t ts_us, uint16_t suite);
  // end_us: 세그먼트가 덮는 구간의 끝(다음 IDR 시각, 없으면 마지막 프레임 + 프레임 간격)
  void closeSegment(Camera& cam, int64_t end_us);
  void closeFile(Camera& cam, const char* state = "closed");
  void fail(Camera& cam, const std::exception& ex);
  // 카메라를 다른 active record 볼륨(없으면 spare)으로 옮긴다 — 옮겼으면 true 이고 지금 항목부터 새 볼륨이 쓴다(run 의 handOff)
  bool moveCamera(Camera& cam);
  // 비우는 볼륨에 열린 파일이 남지 않았으면 drained 로 둔다(mu_ 밖에서)
  void checkDrained(Volume& v);
  void handOff(Camera& cam, std::deque<Item> rest);
  int64_t now() const;
  // 쓰기 스레드가 디스크에 확인된 시각을 카메라에 옮긴다
  void noteDurable(Camera& cam);
  // events.db 에 카메라 이벤트를 넣는다(실패하면 로그)
  void emitEvent(const std::string& type, const std::string& camera_id, int severity, nlohmann::json data);
  // {state, reason}
  std::pair<std::string, std::string> evaluate(Camera& cam, int64_t now_us);

  db::Database& db_;
  nvr::store::RecIndex& index_;
  nvr::store::KeyRing& keys_;
  RecorderOptions opts_;

  std::mutex mu_;  // cams_ · 쓰기 스레드 시작/정지
  bool running_ = false;
  std::vector<std::unique_ptr<Volume>> volumes_;
  std::vector<Volume*> online_;  // 카메라를 붙일 볼륨(offline 제외)
  std::unique_ptr<nvr::store::FileIdAllocator> ids_;  // start 의 시작 복구 뒤에 만든다
  std::mutex recovery_mu_;
  nvr::store::ScanStats recovery_;
  std::atomic<int64_t> written_bytes_{0};
  std::atomic<int64_t> dropped_bytes_{0}, dropped_gops_{0};  // 암호 모듈 ERROR 동안 큐 상한으로 버린 양
  std::map<std::string, std::unique_ptr<Camera>> cams_;
  std::mutex state_mu_;  // Camera::state · state_since_us
  std::mutex monitor_mu_;
  std::condition_variable monitor_cv_;
  bool monitor_stop_ = false;
  std::thread monitor_;
};

}  // namespace nvr::server::record
