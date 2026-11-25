#include "record/recorder.h"

#include <algorithm>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <tuple>

#include <kcrypto/aead_context.hpp>
#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include "auth/audit_log.h"
#include "db/repos.h"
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
// 카메라 하나의 큐가 이만큼 밀리면(8 Mbps 로 1분) 디스크가 따라오지 못하는 것이다 — 메모리를 지키려고 다음 IDR 까지 버린다.
constexpr size_t kMaxQueueBytes = 64u << 20;

bool cryptoApproved() { return kc_get_state() == KC_STATE_APPROVED; }

// RecIndex 에는 경로를 고치는 메서드가 없고, 경로에는 createFile 이 주는 file_id 가 들어간다(DECISIONS 3).
void setFilePath(store::RecIndex& index, int64_t id, const fs::path& path) {
  const std::string p = utf8Path(path);
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(index.handle(), "UPDATE rec_files SET path=? WHERE id=?", -1, &st, nullptr) != SQLITE_OK)
    throw std::runtime_error("rec_files 경로 갱신 준비 실패");
  sqlite3_bind_text(st, 1, p.c_str(), static_cast<int>(p.size()), SQLITE_TRANSIENT);
  sqlite3_bind_int64(st, 2, id);
  const int rc = sqlite3_step(st);
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) throw std::runtime_error("rec_files 경로 갱신 실패");
}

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
  std::shared_ptr<kcrypto::AeadContext> aead;
  int64_t file_id = 0, file_start_us = 0, file_end_us = 0;
  std::string file_day;
  int64_t seg_start_us = 0, seg_target_us = 4'000'000;
  int64_t last_ts = 0, last_dt = 0;
};

struct Recorder::Volume {
  fs::path path;
  int64_t id = 0;
  bool online = true;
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
      for (const auto& p : opts_.volumes) {
        auto v = std::make_unique<Volume>();
        v->path = p;
        v->id = index_.ensureVolume(p, "record");
        v->online = attachVolume(*v, files);
        if (v->online) online_.push_back(v.get());
        volumes_.push_back(std::move(v));
      }
    }
  }
  recover();
  std::lock_guard lk(mu_);
  for (auto& v : volumes_) {
    if (!v->online) continue;
    v->stop = false;
    v->th = std::thread([this, vol = v.get()] { run(*vol); });
  }
  running_ = true;
}

bool Recorder::attachVolume(Volume& v, const std::vector<store::FileRow>& files) {
  bool online = hasVolumeMarker(v.path);
  if (!online) {
    const bool used = std::any_of(files.begin(), files.end(), [&](const auto& f) { return f.volume_id == v.id; });
    std::error_code ec;
    // 녹화가 있었던 볼륨인데 rec 폴더가 없거나 비었으면 마운트가 빠진 것이다.
    const bool has_recordings = fs::is_directory(v.path / "rec", ec) && !fs::is_empty(v.path / "rec", ec) && !ec;
    online = !used || has_recordings;
    if (online) {
      writeVolumeMarker(v.path, v.id);
      nvr::log::json({{"level", "info"}, {"event", "storage.volume_marked"}, {"volume", utf8Path(v.path)},
                      {"reason", used ? "표식 전 판의 볼륨" : "새 볼륨"}});
    }
  }
  std::string state = "active";
  for (const auto& row : index_.volumes())
    if (row.id == v.id) state = row.state;
  if (online && state == "offline") {
    index_.setVolumeState(v.id, "active", nvr::nowUs());
  } else if (!online) {
    if (state != "offline") index_.setVolumeState(v.id, "offline", nvr::nowUs());
    nvr::log::json({{"level", "error"}, {"event", "storage.volume_offline"}, {"volume", utf8Path(v.path)},
                    {"detail", std::string("볼륨 표식(") + kVolumeMarker +
                                   ")이 없고 녹화가 있던 볼륨이다 — 마운트를 확인한다. 이 볼륨에는 쓰지 않고 행은 남긴다"}});
  }
  return online;
}

void Recorder::stop() {
  {
    std::lock_guard lk(mu_);
    if (!running_) return;
    running_ = false;
  }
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
void Recorder::recover() {
  std::vector<int64_t> offline;  // offline 볼륨의 열린 파일은 볼륨이 붙을 때 복구한다(PRD R2.3)
  for (const auto& v : volumes_)
    if (!v->online) offline.push_back(v->id);
  for (const auto& f : index_.files("open"))
    if (std::find(offline.begin(), offline.end(), f.volume_id) == offline.end()) recoverFile(f);
}

void Recorder::recoverFile(const store::FileRow& f) {
  {
    std::string state = "closed";
    int64_t end_us = f.end_us, size = f.size;
    size_t added = 0;
    try {
      auto dk = keys_.byId(f.key_id);
      if (!dk) throw std::runtime_error("DEK 가 없다(파기됨?)");
      uint64_t from = store::kFileHeaderSize;
      for (const auto& s : index_.segments(f.camera_id, f.stream, f.start_us, INT64_MAX)) {
        if (s.file_id != f.id) continue;
        from = std::max<uint64_t>(from, static_cast<uint64_t>(s.offset + s.length));
        end_us = std::max(end_us, s.end_us);
      }
      auto r = store::recoverFile(fromUtf8(f.path), dk->aead.get(), from);
      for (const auto& s : r.segments) {
        auto row = segmentRow(f.camera_id, f.id, s);
        row.stream = f.stream;
        index_.addSegment(row);
        end_us = std::max(end_us, s.end_us);
      }
      added = r.segments.size();
      size = static_cast<int64_t>(r.valid_end);
      // 꼬리 잘림은 비정상 종료의 정상 결과이다. 가운데 레코드의 인증 실패는 손상이다.
      if (r.auth_failed > 0) state = "damaged";
      nvr::log::json({{"msg", "녹화 파일 복구"}, {"cam", f.camera_id}, {"file_id", f.id}, {"segments", added},
                      {"truncated", r.truncated}, {"auth_failed", r.auth_failed}, {"state", state}});
    } catch (const std::exception& ex) {
      state = "damaged";
      nvr::log::json({{"level", "error"}, {"msg", "녹화 파일 복구 실패"}, {"cam", f.camera_id}, {"file_id", f.id},
                      {"detail", ex.what()}});
    }
    index_.updateFile(f.id, end_us, size, state);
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
  {
    std::lock_guard lk(mu_);
    if (!running_ || online_.empty()) return;
    auto& c = cams_[camera_id];
    if (!c) {
      c = std::make_unique<Camera>();
      c->id = camera_id;
      c->uuid = nvr::Uuid::parse(camera_id);
      // 카메라는 처음 본 순서로 볼륨에 나눠 붙인다(볼륨마다 쓰기 스레드 1개).
      c->vol = online_[(cams_.size() - 1) % online_.size()];
    }
    cam = c.get();
  }
  Volume& vol = *cam->vol;
  {
    std::lock_guard lk(vol.mu);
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
  for (;;) {
    vol.cv.wait(lk, [&] { return vol.stop || !vol.ready.empty(); });
    if (!cryptoApproved()) {
      // 평문으로 쓸 수 없다(PRD R15): 큐는 그대로 두고(64 MiB 상한은 enqueue) 1초마다 다시 본다. stop 이면 큐를 버린다.
      if (vol.stop) break;
      lk.unlock();
      suspend(vol);
      lk.lock();
      vol.cv.wait_for(lk, std::chrono::seconds(1), [&] { return vol.stop; });
      continue;
    }
    if (vol.ready.empty()) break;  // stop 이고 남은 일이 없다
    if (!vol.abandoned.empty()) {
      lk.unlock();
      recoverAbandoned(vol);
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
      while (done < items.size() && cryptoApproved()) process(*c, items[done++]);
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
  if (!f.key && cam.wait_idr) return;  // 첫 IDR 전 프레임은 디코딩할 수 없다
  if (f.key) {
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
  cam.writer->writeFrame(f);
}

bool Recorder::openSegment(Camera& cam, const nvr::Frame& f) {
  // 설정은 세그먼트를 열 때마다 읽는다 — segment_seconds 의 새 값은 다음 세그먼트부터(PRD R4).
  auto c = db::CameraRepo(db_).get(cam.id);
  if (!c || !c->enabled || c->recording.mode == "off" || !cam.uuid) {
    closeFile(cam);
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

void Recorder::openFile(Camera& cam, int64_t ts_us, uint16_t suite) {
  const std::string day = nvr::dayOf(ts_us);
  auto dk = keys_.getOrCreate(cam.id, day, suite);
  store::FileRow row;
  row.camera_id = cam.id;
  row.stream = 0;
  row.volume_id = cam.vol->id;
  row.key_id = dk.key_id;
  row.start_us = row.end_us = ts_us;
  row.size = store::kFileHeaderSize;
  row.state = "open";
  const int64_t id = index_.createFile(row);
  cam.file_id = id;
  cam.file_start_us = cam.file_end_us = ts_us;
  cam.file_day = day;
  const fs::path path = store::recFilePath(cam.vol->path, cam.id, day, static_cast<uint64_t>(id));
  setFilePath(index_, id, path);
  fs::create_directories(path.parent_path());
  store::FileHeaderInfo h;
  h.camera = *cam.uuid;
  h.file_id = static_cast<uint64_t>(id);
  h.key_id = static_cast<uint64_t>(dk.key_id);
  h.created_us = ts_us;
  h.stream = 0;
  h.node = opts_.node;
  h.cipher_suite = dk.suite;
  cam.writer = std::make_unique<store::BlockWriter>(path, h, dk.aead.get(), opts_.fsync);
  cam.aead = dk.aead;
}

void Recorder::closeSegment(Camera& cam, int64_t end_us) {
  auto s = cam.writer->endSegment();
  auto row = segmentRow(cam.id, cam.file_id, s);
  // 세그먼트는 [start, 다음 IDR) 을 덮는다 — 이어진 세그먼트 사이에 틈이 없고 길이가 목표 이상이 된다.
  row.end_us = std::max(s.end_us, end_us);
  index_.addSegment(row);
  cam.file_end_us = std::max(cam.file_end_us, row.end_us);
  index_.updateFile(cam.file_id, cam.file_end_us, static_cast<int64_t>(cam.writer->size()), "open");
}

void Recorder::closeFile(Camera& cam, const char* state) {
  if (!cam.writer) return;
  if (cam.writer->inSegment()) closeSegment(cam, cam.last_ts + cam.last_dt);
  cam.writer->close();
  index_.updateFile(cam.file_id, cam.file_end_us, static_cast<int64_t>(cam.writer->size()), state);
  cam.writer.reset();
  cam.aead.reset();
  cam.file_id = 0;
  cam.last_ts = 0;  // 다음 연결의 첫 프레임까지의 틈을 프레임 간격으로 잘못 재지 않게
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
  // 소멸자가 닫기를 한 번 더 시도하고 실패는 삼킨다.
  cam.writer.reset();
  cam.aead.reset();
  cam.file_id = 0;
  cam.last_ts = 0;
  cam.wait_idr = true;
}

void Recorder::recoverAbandoned(Volume& vol) {
  auto ids = std::move(vol.abandoned);
  vol.abandoned.clear();
  for (const int64_t id : ids)
    if (auto f = index_.fileById(id); f && f->state == "open") recoverFile(*f);
}

void Recorder::fail(Camera& cam, const std::exception& ex) {
  nvr::log::json({{"level", "error"}, {"cam", cam.id}, {"msg", "녹화 쓰기 실패"}, {"file_id", cam.file_id},
                  {"detail", ex.what()}});
  // 암호 모듈이 거부한 쓰기(파일 키 · 봉인 실패 또는 모듈 ERROR)는 crypto.op_failed 로 모은다(V4).
  if (const auto* ke = dynamic_cast<const kcrypto::Error*>(&ex))
    auth::cryptoCheck("encrypt", ke->rc());
  else if (kc_get_state() == KC_STATE_ERROR)
    auth::cryptoCheck("encrypt", KC_ERR_STATE);
  abandon(cam);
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
