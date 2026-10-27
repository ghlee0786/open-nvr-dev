#pragma once
// 녹화기(PRD R2.1 · R2.2 · R2.3 · R6, 계약 7). 녹화 채널(stream 0)의 프레임을 IDR 정렬 세그먼트로 .nvb 에 암호화해
// 쓰고 recindex.db 에 세그먼트 · span · 파일을 남긴다.
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "common/common/interfaces.h"
#include "db/database.h"
#include "nvrcore/uuid.h"
#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::record {

struct RecorderOptions {
  std::vector<std::filesystem::path> volumes;
  nvr::Uuid node;
  nvr::store::FsyncPolicy fsync = nvr::store::FsyncPolicy::Segment;
};

class Recorder : public IFrameSink {
 public:
  Recorder(db::Database& db, nvr::store::RecIndex& index, nvr::store::KeyRing& keys, RecorderOptions opts);
  ~Recorder() override;  // stop
  Recorder(const Recorder&) = delete;
  Recorder& operator=(const Recorder&) = delete;

  // 볼륨을 등록하고 state=open 파일을 복구 스캔한 뒤 쓰기 스레드(볼륨마다 1개)를 띄운다.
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

 private:
  struct Item;
  struct Camera;
  struct Volume;

  void recover();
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

  db::Database& db_;
  nvr::store::RecIndex& index_;
  nvr::store::KeyRing& keys_;
  RecorderOptions opts_;

  std::mutex mu_;  // cams_ · 쓰기 스레드 시작/정지
  bool running_ = false;
  std::vector<std::unique_ptr<Volume>> volumes_;
  std::map<std::string, std::unique_ptr<Camera>> cams_;
};

}  // namespace nvr::server::record
