#include "record/recorder.h"

#include <algorithm>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <tuple>

#include <kcrypto/kcrypto.h>

#include "auth/audit_log.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/nal.h"
#include "nvrcore/time.h"
#include "nvrstore/recovery.h"
#include "record/paths.h"
#include "record/volume_marker.h"

namespace nvr::server::record {

namespace fs = std::filesystem;
namespace store = nvr::store;

namespace {

constexpr uint64_t kMaxFileBytes = 256ull << 20;
constexpr int64_t kMaxFileUs = 3600LL * 1'000'000;
// IDR 없이 이만큼 넘으면 그 프레임에서 파일을 닫고 다음 IDR 까지 버린다(PRD R2.1 · camera.long_gop size_hard)
constexpr uint64_t kHardFileBytes = 320ull << 20;
constexpr int64_t kLongGopUs = 30LL * 1'000'000;  // GOP 가 이보다 길면 camera.long_gop(R2.1 · R4)
constexpr int64_t kGapUs = 10LL * 1'000'000;      // now − durable_us 가 이보다 크면 녹화 공백(R15)
// 카메라 하나의 큐가 이만큼 밀리면(8 Mbps 로 1분) 디스크가 따라오지 못하는 것이다 — 메모리를 지키려고 다음 IDR 까지 버린다.
constexpr size_t kMaxQueueBytes = 64u << 20;

bool cryptoApproved() { return kc_get_state() == KC_STATE_APPROVED; }

store::SegmentRow segmentRow(const std::string& camera_id, int64_t file_id, const store::SegmentSummary& s) {
  store::SegmentRow r;
  r.camera_id = camera_id;
  r.stream = 0;
  r.file_id = file_id;
  r.seg_no = s.seg_no;
  r.start_us = s.start_us;
  r.end_us = s.end_us;
  r.offset = static_cast<int64_t>(s.offset);
  r.length = static_cast<int64_t>(s.length);
  r.frames = s.frames;
  r.kind = 1;  // continuous
  r.keyframes = s.keyframes;
  return r;
}

}  // namespace

struct Recorder::Item {
  enum class Kind { Info, Frame, Down } kind = Kind::Frame;
  nvr::StreamParams params;
  std::shared_ptr<const nvr::Frame> frame;
};

struct Recorder::Camera {
  std::string id;
  std::optional<nvr::Uuid> uuid;
  Volume* vol = nullptr;
  // vol->mu 로 지킨다
  std::deque<Item> queue;
  size_t queued_bytes = 0;
  bool ready = false, skipping = false;
  // 아래는 쓰기 스레드만 만진다
  nvr::StreamParams params;
  bool wait_idr = true;
  std::unique_ptr<store::BlockWriter> writer;
  int64_t file_id = 0, file_start_us = 0, file_end_us = 0, file_key_id = 0;
  std::string file_day;
  int64_t seg_start_us = 0, seg_target_us = 4'000'000;
  int64_t last_ts = 0, last_dt = 0;
  int64_t last_key_us = 0;
  bool long_gop_warned = false;
  bool moved = false;  // moveCamera 가 옮겼다 — run 이 지금 항목부터 새 볼륨에 넘긴다
  std::atomic<bool> file_open{false};  // 열린 파일이 있다(drained 판정 — 다른 스레드가 mu_ 안에서 읽는다)
  // 녹화 상태 판정(S5 R6) — 쓰기 스레드 · 수집 콜백이 쓰고 감시가 읽는다
  std::atomic<int64_t> durable_us{0}, first_seen_us{0};
  std::atomic<bool> channel_down{false}, write_failed{false};
  std::string state;  // 마지막으로 알린 상태(state_mu_)
  int64_t state_since_us = 0;
};

struct Recorder::Volume {
  fs::path path;
  int64_t id = 0;
  std::string role = "record";        // record · spare
  std::atomic<bool> failed{false};    // 쓰기 · 동기화 오류(store::IoError) — 받아들이기(acceptVolume) 전까지 쓰지 않는다
  std::atomic<bool> draining{false};  // drain 됨(state draining · drained) — 새 파일을 만들지 않는다
  bool drained = false;               // drained 로 기록했다(mu_)
  bool online = true;
  bool accepting = false;  // acceptVolume 이 잠금 밖에서 정리하는 중(mu_ 로 지킨다)
  // 실행 중 표식 확인 결과(다른 쓰기 스레드도 읽는다)와 그 시각(쓰기 스레드만)
  std::atomic<bool> marker_ok{true};
  int64_t marker_checked_us = 0;
  std::vector<int64_t> abandoned;  // 쓰다 버린 파일(state open) — 쓰기 스레드만 만진다
  std::mutex mu;
  std::condition_variable cv;
  std::vector<Camera*> ready;  // 큐에 일이 있는 카메라
  bool stop = false;
  std::thread th;
};

Recorder::Recorder(db::Database& db, store::RecIndex& index, store::KeyRing& keys, RecorderOptions opts)
    : db_(db), index_(index), keys_(keys), opts_(std::move(opts)) {}

Recorder::~Recorder() { stop(); }

void Recorder::start() {
  {
    std::lock_guard lk(mu_);
    if (running_) return;
    if (volumes_.empty()) {
      const auto files = index_.files();
      auto add = [&](const fs::path& p, const char* role) {
        auto v = std::make_unique<Volume>();
        v->path = p;
        v->role = role;
        v->id = index_.ensureVolume(p, role);
        for (const auto& row : index_.volumes())  // 다시 시작해도 비우기는 이어 간다
          if (row.id == v->id && (row.state == "draining" || row.state == "drained")) v->draining = true;
        volumes_.push_back(std::move(v));
      };
      for (const auto& p : opts_.volumes) add(p, "record");
      for (const auto& p : opts_.spare_volumes) add(p, "spare");
      std::vector<std::pair<Volume*, std::string>> offline;
      for (auto& v : volumes_) {
        std::string reason;
        v->online = attachVolume(*v, files, reason);
        if (v->online)
          online_.push_back(v.get());
        else
          offline.emplace_back(v.get(), reason);
      }
      for (const auto& [v, reason] : offline)
        reportVolumeOffline(index_.events(), opts_.audit, v->path, v->id, reason, online_.empty());
    }
  }
  recover();
  // 번호는 볼륨의 .nvb 이름까지 본 고수위 다음부터 — 시작 복구(고아 색인) 뒤에 만든다(PRD R2.3).
  ids_ = std::make_unique<store::FileIdAllocator>(index_);
  std::lock_guard lk(mu_);
  for (auto& v : volumes_) {
    if (!v->online) continue;
    v->stop = false;
    v->th = std::thread([this, vol = v.get()] { run(*vol); });
  }
  running_ = true;
  monitor_stop_ = false;
  monitor_ = std::thread([this] {
    std::unique_lock ml(monitor_mu_);
    while (!monitor_cv_.wait_for(ml, std::chrono::seconds(1), [this] { return monitor_stop_; })) {
      ml.unlock();
      try {
        // 암호 모듈 ERROR 면 평문 DEK 캐시를 제로화한다(S5 R5 · PRD R1.5) — 프레임이 오지 않아도
        if (!cryptoApproved()) keys_.clear();
        checkRecording();
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"msg", "녹화 상태 감시 실패"}, {"error", e.what()}});
      }
      ml.lock();
    }
  });
}

bool Recorder::attachVolume(Volume& v, const std::vector<store::FileRow>& files, std::string& reason) {
  const bool used = std::any_of(files.begin(), files.end(), [&](const auto& f) { return f.volume_id == v.id; });
  const auto marker = readVolumeMarker(v.path);
  const std::string node = opts_.node.str();
  bool online = false;
  const char* mark = nullptr;  // 표식을 새로 쓰는 까닭
  if (marker && marker->volume_id == v.id && marker->node == node) {
    online = true;
  } else if (marker) {
    // 다른 볼륨의 표식: 이 녹화기의 다른 볼륨 것이면 같은 디스크를 두 경로로 붙였다. 다른 노드(PC)의 표식은 번호가 같아도 남의 것이다.
    const bool other = marker->node == node && std::any_of(volumes_.begin(), volumes_.end(),
                                                            [&](const auto& o) { return o->id == marker->volume_id; });
    if (other) {
      reason = "duplicate";
    } else if (!used) {
      online = true;  // 행이 없다(색인을 새로 만들었다 · 처음 붙인 디스크) — 이 볼륨으로 표식을 다시 쓴다
      mark = "다른 id 표식 · 행 없음";
    } else {
      reason = "foreign";
    }
  } else {
    std::error_code ec;
    // 녹화가 있었던 볼륨인데 rec 폴더가 없거나 비었으면 마운트가 빠졌거나 디스크를 바꾼 것이다.
    const bool has_recordings = fs::is_directory(v.path / "rec", ec) && !fs::is_empty(v.path / "rec", ec) && !ec;
    online = !used || has_recordings;
    if (online)
      mark = used ? "표식 전 판의 볼륨" : "새 볼륨";
    else
      reason = fs::exists(v.path, ec) ? "replaced" : "missing";
  }
  if (online && mark) {
    try {
      writeVolumeMarker(v.path, v.id, node);
      nvr::log::json({{"level", "info"}, {"event", "storage.volume_marked"}, {"volume", utf8Path(v.path)},
                      {"reason", mark}});
    } catch (const std::exception& e) {
      // 읽기 전용 · 가득 찬 볼륨 하나 때문에 서버 전체가 서지 않게 그 볼륨만 뺀다.
      nvr::log::json({{"level", "error"}, {"event", "storage.volume_marker_failed"}, {"error", e.what()}});
      online = false;
      reason = "marker_write_failed";
    }
  }
  std::string state = "active";
  for (const auto& row : index_.volumes())
    if (row.id == v.id) state = row.state;
  if (online && state == "offline") {
    index_.setVolumeState(v.id, "active", nvr::nowUs());
  } else if (!online && state != "offline") {
    index_.setVolumeState(v.id, "offline", nvr::nowUs());
  }
  return online;
}

bool Recorder::volumeUsable(Volume& v) {
  const int64_t now = nvr::nowUs();
  if (now - v.marker_checked_us < 1'000'000) return v.marker_ok;
  v.marker_checked_us = now;
  const bool ok = volumeMarkerMatches(v.path, v.id, opts_.node.str());
  if (ok == v.marker_ok) return ok;
  v.marker_ok = ok;
  if (ok) {
    index_.setVolumeState(v.id, "active", now);
    nvr::log::json({{"level", "info"}, {"event", "storage.volume_marker_back"}, {"volume", utf8Path(v.path)}});
    return true;
  }
  bool any = false;  // 아직 쓰는 다른 볼륨이 있나(다른 쓰기 스레드의 값은 대략이다)
  {
    std::lock_guard g(mu_);
    for (const Volume* o : online_)
      if (o != &v && o->marker_ok) any = true;
  }
  index_.setVolumeState(v.id, "offline", now);
  reportVolumeOffline(index_.events(), opts_.audit, v.path, v.id, "marker_removed", !any);
  return false;
}

VolumeAcceptResult Recorder::acceptVolume(int64_t volume_id) {
  const std::string node = opts_.node.str();
  const VolumeMarker mine{volume_id, node};
  Volume* v = nullptr;
  {
    // 확인과 「받아들이는 중」 표시만 잠금 안에서 — 파일 확인 · 세그먼트 정리는 오래 걸릴 수 있어 잠금 밖에서 한다(그동안
    // 다른 카메라의 녹화 큐 · 같은 수집 콜백의 라이브가 멈추지 않게, 리뷰 M6).
    std::lock_guard lk(mu_);
    for (auto& o : volumes_)
      if (o->id == volume_id) v = o.get();
    if (!v) throw std::out_of_range("녹화기의 볼륨이 아니다");
    const auto marker = readVolumeMarker(v->path);
    if (v->online && !v->failed && marker == mine) throw std::logic_error("이미 쓰고 있는 볼륨이다");
    if (v->accepting) throw std::logic_error("이미 받아들이는 중이다");
    if (marker && !(marker == mine))
      throw std::logic_error("다른 볼륨 · 다른 노드의 표식이 있는 디스크다 — 그 디스크를 이 볼륨으로 받아들이지 않는다");
    std::error_code ec;
    if (!fs::is_directory(v->path, ec))
      throw std::logic_error("볼륨 경로가 없다(마운트가 빠졌다) — 디스크를 붙인 뒤 받아들인다");
    v->accepting = true;
  }
  struct Done {
    Recorder* r;
    Volume* v;
    ~Done() {
      std::lock_guard lk(r->mu_);
      v->accepting = false;
    }
  } done{this, v};
  // 표식을 먼저 쓴다 — 쓰지 못하면(std::runtime_error) 행을 바꾸지 않는다.
  writeVolumeMarker(v->path, v->id, node);
  VolumeAcceptResult out;
  std::error_code ec;
  for (const auto& f : index_.files()) {
    if (f.volume_id != volume_id || fs::exists(fromUtf8(f.path), ec)) continue;
    if (f.locked) {
      ++out.kept_locked;
      continue;
    }
    // 파일이 없는 녹화는 타임라인 · 재생에서 뺀다(세그먼트 · span — 파일마다 따로 커밋해 녹화 커밋이 사이에 낀다). 행은 감사
    // 흔적으로 남기고 보존이 나중에 지운다.
    index_.dropSegments(f.id);
    if (out.lost_files.size() < VolumeAcceptResult::kListedFiles) out.lost_files.push_back(f.id);
    ++out.lost;
  }
  index_.setVolumeState(v->id, "active", nvr::nowUs());
  std::lock_guard lk(mu_);
  v->marker_ok = true;
  {
    std::lock_guard vk(v->mu);  // 쓰기 스레드가 failed 를 본 뒤 잠들기 전에 바꾸지 않게
    v->failed = false;
  }
  v->cv.notify_one();  // 버린 파일 복구(run 의 recoverable)
  v->marker_checked_us = 0;
  if (!v->online) {
    v->online = true;
    online_.push_back(v);
    if (running_) {
      v->stop = false;
      v->th = std::thread([this, v] { run(*v); });
    }
  }
  return out;
}

size_t Recorder::queuedBytes() {
  std::lock_guard g(mu_);
  size_t total = 0;
  for (auto& [id, c] : cams_) {
    std::lock_guard vk(c->vol->mu);
    total += c->queued_bytes;
  }
  return total;
}

// 큐 앞에서 프레임을 하나 이상 빼고, 다음 키 프레임(또는 빈 큐)까지 뺀다.
void Recorder::dropOldestGop(Camera& cam) {
  bool removed_frame = false;
  while (!cam.queue.empty()) {
    const Item& it = cam.queue.front();
    if (removed_frame && it.frame && it.frame->key) break;
    if (it.frame) {
      removed_frame = true;
      cam.queued_bytes -= it.frame->data.size();
      dropped_bytes_ += static_cast<int64_t>(it.frame->data.size());
    }
    cam.queue.pop_front();
  }
  if (removed_frame) ++dropped_gops_;
}

void Recorder::stop() {
  {
    std::lock_guard lk(mu_);
    if (!running_) return;
    running_ = false;
  }
  {
    std::lock_guard ml(monitor_mu_);
    monitor_stop_ = true;
  }
  monitor_cv_.notify_all();
  if (monitor_.joinable()) monitor_.join();
  for (auto& v : volumes_) {
    if (!v->th.joinable()) continue;
    {
      std::lock_guard lk(v->mu);
      v->stop = true;
    }
    v->cv.notify_all();
    v->th.join();
  }
}

// 비정상 종료로 state=open 으로 남은 파일: 마지막으로 인덱스된 세그먼트 뒤부터 훑어 남은 세그먼트를 넣고 닫는다.
store::KeyResolver Recorder::resolver() {
  return [this](uint64_t id) -> std::shared_ptr<const store::DataKey> {
    auto k = keys_.byId(static_cast<int64_t>(id));
    if (!k) return nullptr;
    auto d = std::make_shared<store::DataKey>();
    d->key_id = id;
    d->suite = static_cast<kc_suite>(k->suite);
    d->day = static_cast<uint32_t>(std::stoul(k->day));
    d->dek = std::move(k->dek);
    return d;
  };
}

// 시작 때 맞추기(PRD R2.3): 고아 .nvb 색인 · 파일이 없는 행 정리 · open 행 recoverFile · deleting 마저 지우기. offline 볼륨
// (attachVolume 이 state 를 offline 으로 둔 볼륨)은 recindex 가 건너뛴다 — 볼륨이 붙을 때 다시 한다.
void Recorder::recover() {
  const auto st = index_.reconcile(resolver());
  {
    std::lock_guard g(recovery_mu_);
    recovery_ = st;
  }
  // 파일이 없는 행(지우지 않고 타임라인에서만 뺐다): 잠긴 행이면 없는 증거 녹화 — 경보(사람이 확인).
  for (const auto& m : st.missing) {
    const nlohmann::json detail = {{"camera", m.camera_id}, {"file_id", m.file_id}, {"start_us", m.start_us},
                                   {"end_us", m.end_us}, {"locked", m.locked}};
    nvr::log::json({{"level", m.locked ? "critical" : "warn"}, {"event", "rec.file_missing"}, {"detail", detail}});
    if (!m.locked) continue;
    try {
      nvr::dto::Event e;
      e.id = nvr::Uuid::generate().str();
      e.camera_id = m.camera_id;
      e.type = "recording.locked_missing";
      e.severity = 4;
      e.start_us = e.end_us = nvr::nowUs();
      e.source = "recorder";
      e.data = detail;
      index_.events().insert(e);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "rec.file_missing_report_failed"}, {"error", e.what()}});
    }
  }
  nlohmann::json files = nlohmann::json::array();
  for (const auto& f : st.files)
    files.push_back({{"file_id", f.file_id}, {"cam", f.camera_id}, {"state", f.state},
                     {"truncated_bytes", f.truncated_bytes}, {"auth_failed", f.auth_failed}});
  nvr::log::json({{"level", st.damaged || st.missing_rows ? "warn" : "info"},
                  {"event", "rec.recover"},
                  {"indexed", st.indexed},
                  {"recovered", st.recovered},
                  {"damaged", st.damaged},
                  {"key_missing", st.key_missing},
                  {"missing_rows", st.missing_rows},
                  {"deletes_finished", st.deletes_finished},
                  {"files", files}});
}

void Recorder::recoverFile(const store::FileRow& f) {
  {
    std::string state = "recovered";
    int64_t end_us = f.end_us, size = f.size;
    std::optional<int64_t> last_seq;
    size_t added = 0;
    try {
      uint64_t from = store::kFileHeaderSize;
      for (const auto& s : index_.segments(f.camera_id, f.stream, f.start_us, INT64_MAX)) {
        if (s.file_id != f.id) continue;
        from = std::max<uint64_t>(from, static_cast<uint64_t>(s.offset + s.length));
        end_us = std::max(end_us, s.end_us);
      }
      auto r = store::recoverFile(fromUtf8(f.path), resolver(), from);
      for (const auto& s : r.segments) {
        auto row = segmentRow(f.camera_id, f.id, s);
        row.stream = f.stream;
        index_.addSegment(row);
        end_us = std::max(end_us, s.end_us);
      }
      added = r.segments.size();
      size = static_cast<int64_t>(r.valid_end);
      last_seq = r.last_seq;
      // 꼬리 잘림은 비정상 종료의 정상 결과이다. 가운데 레코드의 인증 실패 · seq 틈은 손상이다.
      if (r.auth_failed > 0 || r.seq_gaps > 0) state = "damaged";
      else if (r.closed) state = "closed";
      nvr::log::json({{"msg", "녹화 파일 복구"}, {"cam", f.camera_id}, {"file_id", f.id}, {"segments", added},
                      {"truncated", r.truncated}, {"auth_failed", r.auth_failed}, {"state", state}});
    } catch (const std::exception& ex) {
      state = "damaged";
      nvr::log::json({{"level", "error"}, {"msg", "녹화 파일 복구 실패"}, {"cam", f.camera_id}, {"file_id", f.id},
                      {"detail", ex.what()}});
    }
    index_.updateFile(f.id, end_us, size, state, last_seq);
  }
}

void Recorder::onStreamInfo(const std::string& camera_id, int stream, const nvr::StreamParams& params) {
  if (stream != 0) return;
  Item it;
  it.kind = Item::Kind::Info;
  it.params = params;
  enqueue(camera_id, std::move(it));
}

void Recorder::onFrame(const std::string& camera_id, int stream, std::shared_ptr<const nvr::Frame> frame) {
  if (stream != 0 || !frame || frame->track != nvr::Track::Video) return;
  Item it;
  it.frame = std::move(frame);
  enqueue(camera_id, std::move(it));
}

void Recorder::onChannelDown(const std::string& camera_id, int stream) {
  if (stream != 0) return;
  Item it;
  it.kind = Item::Kind::Down;
  enqueue(camera_id, std::move(it));
}

void Recorder::enqueue(const std::string& camera_id, Item item) {
  Camera* cam;
  size_t cameras = 1;
  std::unique_lock g(mu_);
  {
    if (!running_ || online_.empty()) return;
    auto& c = cams_[camera_id];
    if (!c) {
      c = std::make_unique<Camera>();
      c->id = camera_id;
      c->uuid = nvr::Uuid::parse(camera_id);
      // 카메라는 처음 본 순서로 record 볼륨에 나눠 붙인다(볼륨마다 쓰기 스레드 1개). spare 는 record 가 없을 때만.
      std::vector<Volume*> rec;
      for (Volume* v : online_)
        if (v->role == "record" && !v->draining && !v->failed) rec.push_back(v);
      const auto& pool = rec.empty() ? online_ : rec;
      c->vol = pool[(cams_.size() - 1) % pool.size()];
      c->first_seen_us = now();
    }
    cam = c.get();
    if (item.kind == Item::Kind::Down) cam->channel_down = true;
    if (item.kind == Item::Kind::Frame) cam->channel_down = false;
    cameras = cams_.size();
  }
  Volume& vol = *cam->vol;
  {
    std::lock_guard lk(vol.mu);
    g.unlock();  // 볼륨 잠금을 잡은 뒤 놓는다 — 그 사이에 moveCamera(mu_ + 두 볼륨 잠금)가 카메라를 옮기지 못하게
    if (item.frame && !cryptoApproved()) {
      // ERROR 동안 큐는 모든 카메라를 합쳐 kMaxQueueBytes — 카메라마다 몫을 넘으면 가장 오래된 GOP 부터 버린다(PRD R15).
      const size_t share = kMaxQueueBytes / cameras, n = item.frame->data.size();
      if (dropped_bytes_ == 0 && cam->queued_bytes + n > share)
        nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "암호 모듈 오류 중 녹화 큐가 상한에 닿아 오래된 GOP 를 버린다"}});
      while (cam->queued_bytes + n > share && !cam->queue.empty()) dropOldestGop(*cam);
      if (n > share) {
        dropped_bytes_ += static_cast<int64_t>(n);
        return;
      }
    }
    if (item.kind == Item::Kind::Frame) {
      if (cam->skipping) {
        if (!item.frame->key || cam->queued_bytes >= kMaxQueueBytes) return;
        cam->skipping = false;
      } else if (cam->queued_bytes >= kMaxQueueBytes) {
        // 세그먼트에 구멍이 생기지 않게 끊김으로 알리고 다음 IDR 부터 다시 받는다.
        cam->skipping = true;
        item = Item{Item::Kind::Down, {}, nullptr};
        nvr::log::json({{"level", "warn"}, {"cam", camera_id}, {"msg", "녹화 큐가 넘쳐 다음 IDR 까지 버린다"}});
      }
    }
    if (item.frame) cam->queued_bytes += item.frame->data.size();
    cam->queue.push_back(std::move(item));
    if (!cam->ready) {
      cam->ready = true;
      vol.ready.push_back(cam);
    }
  }
  vol.cv.notify_one();
}

void Recorder::run(Volume& vol) {
  std::unique_lock lk(vol.mu);
  // 버린 파일은 쓸 수 있는 볼륨이 되면(받아들이기 · 암호 모듈 복귀) 새 일이 없어도 닫는다 — 카메라가 다른 볼륨으로 옮겨 가
  // 이 큐가 비어 있어도(R2.6 장애). abandoned 는 이 스레드만 만진다.
  auto recoverable = [&] { return !vol.abandoned.empty() && !vol.failed; };
  for (;;) {
    vol.cv.wait(lk, [&] { return vol.stop || !vol.ready.empty() || recoverable(); });
    if (!cryptoApproved()) {
      // 평문으로 쓸 수 없다(PRD R15): 큐는 그대로 두고(64 MiB 상한은 enqueue) 1초마다 다시 본다. stop 이면 큐를 버린다.
      if (vol.stop) break;
      lk.unlock();
      suspend(vol);
      lk.lock();
      vol.cv.wait_for(lk, std::chrono::seconds(1), [&] { return vol.stop; });
      continue;
    }
    if (vol.ready.empty() && !recoverable()) break;  // stop 이고 남은 일이 없다
    if (recoverable()) {  // failed 인 동안은 복구하지 않는다 — 죽은 디스크를 읽어 damaged 로 굳히지 않게(받아들인 뒤 한다)
      lk.unlock();
      recoverAbandoned(vol);
      lk.lock();
    }
    if (const int64_t bytes = dropped_bytes_.exchange(0); bytes > 0) {
      lk.unlock();
      nvr::dto::Event ev;
      ev.id = nvr::Uuid::generate().str();
      ev.type = "recording.gap";
      ev.severity = 3;
      ev.start_us = ev.end_us = nvr::nowUs();
      ev.source = "recorder";
      ev.data = {{"reason", "crypto"}, {"dropped_bytes", bytes}, {"dropped_gops", dropped_gops_.exchange(0)}};
      try {
        index_.events().insert(ev);
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"msg", "녹화 공백 이벤트 저장 실패"}, {"error", e.what()}});
      }
      lk.lock();
    }
    auto ready = std::move(vol.ready);
    vol.ready.clear();
    for (Camera* c : ready) {
      std::deque<Item> items;
      items.swap(c->queue);
      c->queued_bytes = 0;
      c->ready = false;
      lk.unlock();
      size_t done = 0;
      // 도중에 모듈이 ERROR 가 되면 남은 항목을 큐 앞으로 되돌린다(파일 · 행을 새로 만들지 않게).
      while (done < items.size() && cryptoApproved()) {
        process(*c, items[done++]);
        if (c->moved) {  // 이 항목(IDR)부터 새 볼륨의 쓰기 스레드가 한다
          c->moved = false;
          --done;
          break;
        }
      }
      if (c->vol != &vol) {
        handOff(*c, std::deque<Item>(std::make_move_iterator(items.begin() + static_cast<std::ptrdiff_t>(done)),
                                     std::make_move_iterator(items.end())));
        lk.lock();
        continue;
      }
      lk.lock();
      if (done < items.size()) {
        for (size_t i = done; i < items.size(); ++i)
          if (items[i].frame) c->queued_bytes += items[i].frame->data.size();
        c->queue.insert(c->queue.begin(), std::make_move_iterator(items.begin() + static_cast<std::ptrdiff_t>(done)),
                        std::make_move_iterator(items.end()));
        if (!c->ready) {
          c->ready = true;
          vol.ready.push_back(c);
        }
      }
    }
  }
  lk.unlock();
  std::vector<Camera*> mine;
  {
    std::lock_guard g(mu_);
    for (auto& [id, c] : cams_)
      if (c->vol == &vol) mine.push_back(c.get());
  }
  for (Camera* c : mine) {
    try {
      closeFile(*c);
    } catch (const std::exception& ex) {
      fail(*c, ex);
    }
    c->wait_idr = true;
  }
}

void Recorder::process(Camera& cam, const Item& item) {
  try {
    switch (item.kind) {
      case Item::Kind::Info: {
        const auto& p = item.params;
        // 코덱 · 파라미터셋이 바뀌면 SEG_BEGIN 의 params 가 틀리게 되므로 세그먼트를 끊고 다음 IDR 부터 새로 연다.
        const bool changed = p.codec != cam.params.codec || p.extradata != cam.params.extradata ||
                             p.width != cam.params.width || p.height != cam.params.height;
        if (changed && cam.writer && cam.writer->inSegment()) {
          closeSegment(cam, cam.last_ts + cam.last_dt);
          cam.wait_idr = true;
        }
        cam.params = p;
        break;
      }
      case Item::Kind::Frame:
        handleFrame(cam, *item.frame);
        break;
      case Item::Kind::Down:
        closeFile(cam);
        cam.wait_idr = true;
        break;
    }
  } catch (const std::exception& ex) {
    fail(cam, ex);
  }
}

void Recorder::handleFrame(Camera& cam, const nvr::Frame& f) {
  if (f.data.empty()) return;
  auto in_segment = [&] { return cam.writer && cam.writer->inSegment(); };
  auto file_boundary = [&](int64_t ts) {
    return cam.writer && (cam.writer->size() >= kMaxFileBytes || ts - cam.file_start_us >= kMaxFileUs ||
                          nvr::dayOf(ts) != cam.file_day);
  };
  // 시각이 뒤로 가거나 크게 뛰면(RTSP 의 discontinuity) 세그먼트 시각이 어긋나므로 끊는다.
  if (f.discontinuity && in_segment()) {
    closeSegment(cam, cam.last_ts + cam.last_dt);
    cam.wait_idr = true;
  }
  // 표시 없이 시각이 1초 넘게 뒤로 갔다 — 한 파일 안의 시각이 줄지 않게 파일을 닫고 다음 IDR 부터 새 파일(S5 R4). B-프레임의
  // 표시 순서 뒤바뀜(몇 프레임)은 건드리지 않는다.
  if (cam.writer && cam.last_ts != 0 && cam.last_ts - f.ts_us > 1'000'000) {
    closeFile(cam);
    noteDurable(cam);
    cam.wait_idr = true;
  }
  if (!f.key && cam.wait_idr) return;  // 첫 IDR 전 프레임은 디코딩할 수 없다
  // IDR 없이 320 MiB 를 넘는다 — 그 프레임에서 세그먼트 · 파일을 닫고 다음 IDR 까지 버린다
  if (!f.key && cam.writer && cam.writer->size() + f.data.size() > kHardFileBytes) {
    closeSegment(cam, f.ts_us);
    closeFile(cam);
    noteDurable(cam);
    cam.wait_idr = true;
    cam.last_key_us = 0;
    if (!cam.long_gop_warned) {
      cam.long_gop_warned = true;
      emitEvent("camera.long_gop", cam.id, 1, {{"reason", "size_hard"}, {"bytes", kHardFileBytes}});
    }
    return;
  }
  if (f.key) {
    // 끊김(채널 끊김 · discontinuity · 큐 버림 — wait_idr) 뒤 첫 IDR 은 GOP 를 재지 않는다(끊긴 시간은 GOP 가 아니다, 리뷰 7d6c M1)
    if (!cam.wait_idr && cam.last_key_us != 0 && f.ts_us > cam.last_key_us) {
      const int64_t gop = f.ts_us - cam.last_key_us;
      if (gop <= kLongGopUs) {
        cam.long_gop_warned = false;
      } else if (!cam.long_gop_warned) {
        cam.long_gop_warned = true;
        emitEvent("camera.long_gop", cam.id, 1, {{"reason", "gop"}, {"gop_us", gop}});
      }
    }
    cam.last_key_us = f.ts_us;
    if (in_segment() && (f.ts_us - cam.seg_start_us >= cam.seg_target_us || file_boundary(f.ts_us)))
      closeSegment(cam, f.ts_us);
    if (!in_segment() && file_boundary(f.ts_us)) closeFile(cam);
    if (!in_segment() && !openSegment(cam, f)) {
      cam.wait_idr = true;
      return;
    }
    cam.wait_idr = false;
  }
  if (cam.last_ts != 0 && f.ts_us > cam.last_ts) cam.last_dt = f.ts_us - cam.last_ts;
  cam.last_ts = f.ts_us;
  if (opts_.before_write) opts_.before_write(cam.vol->path);
  cam.writer->writeFrame(f);
  noteDurable(cam);
  written_bytes_ += static_cast<int64_t>(f.data.size());
}

int64_t Recorder::now() const { return opts_.now_us ? opts_.now_us() : nvr::nowUs(); }

void Recorder::noteDurable(Camera& cam) {
  if (cam.writer && cam.writer->durableUs() > cam.durable_us) cam.durable_us = cam.writer->durableUs();
}

void Recorder::emitEvent(const std::string& type, const std::string& camera_id, int severity, nlohmann::json data) {
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.type = type;
  ev.camera_id = camera_id;
  ev.severity = severity;
  ev.start_us = ev.end_us = now();
  ev.source = "recorder";
  ev.data = std::move(data);
  try {
    index_.events().insert(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"msg", "녹화 이벤트 저장 실패"}, {"type", type}, {"error", e.what()}});
  }
}

std::pair<std::string, std::string> Recorder::evaluate(Camera& cam, int64_t now_us) {
  const auto c = db::CameraRepo(db_).get(cam.id);
  if (!c || !c->enabled || c->recording.mode == "off") return {"not_recording", ""};
  const int64_t seen = cam.durable_us ? cam.durable_us.load() : cam.first_seen_us.load();
  if (now_us - seen <= kGapUs) return {"recording", ""};
  if (!cryptoApproved()) return {"gap", "crypto"};
  Volume* vol;  // moveCamera 가 mu_ 안에서 바꾼다
  {
    std::lock_guard lk(mu_);
    vol = cam.vol;
  }
  if (cam.write_failed || (vol && (!vol->marker_ok || vol->failed))) return {"gap", "disk"};
  if (cam.channel_down) return {"gap", "camera"};
  return {"gap", "unknown"};
}

nlohmann::json Recorder::recordingStatus(const std::string& camera_id) {
  Camera* cam = nullptr;
  {
    std::lock_guard lk(mu_);
    if (auto it = cams_.find(camera_id); it != cams_.end()) cam = it->second.get();
  }
  if (!cam) return {{"camera", camera_id}, {"state", "unknown"}};
  const auto [state, reason] = evaluate(*cam, now());
  nlohmann::json out = {{"camera", camera_id}, {"state", state}, {"durable_us", cam->durable_us.load()}};
  if (!reason.empty()) out["reason"] = reason;
  std::lock_guard sl(state_mu_);
  out["since_us"] = cam->state == state ? cam->state_since_us : now();
  return out;
}

void Recorder::checkRecording() {
  std::vector<Camera*> cams;
  {
    std::lock_guard lk(mu_);
    for (auto& [id, c] : cams_) cams.push_back(c.get());
  }
  const int64_t t = now();
  for (Camera* cam : cams) {
    const auto [state, reason] = evaluate(*cam, t);
    std::string before;
    {
      std::lock_guard sl(state_mu_);
      if (cam->state == state) continue;
      before = cam->state;
      cam->state = state;
      cam->state_since_us = t;
    }
    if (before.empty() && state == "recording") continue;  // 처음 본 정상 상태는 알리지 않는다
    if (state == "gap")
      emitEvent("recording.gap", cam->id, 3, {{"reason", reason}, {"durable_us", cam->durable_us.load()}});
    else if (before == "gap" && state == "recording")
      emitEvent("recording.resumed", cam->id, 1, {{"durable_us", cam->durable_us.load()}});
    if (opts_.on_recording_state) {
      nlohmann::json j = {{"camera", cam->id}, {"state", state}, {"since_us", t}};
      if (!reason.empty()) j["reason"] = reason;
      opts_.on_recording_state(j);
    }
  }
}

bool Recorder::openSegment(Camera& cam, const nvr::Frame& f) {
  // 설정은 세그먼트를 열 때마다 읽는다 — segment_seconds 의 새 값은 다음 세그먼트부터(PRD R4).
  auto c = db::CameraRepo(db_).get(cam.id);
  if (!c || !c->enabled || c->recording.mode == "off" || !cam.uuid) {
    closeFile(cam);
    return false;
  }
  if (cam.vol->failed || cam.vol->draining || !volumeUsable(*cam.vol)) {
    closeFile(cam);  // 장애 · 표식이 사라진 볼륨에는 새 세그먼트를 쓰지 않는다(빈 마운트 지점 · 시스템 디스크에 쓰지 않게)
    moveCamera(cam);  // 다른 볼륨이 있으면 이 IDR 부터 거기에(PRD R2.6) — 없으면 멈추고 gap{disk}
    return false;
  }
  const auto suite =
      static_cast<uint16_t>(c->recording.cipher_suite == "LEA256-GCM" ? KC_SUITE_LEA256_GCM : KC_SUITE_ARIA256_GCM);
  cam.seg_target_us = std::clamp(c->recording.segment_seconds, 1, 60) * 1'000'000LL;
  if (!cam.writer) openFile(cam, f.ts_us, suite);

  store::SegmentInfo si;
  si.start_us = f.ts_us;
  si.codec = f.codec;
  si.width = cam.params.width;
  si.height = cam.params.height;
  si.fps = cam.params.fps;
  si.params = cam.params.extradata;
  // IDR 에 붙은 파라미터셋이 StreamParams 보다 새것이다(카메라가 중간에 바꿀 수 있다).
  nvr::nal::ParamSets ps;
  nvr::nal::collectParamSets(f.codec, f.data, ps);
  if (ps.complete(f.codec)) {
    si.params = nvr::nal::toAnnexB(ps, f.codec);
    if (auto wh = nvr::nal::spsResolution(f.codec, ps.sps)) std::tie(si.width, si.height) = *wh;
  }
  cam.writer->beginSegment(si);
  cam.seg_start_us = f.ts_us;
  return true;
}

// 파일 열기 순서(PRD R2.3): ① DEK(keys.db FULL 커밋) ② file_id(FileIdAllocator — 볼륨 이름까지 본 고수위 다음) ③ 배타 생성 ·
// 헤더(kdf 1 = KBKDF(DEK)) · fdatasync — 같은 이름이 있으면 덮어쓰지 않고 다음 번호(1,000번까지) ④ rec_files 행(open) 커밋.
// ③ 뒤 ④ 전에 꺼지면 행 없는 파일이 남고 다음 시작의 reconcile 이 고아로 색인한다.
void Recorder::openFile(Camera& cam, int64_t ts_us, uint16_t suite) {
  const std::string day = nvr::dayOf(ts_us);
  auto k = keys_.getOrCreate(store::DekScope::Rec, cam.id, day, suite);
  auto dk = std::make_shared<store::DataKey>();
  dk->key_id = static_cast<uint64_t>(k.key_id);
  dk->suite = static_cast<kc_suite>(k.suite);
  dk->day = static_cast<uint32_t>(std::stoul(day));
  dk->dek = std::move(k.dek);
  store::FileHeaderInfo h;
  h.camera = *cam.uuid;
  h.key_id = dk->key_id;
  h.created_us = ts_us;
  h.stream = 0;
  h.node = opts_.node;
  uint64_t id = 0;
  fs::path path;
  for (int attempt = 0;; ++attempt) {
    id = ids_->next();
    path = store::recFilePath(cam.vol->path, cam.id, day, id);
    h.file_id = id;
    try {
      cam.writer = store::BlockWriter::create(path, h, dk, opts_.fsync);
      break;
    } catch (const store::FileExists&) {
      // 이전 판 사본 DB · 지운 행 — 그 번호의 파일이 디스크에 있다. 덮어쓰지 않고 다음 번호로.
      nvr::log::json({{"level", "warn"}, {"event", "rec.file_exists"}, {"cam", cam.id}, {"file_id", id}});
      if (attempt >= 1000) throw;
    }
  }
  store::FileRow row;
  row.id = static_cast<int64_t>(id);
  row.camera_id = cam.id;
  row.stream = 0;
  row.volume_id = cam.vol->id;
  row.path = utf8Path(path);
  row.key_id = k.key_id;
  row.day = day;
  row.start_us = row.end_us = ts_us;
  row.size = static_cast<int64_t>(cam.writer->size());
  row.state = "open";
  try {
    index_.createFile(row);
  } catch (...) {
    cam.writer.reset();  // 정상으로 닫힌 행 없는 파일 — 다음 시작의 reconcile 이 고아로 색인한다
    throw;
  }
  cam.file_id = row.id;
  cam.file_key_id = k.key_id;
  cam.file_start_us = cam.file_end_us = ts_us;
  cam.file_day = day;
  cam.write_failed = false;
  cam.file_open = true;
}

void Recorder::closeSegment(Camera& cam, int64_t end_us) {
  auto s = cam.writer->endSegment();
  auto row = segmentRow(cam.id, cam.file_id, s);
  // 세그먼트는 [start, 다음 IDR) 을 덮는다 — 이어진 세그먼트 사이에 틈이 없고 길이가 목표 이상이 된다.
  row.end_us = std::max(s.end_us, end_us);
  index_.addSegment(row);
  cam.file_end_us = std::max(cam.file_end_us, row.end_us);
  index_.updateFile(cam.file_id, cam.file_end_us, static_cast<int64_t>(cam.writer->size()), "open");
  noteDurable(cam);
}

void Recorder::closeFile(Camera& cam, const char* state) {
  if (!cam.writer) return;
  if (opts_.before_close) opts_.before_close(cam.vol->path);
  if (cam.writer->inSegment()) closeSegment(cam, cam.last_ts + cam.last_dt);
  const auto sum = cam.writer->close(store::CloseReason::Stop);
  noteDurable(cam);
  index_.updateFile(cam.file_id, cam.file_end_us, static_cast<int64_t>(sum.size), state, sum.last_seq);
  // 파일 밖 무결성 앵커(PRD R2.2 · R8.11): 감사 체인에 rec.file_close — 통째 삭제 · FILE_END 잘라 내기를 잡는다.
  if (opts_.audit) {
    try {
      auth::AuditEvent ev;
      ev.action = "rec.file_close";
      ev.category = "retention";
      ev.target = std::to_string(cam.file_id);
      ev.detail = {{"file_id", cam.file_id}, {"camera", cam.id}, {"key_id", cam.file_key_id}, {"last_seq", sum.last_seq},
                   {"file_end_tag", nvr::hexEncode(sum.file_end_tag)}};
      opts_.audit->write(ev);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "rec.file_close_audit_failed"}, {"file_id", cam.file_id},
                      {"error", e.what()}});
    }
  }
  cam.writer.reset();
  cam.file_id = 0;
  cam.last_ts = 0;  // 다음 연결의 첫 프레임까지의 틈을 프레임 간격으로 잘못 재지 않게
  cam.file_open = false;
  if (cam.vol->draining) checkDrained(*cam.vol);
}

void Recorder::suspend(Volume& vol) {
  std::vector<Camera*> mine;
  {
    std::lock_guard g(mu_);
    for (auto& [id, c] : cams_)
      if (c->vol == &vol && c->writer) mine.push_back(c.get());
  }
  for (Camera* c : mine) {
    nvr::log::json({{"level", "warn"}, {"cam", c->id}, {"file_id", c->file_id},
                    {"msg", "암호 모듈이 APPROVED 가 아니라 녹화를 멈춘다 — 열린 파일은 복귀 뒤 복구한다"}});
    abandon(*c);
  }
}

// 쓰던 파일을 닫지 않고 놓는다. 행은 open 으로 남아(보존이 지우지 않는다) 쓰기가 다시 되면 recoverFile 로 닫는다.
void Recorder::abandon(Camera& cam) {
  if (cam.file_id) cam.vol->abandoned.push_back(cam.file_id);
  // 닫기를 시도하지 않는다(FILE_END 없이) — 복귀 뒤 recoverFile 이 닫는다.
  if (cam.writer) cam.writer->abandon();
  cam.writer.reset();
  cam.file_id = 0;
  cam.last_ts = 0;
  cam.wait_idr = true;
  cam.file_open = false;
  if (cam.vol->draining) checkDrained(*cam.vol);
}

void Recorder::recoverAbandoned(Volume& vol) {
  auto ids = std::move(vol.abandoned);
  vol.abandoned.clear();
  for (const int64_t id : ids)
    if (auto f = index_.fileById(id); f && f->state == "open") recoverFile(*f);
}

void Recorder::fail(Camera& cam, const std::exception& ex) {
  cam.write_failed = true;
  nvr::log::json({{"level", "error"}, {"cam", cam.id}, {"msg", "녹화 쓰기 실패"}, {"file_id", cam.file_id},
                  {"detail", ex.what()}});
  // 디스크 쓰기 · 동기화 오류는 볼륨 장애다 — failed 로 두고 한 번 알린다. 그 볼륨의 카메라는 다음 IDR 에 옮긴다(openSegment).
  if (dynamic_cast<const store::IoError*>(&ex) && !cam.vol->failed.exchange(true)) {
    nvr::log::json({{"level", "critical"}, {"event", "storage.volume_failed"}, {"volume", utf8Path(cam.vol->path)},
                    {"error", ex.what()}});
    try {
      index_.setVolumeState(cam.vol->id, "failed", nvr::nowUs());
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"msg", "볼륨 failed 기록 실패"}, {"error", e.what()}});
    }
    emitEvent("storage.volume_failed", "", 3,
              {{"volume_id", cam.vol->id}, {"path", utf8Path(cam.vol->path)}, {"error", ex.what()}});
  }
  // 암호 모듈이 거부한 쓰기(파일 키 · 봉인 실패 또는 모듈 ERROR)는 crypto.op_failed 로 모은다(V4).
  if (const auto* ke = dynamic_cast<const kcrypto::Error*>(&ex))
    auth::cryptoCheck("encrypt", ke->rc());
  else if (kc_get_state() == KC_STATE_ERROR)
    auth::cryptoCheck("encrypt", KC_ERR_STATE);
  // 버리기(abandon — FILE_END 없이)는 암호 모듈 ERROR · 볼륨 장애(닫기조차 실패)에만. 그 밖의 실패는 정상으로 닫아 본다.
  if (cam.writer && cryptoApproved()) {
    try {
      closeFile(cam);
      cam.wait_idr = true;
      return;
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"cam", cam.id}, {"msg", "녹화 파일을 닫지 못해 버린다"}, {"detail", e.what()}});
    }
  }
  abandon(cam);
}

// 쓰기 스레드가 부른다(열린 파일은 닫았거나 버린 뒤). mu_ 와 두 볼륨 잠금 안에서 옮긴다 — enqueue 는 볼륨 잠금을 잡은 뒤에
// mu_ 를 놓으므로 옮긴 뒤의 프레임은 새 볼륨 큐로 간다. 새 볼륨이 지금 항목부터 받기 전(handOff)에는 그 큐를 돌리지 않게
// ready 를 세워 둔다.
bool Recorder::moveCamera(Camera& cam) {
  Volume* from = cam.vol;
  std::lock_guard g(mu_);
  Volume* to = nullptr;
  for (const char* role : {"record", "spare"}) {
    for (Volume* v : online_)
      if (!to && v != from && v->role == role && !v->failed && !v->draining && v->marker_ok) to = v;
  }
  if (!to) return false;
  std::scoped_lock vk(from->mu, to->mu);
  from->ready.erase(std::remove(from->ready.begin(), from->ready.end(), &cam), from->ready.end());
  cam.vol = to;
  cam.ready = true;
  cam.moved = true;
  nvr::log::json({{"level", "warn"}, {"event", "storage.camera_moved"}, {"cam", cam.id},
                  {"from", utf8Path(from->path)}, {"to", utf8Path(to->path)}});
  return true;
}

// 옛 볼륨에서 남은 항목(지금 IDR 부터)을 새 볼륨 큐 앞에 — 옮긴 뒤 들어온 프레임보다 앞이다.
void Recorder::handOff(Camera& cam, std::deque<Item> rest) {
  Volume& to = *cam.vol;
  {
    std::lock_guard lk(to.mu);
    for (const auto& it : rest)
      if (it.frame) cam.queued_bytes += it.frame->data.size();
    cam.queue.insert(cam.queue.begin(), std::make_move_iterator(rest.begin()), std::make_move_iterator(rest.end()));
    to.ready.push_back(&cam);
  }
  to.cv.notify_one();
}

VolumeDrainResult Recorder::drainVolume(int64_t volume_id) {
  std::lock_guard lk(mu_);
  Volume* v = nullptr;
  for (auto& o : volumes_)
    if (o->id == volume_id) v = o.get();
  if (!v) throw std::out_of_range("녹화기의 볼륨이 아니다");
  if (v->draining) throw std::logic_error("이미 비우는 중이다");
  if (!v->online || v->failed) throw std::logic_error("쓰지 않는 볼륨이다(offline · failed)");
  const bool target = std::any_of(online_.begin(), online_.end(), [&](const Volume* o) {
    return o != v && !o->failed && !o->draining && o->marker_ok;
  });
  if (!target) throw NoTargetVolume("이 볼륨의 카메라를 받을 다른 볼륨이 없다");
  // draining 을 먼저 세우고 센다 — 세는 동안 닫힌 마지막 파일의 쓰기 스레드가 draining 을 보고 checkDrained 를 부르게
  // (mu_ 를 기다렸다가 drained 로 바꾼다). 세운 뒤 새 파일은 열리지 않는다(리뷰 1160 MINOR 1).
  v->draining = true;
  int open = 0;
  for (const auto& [id, c] : cams_)
    if (c->vol == v && c->file_open) ++open;
  if (opts_.after_drain_count) opts_.after_drain_count();
  try {
    index_.setVolumeState(v->id, open ? "draining" : "drained", nvr::nowUs());
  } catch (...) {
    v->draining = false;
    throw;
  }
  v->drained = open == 0;
  nvr::log::json({{"level", "info"}, {"event", "storage.volume_drain"}, {"volume", utf8Path(v->path)}, {"open_files", open}});
  return {open ? "draining" : "drained", open};
}

void Recorder::undrainVolume(int64_t volume_id) {
  std::lock_guard lk(mu_);
  Volume* v = nullptr;
  for (auto& o : volumes_)
    if (o->id == volume_id) v = o.get();
  if (!v) throw std::out_of_range("녹화기의 볼륨이 아니다");
  if (!v->draining) throw std::logic_error("비우는 중이 아니다");
  index_.setVolumeState(v->id, "active", nvr::nowUs());
  v->draining = false;
  v->drained = false;
}

void Recorder::checkDrained(Volume& v) {
  std::lock_guard lk(mu_);
  if (!v.draining || v.drained) return;
  for (const auto& [id, c] : cams_)
    if (c->vol == &v && c->file_open) return;
  v.drained = true;
  try {
    index_.setVolumeState(v.id, "drained", nvr::nowUs());
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"msg", "볼륨 drained 기록 실패"}, {"error", e.what()}});
  }
  nvr::log::json({{"level", "info"}, {"event", "storage.volume_drained"}, {"volume", utf8Path(v.path)}});
}

store::ScanStats Recorder::startupRecovery() {
  std::lock_guard g(recovery_mu_);
  return recovery_;
}

bool Recorder::selfTest(std::string* detail) {
  std::vector<std::pair<fs::path, bool>> vols;  // 경로 · 쓰기 스레드가 있는가
  std::string offline;
  {
    std::lock_guard lk(mu_);
    if (!running_) {
      *detail = "녹화기가 시작되지 않았다";
      return false;
    }
    for (const auto& v : volumes_) {
      if (v->online)
        vols.emplace_back(v->path, v->th.joinable());
      else
        offline += (offline.empty() ? "" : "; ") + utf8Path(v->path) + ": offline(볼륨 표식 없음)";
    }
  }
  std::string problems = offline;
  for (const auto& [path, alive] : vols) {
    if (!alive) {
      problems += (problems.empty() ? "" : "; ") + utf8Path(path) + ": 쓰기 스레드 없음";
      continue;
    }
    const fs::path probe = path / ".nvr-selftest.tmp";
    bool ok = false;
    {
      std::ofstream f(probe, std::ios::binary | std::ios::trunc);
      ok = static_cast<bool>(f << "nvr-selftest") && static_cast<bool>(f.flush());
    }
    std::error_code ec;
    fs::remove(probe, ec);
    if (!ok) problems += (problems.empty() ? "" : "; ") + utf8Path(path) + ": 쓸 수 없다";
  }
  if (!problems.empty()) {
    *detail = problems;
    return false;
  }
  *detail = "볼륨 " + std::to_string(vols.size()) + "개 쓰기 가능";
  return true;
}

}  // namespace nvr::server::record
