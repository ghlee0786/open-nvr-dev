#include "playback/playback_session.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <stdexcept>

#include "nvrcore/dto.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/event_index.h"

namespace nvr::server::playback {

namespace store = nvr::store;
namespace media = nvr::media;
using nlohmann::json;

namespace {

constexpr int64_t kGapUs = 2'000'000;  // spans 와 같은 기준 — 타임라인에 공백으로 보이는 곳에서만 GAP 을 보낸다
constexpr double kMaxKeyRate = 15.0;   // I-frame 전용 배속의 초당 최대 장수(벽시계 기준)
constexpr int64_t kMinUs = std::numeric_limits<int64_t>::min();
constexpr int64_t kMaxUs = std::numeric_limits<int64_t>::max();

std::filesystem::path utf8ToPath(const std::string& s) {
  return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

}  // namespace

bool validSpeed(double speed) { return std::isfinite(speed) && speed != 0 && speed >= -32 && speed <= 32; }

Mode modeFor(double speed) {
  if (speed > 0) return speed > 4 ? Mode::KeyForward : Mode::Forward;
  return speed < -4 ? Mode::KeyReverse : Mode::ReverseGop;
}

// ---------------------------------------------------------------- 카메라 하나

// 카메라 하나의 재생 순서대로 보낼 항목을 만든다. 항목의 due 는 시계가 그 시각에 닿으면 보낸다는 뜻이고
// (역방향은 시계가 그 시각 아래로 내려오면), 없으면 바로 보낸다.
class CameraReader {
 public:
  struct Item {
    enum Kind { Info, Frame, Gap, Eos } kind;
    std::optional<int64_t> due;
    std::vector<uint8_t> msg;
  };

  CameraReader(store::RecIndex& index, store::KeyRing& keys, std::string camera, int stream, uint32_t parent_id,
               uint32_t sub_id, int64_t floor_us, int64_t ceil_us, std::string profile = {})
      : index_(index),
        keys_(keys),
        camera_(std::move(camera)),
        profile_(std::move(profile)),
        stream_(stream),
        parent_id_(parent_id),
        sub_id_(sub_id),
        floor_(floor_us),
        ceil_(ceil_us) {}

  void reset(int64_t ts, Mode mode, double speed);
  void setSpeed(double speed) { speed_ = speed; }
  // nullptr 이면 EOS 까지 다 보냈다.
  const Item* head() {
    if (queue_.empty() && !done_) fill();
    return queue_.empty() ? nullptr : &queue_.front();
  }
  Item take() {
    Item it = std::move(queue_.front());
    queue_.pop_front();
    if (it.kind == Item::Frame) in_gap_ = false;
    if (it.kind == Item::Gap) in_gap_ = true;
    return it;
  }
  bool ended() const { return done_ && queue_.empty(); }
  bool inGap() const { return in_gap_; }
  // before 보다 이른 마지막 프레임 시각(하한 이후)
  std::optional<int64_t> prevFrameTs(int64_t before);

 private:
  bool reverse() const { return mode_ == Mode::ReverseGop || mode_ == Mode::KeyReverse; }
  int64_t keySpacingUs() const { return static_cast<int64_t>(std::abs(speed_) * 1e6 / kMaxKeyRate); }
  void fill();
  void fillForward();
  void fillKeyForward();
  void fillReverseGop();
  void fillKeyReverse();
  bool openSegment(const store::SegmentRow& seg);
  bool advance();
  bool retreat();
  bool readKey(uint64_t offset, store::Record& r);
  std::shared_ptr<const store::DataKey> resolve(uint64_t key_id);
  // 인증 실패 · Downgrade 레코드면 경고 · 이벤트를 남기고 true(부른 쪽이 건너뛴다).
  bool skipBad(store::ReadStatus st, uint64_t offset);
  void integrity(const char* reason, uint64_t offset);
  void pushInfo();
  void pushGap(int64_t from, std::optional<int64_t> next);
  void pushEos();
  void pushFrame(const store::Record& r, uint32_t extra_flags, std::optional<int64_t> due);
  void warn(const char* msg, uint64_t offset);

  store::RecIndex& index_;
  store::KeyRing& keys_;
  std::string camera_;
  std::string profile_;  // STREAM_INFO profile — 비면 싣지 않는다
  int stream_;
  uint32_t parent_id_;
  uint32_t sub_id_;
  int64_t floor_;
  int64_t ceil_;  // 이보다 늦은 프레임에 닿으면 끝(GAP null + EOS)

  Mode mode_ = Mode::Forward;
  double speed_ = 1.0;
  std::optional<store::SegmentRow> seg_;
  std::unique_ptr<store::BlockReader> reader_;
  int64_t reader_file_ = 0;
  std::set<int64_t> bad_files_;  // 헤더를 믿을 수 없어 이 세션에서 다시 열지 않는 파일
  std::set<int64_t> reported_;   // recording.integrity 를 이미 남긴 파일(seek 마다 같은 이벤트가 쌓이지 않게)
  nvr::StreamParams params_;
  bool info_dirty_ = true;
  std::optional<int64_t> display_from_;
  int64_t key_idx_ = 0;      // I-frame · 역방향에서 세그먼트 keyframes 의 다음 위치
  int64_t limit_ts_ = kMaxUs;  // 역방향 시작 GOP 에서 이보다 늦은 프레임은 뺀다
  int64_t edge_ts_ = 0;      // 역방향에서 지금까지 보낸 가장 이른 시각
  std::optional<int64_t> last_key_ts_;
  std::deque<Item> queue_;
  bool done_ = false;
  bool in_gap_ = false;
};

void CameraReader::warn(const char* msg, uint64_t offset) {
  nvr::log::json({{"level", "warn"}, {"msg", msg}, {"camera", camera_}, {"file_id", reader_file_}, {"offset", offset}});
}

// KeyRing 의 DEK 를 BlockReader 가 받는 형으로 옮긴다. 리더에는 파생한 파일 키만 남고, 이 사본은 열기가 끝나면
// 소멸 때 제로화된다 — 재생 경로는 DEK 를 붙들지 않는다.
std::shared_ptr<const store::DataKey> CameraReader::resolve(uint64_t key_id) {
  auto k = keys_.byId(static_cast<int64_t>(key_id));
  if (!k) return nullptr;
  auto d = std::make_shared<store::DataKey>();
  d->key_id = key_id;
  d->suite = static_cast<kc_suite>(k->suite);
  d->day = static_cast<uint32_t>(std::strtoul(k->day.c_str(), nullptr, 10));
  d->dek = std::move(k->dek);
  return d;
}

bool CameraReader::skipBad(store::ReadStatus st, uint64_t offset) {
  if (st == store::ReadStatus::AuthFailed) {
    warn("재생: 레코드 인증 실패 — 건너뛴다", offset);
    integrity("record_auth_failed", offset);
    return true;
  }
  if (st == store::ReadStatus::Downgrade) {
    warn("재생: 암호화 표시가 없는 레코드(Downgrade) — 건너뛴다", offset);
    integrity("downgrade", offset);
    return true;
  }
  return false;
}

// 파일마다 한 번만 남긴다. 저장 실패는 재생을 멈추지 않는다.
void CameraReader::integrity(const char* reason, uint64_t offset) {
  if (!reported_.insert(reader_file_).second) return;
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.camera_id = camera_;
  ev.type = "recording.integrity";
  ev.severity = 3;
  ev.start_us = ev.end_us = nvr::nowUs();
  ev.source = "playback";
  ev.data = {{"file_id", reader_file_}, {"reason", reason}, {"offset", offset}};
  try {
    index_.events().insert(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "warn"}, {"msg", "재생: 무결성 이벤트 저장 실패"}, {"camera", camera_}, {"error", e.what()}});
  }
}

void CameraReader::pushInfo() {
  json j{{"stream_id", sub_id_},
         {"camera", camera_},
         {"parent_stream_id", parent_id_},
         {"codec", nvr::codecName(params_.codec)},
         {"width", params_.width},
         {"height", params_.height},
         {"extradata", nvr::base64Encode(params_.extradata)}};
  if (!profile_.empty()) j["profile"] = profile_;
  if (display_from_) j["display_from_us"] = *display_from_;
  display_from_.reset();
  info_dirty_ = false;
  queue_.push_back({Item::Info, std::nullopt, media::encodeJson(media::MsgType::StreamInfo, sub_id_, j)});
}

void CameraReader::pushGap(int64_t from, std::optional<int64_t> next) {
  json j{{"stream_id", sub_id_}, {"from_us", from}, {"next_us", next ? json(*next) : json(nullptr)}};
  queue_.push_back({Item::Gap, from, media::encodeJson(media::MsgType::Gap, sub_id_, j)});
}

void CameraReader::pushEos() {
  queue_.push_back({Item::Eos, std::nullopt, media::encodeJson(media::MsgType::Eos, sub_id_, {{"stream_id", sub_id_}})});
  done_ = true;
  seg_.reset();
}

void CameraReader::pushFrame(const store::Record& r, uint32_t extra_flags, std::optional<int64_t> due) {
  media::FrameMeta m{r.ts_us, extra_flags, r.codec};
  if (r.flags & store::kFlagKey) m.frame_flags |= media::kFrameKey;
  if (r.flags & store::kFlagDiscontinuity) m.frame_flags |= media::kFrameDiscontinuity;
  queue_.push_back({Item::Frame, due, media::encodeFrame(sub_id_, m, r.payload)});
}

bool CameraReader::openSegment(const store::SegmentRow& seg) {
  if (!reader_ || reader_file_ != seg.file_id) {
    reader_.reset();
    reader_file_ = seg.file_id;
    if (bad_files_.count(seg.file_id)) return false;
    auto file = index_.fileById(seg.file_id);
    if (!file) {
      warn("재생: 세그먼트의 파일 행이 없어 건너뛴다", seg.offset);
      return false;
    }
    try {
      reader_ = store::BlockReader::open(utf8ToPath(file->path), [this](uint64_t id) { return resolve(id); });
    } catch (const store::HeaderAuthFailed&) {
      // 헤더(카메라 · file_id · 날짜 · 키)를 믿을 수 없으면 레코드가 인증돼도 다른 파일의 것일 수 있다 — 열지 않는다.
      bad_files_.insert(seg.file_id);
      warn("재생: 파일 헤더 태그가 맞지 않아 건너뛴다", 0);
      integrity("header_auth_failed", 0);
      return false;
    } catch (const store::BadVersion&) {
      bad_files_.insert(seg.file_id);
      warn("재생: v2 가 아닌 파일이라 건너뛴다", 0);
      return false;
    } catch (const store::BadHeader&) {
      bad_files_.insert(seg.file_id);
      warn("재생: 파일 헤더 형식이 틀려 건너뛴다", 0);
      integrity("bad_header", 0);
      return false;
    } catch (const store::KeyMissing&) {
      warn("재생: 데이터 키를 찾지 못해 건너뛴다", 0);
      return false;
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "warn"}, {"msg", "재생: 파일을 열지 못해 건너뛴다"}, {"camera", camera_},
                      {"file_id", seg.file_id}, {"error", e.what()}});
      return false;
    }
  }
  store::Record r;
  const auto st = reader_->readRecordAt(static_cast<uint64_t>(seg.offset), r);
  if (st != store::ReadStatus::Ok || r.type != store::RecordType::SegBegin) {
    skipBad(st, static_cast<uint64_t>(seg.offset));
    warn("재생: SEG_BEGIN 을 읽지 못해 세그먼트를 건너뛴다", static_cast<uint64_t>(seg.offset));
    return false;
  }
  json j = json::parse(r.payload.begin(), r.payload.end(), nullptr, false);
  nvr::StreamParams p;
  if (j.is_object()) {
    p.codec = nvr::codecFromName(j.value("codec", ""));
    p.width = j.value("width", 0);
    p.height = j.value("height", 0);
    p.fps = j.value("fps", 0.0);
    p.extradata = nvr::base64Decode(j.value("params", "")).value_or(std::vector<uint8_t>{});
  }
  if (p.codec != params_.codec || p.width != params_.width || p.height != params_.height ||
      p.extradata != params_.extradata) {
    params_ = std::move(p);
    info_dirty_ = true;
  }
  seg_ = seg;
  return true;
}

// 다음 세그먼트로. 사이가 비면 GAP, 더 없으면 GAP(next null) + EOS. 다음 세그먼트를 열었으면 true.
bool CameraReader::advance() {
  const int64_t prev_end = seg_->end_us;
  int64_t after = seg_->start_us;
  for (;;) {
    auto nx = index_.nextSegment(camera_, stream_, after);
    if (!nx) {
      pushGap(prev_end, std::nullopt);
      pushEos();
      return false;
    }
    after = nx->start_us;
    if (!openSegment(*nx)) continue;  // 깨진 세그먼트는 건너뛴다
    if (nx->start_us - prev_end >= kGapUs) pushGap(prev_end, nx->start_us);
    if (info_dirty_) pushInfo();
    return true;
  }
}

// 역방향: 앞 세그먼트로. GAP 의 next_us 는 재생 방향으로 다음 녹화, 곧 앞 세그먼트의 끝이다.
bool CameraReader::retreat() {
  const int64_t cur_start = seg_->start_us;
  int64_t before = cur_start;
  for (;;) {
    auto pv = index_.prevSegment(camera_, stream_, before);
    if (!pv || pv->end_us < floor_) {
      pushGap(cur_start, std::nullopt);
      pushEos();
      return false;
    }
    before = pv->start_us;
    if (!openSegment(*pv)) continue;
    if (cur_start - pv->end_us >= kGapUs) pushGap(cur_start, pv->end_us);
    if (info_dirty_) pushInfo();
    return true;
  }
}

bool CameraReader::readKey(uint64_t offset, store::Record& r) {
  const auto st = reader_->readRecordAt(offset, r);
  if (st == store::ReadStatus::Ok && r.type == store::RecordType::Frame) return true;
  if (!skipBad(st, offset)) warn("재생: I-frame 레코드를 읽지 못했다", offset);
  return false;
}

void CameraReader::reset(int64_t ts, Mode mode, double speed) {
  queue_.clear();
  done_ = in_gap_ = false;
  mode_ = mode;
  speed_ = speed;
  last_key_ts_.reset();
  limit_ts_ = kMaxUs;
  edge_ts_ = ts;
  display_from_ = ts;
  info_dirty_ = true;
  seg_.reset();

  auto at = index_.segmentAtOrBefore(camera_, stream_, ts);
  if (at && !openSegment(*at)) at.reset();
  if (!reverse()) {
    if (at && at->end_us >= ts) {
      pushInfo();
      // 요청 시각 이전의 가장 가까운 IDR. 그것이 재생 하한보다 이르면 하한 뒤 첫 IDR 부터.
      const auto& kf = seg_->keyframes;
      int64_t idx = -1;
      for (size_t i = 0; i < kf.size() && kf[i].first <= ts; ++i) idx = static_cast<int64_t>(i);
      if (idx >= 0 && kf[static_cast<size_t>(idx)].first < floor_) {
        auto it = std::find_if(kf.begin(), kf.end(), [&](const auto& k) { return k.first >= floor_; });
        if (it != kf.end()) idx = it - kf.begin();
      }
      if (idx < 0) idx = 0;
      if (mode_ == Mode::Forward) {
        if (!kf.empty()) reader_->seek(kf[static_cast<size_t>(idx)].second);
      } else {
        key_idx_ = idx;
      }
      return;
    }
    auto nx = index_.nextSegment(camera_, stream_, ts);
    while (nx && !openSegment(*nx)) nx = index_.nextSegment(camera_, stream_, nx->start_us);
    pushInfo();
    if (!nx) {
      pushGap(ts, std::nullopt);
      pushEos();
      return;
    }
    pushGap(ts, nx->start_us);
    key_idx_ = 0;  // Forward 는 openSegment 가 SEG_BEGIN 뒤에 커서를 둔다
    return;
  }
  pushInfo();
  if (!at) {
    pushGap(ts, std::nullopt);
    pushEos();
    return;
  }
  const auto& kf = seg_->keyframes;
  if (at->end_us >= ts) {
    key_idx_ = -1;
    for (size_t i = 0; i < kf.size() && kf[i].first <= ts; ++i) key_idx_ = static_cast<int64_t>(i);
    limit_ts_ = ts;
  } else {
    pushGap(ts, at->end_us);
    key_idx_ = static_cast<int64_t>(kf.size()) - 1;
  }
}

void CameraReader::fill() {
  switch (mode_) {
    case Mode::Forward: return fillForward();
    case Mode::KeyForward: return fillKeyForward();
    case Mode::ReverseGop: return fillReverseGop();
    case Mode::KeyReverse: return fillKeyReverse();
  }
}

void CameraReader::fillForward() {
  store::Record r;
  while (queue_.empty() && !done_) {
    const auto st = reader_->nextRecord(r);
    if (st == store::ReadStatus::Ok) {
      // SEG_BEGIN 이 나오면 앞 세그먼트에 SEG_END 가 없었던 것이다 — 인덱스 기준으로 넘어간다.
      if (r.type != store::RecordType::Frame) {
        advance();
        continue;
      }
      if (r.ts_us > ceil_) {
        pushGap(ceil_, std::nullopt);
        pushEos();
        return;
      }
      if (r.track == nvr::Track::Video && r.ts_us >= floor_) pushFrame(r, 0, r.ts_us);
      continue;
    }
    if (skipBad(st, r.offset)) continue;
    if (st != store::ReadStatus::Eof && st != store::ReadStatus::End)
      warn("재생: 레코드가 깨져 세그먼트의 나머지를 건너뛴다", r.offset);
    advance();
  }
}

void CameraReader::fillKeyForward() {
  store::Record r;
  while (queue_.empty() && !done_) {
    if (key_idx_ >= static_cast<int64_t>(seg_->keyframes.size())) {
      if (advance()) key_idx_ = 0;
      continue;
    }
    const auto [ts, off] = seg_->keyframes[static_cast<size_t>(key_idx_++)];
    if (ts > ceil_) {
      pushGap(ceil_, std::nullopt);
      pushEos();
      return;
    }
    if (ts < floor_ || (last_key_ts_ && ts < *last_key_ts_ + keySpacingUs())) continue;
    if (!readKey(off, r)) continue;
    pushFrame(r, 0, ts);
    last_key_ts_ = ts;
  }
}

void CameraReader::fillReverseGop() {
  store::Record r;
  std::vector<store::Record> gop;
  while (queue_.empty() && !done_) {
    if (key_idx_ < 0) {
      if (retreat()) {
        key_idx_ = static_cast<int64_t>(seg_->keyframes.size()) - 1;
        limit_ts_ = kMaxUs;
      }
      continue;
    }
    const auto& kf = seg_->keyframes;
    const auto [kts, koff] = kf[static_cast<size_t>(key_idx_)];
    const uint64_t end_off = key_idx_ + 1 < static_cast<int64_t>(kf.size()) ? kf[static_cast<size_t>(key_idx_ + 1)].second
                                                                           : std::numeric_limits<uint64_t>::max();
    --key_idx_;
    if (kts < floor_) {
      pushGap(edge_ts_, std::nullopt);
      pushEos();
      return;
    }
    gop.clear();
    reader_->seek(koff);
    for (;;) {
      const auto st = reader_->nextRecord(r);
      if (r.offset < end_off && skipBad(st, r.offset)) continue;
      if (st != store::ReadStatus::Ok || r.offset >= end_off || r.type != store::RecordType::Frame) break;
      if (r.track == nvr::Track::Video && r.ts_us <= limit_ts_) gop.push_back(std::move(r));
    }
    if (gop.empty()) continue;
    // 클라이언트가 GOP 를 다 디코딩한 뒤 거꾸로 보여 주므로, 앞 GOP 를 다 보여 주기 한 GOP 길이 전에 보낸다.
    const int64_t due = gop.back().ts_us + (gop.back().ts_us - gop.front().ts_us);
    for (size_t i = 0; i < gop.size(); ++i) {
      uint32_t flags = 0;
      if (i == 0) flags |= media::kFrameReverseGopBegin;
      if (i + 1 == gop.size()) flags |= media::kFrameReverseGopEnd;
      pushFrame(gop[i], flags, due);
    }
    edge_ts_ = gop.front().ts_us;
  }
}

void CameraReader::fillKeyReverse() {
  store::Record r;
  while (queue_.empty() && !done_) {
    if (key_idx_ < 0) {
      if (retreat()) {
        key_idx_ = static_cast<int64_t>(seg_->keyframes.size()) - 1;
        limit_ts_ = kMaxUs;
      }
      continue;
    }
    const auto [ts, off] = seg_->keyframes[static_cast<size_t>(key_idx_--)];
    if (ts > limit_ts_) continue;
    if (ts < floor_) {
      pushGap(edge_ts_, std::nullopt);
      pushEos();
      return;
    }
    if (last_key_ts_ && ts > *last_key_ts_ - keySpacingUs()) continue;
    if (!readKey(off, r)) continue;
    pushFrame(r, 0, ts);
    last_key_ts_ = edge_ts_ = ts;
  }
}

std::optional<int64_t> CameraReader::prevFrameTs(int64_t before) {
  auto s = index_.segmentAtOrBefore(camera_, stream_, before - 1);
  if (!s || !openSegment(*s)) return std::nullopt;
  uint64_t from = static_cast<uint64_t>(s->offset);
  for (const auto& [ts, off] : s->keyframes)
    if (ts < before) from = off;
  reader_->seek(from);
  std::optional<int64_t> last;
  store::Record r;
  for (;;) {
    const auto st = reader_->nextRecord(r);
    if (skipBad(st, r.offset)) continue;
    if (st != store::ReadStatus::Ok || r.type == store::RecordType::SegEnd || r.ts_us >= before) break;
    if (r.type == store::RecordType::Frame && r.track == nvr::Track::Video && r.ts_us >= floor_) last = r.ts_us;
  }
  return last;
}

// ---------------------------------------------------------------- 세션

PlaybackSession::PlaybackSession(store::RecIndex& index, store::KeyRing& keys, Options opts, Emit emit,
                                 std::function<bool()> writable)
    : index_(index), keys_(keys), opts_(std::move(opts)), emit_(std::move(emit)), writable_(std::move(writable)) {
  if (opts_.cameras.empty() || opts_.cameras.size() > kMaxCameras)
    throw std::invalid_argument("재생: 카메라는 1~16대여야 한다");
  if (!validSpeed(opts_.speed)) throw std::invalid_argument("재생: 배속이 틀렸다");
  speed_ = opts_.speed;
  mode_ = modeFor(speed_);
  for (size_t i = 0; i < opts_.cameras.size(); ++i) {
    const int64_t floor = i < opts_.floor_us.size() ? opts_.floor_us[i] : kMinUs;
    const int64_t ceil = i < opts_.ceil_us.size() ? opts_.ceil_us[i] : kMaxUs;
    readers_.push_back(
        std::make_unique<CameraReader>(index_, keys_, opts_.cameras[i], opts_.stream, opts_.stream_id,
                                       subStreamId(i), floor, ceil, i < opts_.profiles.size() ? opts_.profiles[i] : std::string()));
  }
}

PlaybackSession::~PlaybackSession() { stop(); }

void PlaybackSession::start() {
  std::lock_guard lk(mu_);
  if (!thread_.joinable() && !stop_) thread_ = std::thread([this] { run(); });
}

void PlaybackSession::stop() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) thread_.join();
}

void PlaybackSession::play() {
  std::lock_guard lk(mu_);
  commands_.push_back({Command::Play});
  cv_.notify_all();
}
void PlaybackSession::pause() {
  std::lock_guard lk(mu_);
  commands_.push_back({Command::Pause});
  cv_.notify_all();
}
void PlaybackSession::seek(int64_t ts_us) {
  std::lock_guard lk(mu_);
  commands_.push_back({Command::Seek, ts_us});
  cv_.notify_all();
}
void PlaybackSession::setSpeed(double speed) {
  std::lock_guard lk(mu_);
  commands_.push_back({Command::Speed, 0, speed});
  cv_.notify_all();
}
void PlaybackSession::step(int dir) {
  std::lock_guard lk(mu_);
  commands_.push_back({Command::Step, 0, 0, dir});
  cv_.notify_all();
}

int64_t PlaybackSession::mediaNow() const {
  if (paused_ || frozen_) return base_media_;
  const auto wall = std::chrono::duration_cast<std::chrono::microseconds>(Wall::now() - base_wall_).count();
  return base_media_ + static_cast<int64_t>(speed_ * static_cast<double>(wall));
}

void PlaybackSession::rebase(int64_t media) {
  base_media_ = media;
  base_wall_ = Wall::now();
}

void PlaybackSession::resetAll(int64_t ts, Mode mode) {
  mode_ = mode;
  for (auto& r : readers_) r->reset(ts, mode, speed_);
  eos_sent_ = false;
  rebase(ts);
}

bool PlaybackSession::flushDue(int64_t now_media) {
  bool any = false;
  for (auto& r : readers_) {
    while (const auto* h = r->head()) {
      if (h->due && (reverse() ? *h->due < now_media : *h->due > now_media)) break;
      emit_(r->take().msg);
      any = true;
      if (!paused_ && writable_ && !writable_()) return any;
    }
  }
  return any;
}

void PlaybackSession::apply(const Command& c) {
  switch (c.kind) {
    case Command::Play:
      if (paused_) {
        paused_ = false;
        base_wall_ = Wall::now();
      }
      // 프레임 단위 이동은 Forward 로 바꿔 두므로 배속에 맞는 방식으로 되돌린다.
      if (modeFor(speed_) != mode_) resetAll(base_media_, modeFor(speed_));
      break;
    case Command::Pause:
      if (!paused_) {
        base_media_ = mediaNow();
        paused_ = true;
        flushDue(base_media_);  // 시작 · seek 직후 멈춰도 그 위치의 화면은 보이게
      }
      break;
    case Command::Seek:
      resetAll(c.ts, mode_);
      if (paused_) flushDue(c.ts);
      break;
    case Command::Speed: {
      if (!validSpeed(c.speed)) break;
      const int64_t now = mediaNow();
      speed_ = c.speed;
      if (modeFor(speed_) != mode_) {
        resetAll(now, modeFor(speed_));
      } else {
        rebase(now);
        for (auto& r : readers_) r->setSpeed(speed_);
      }
      break;
    }
    case Command::Step: {
      if (!paused_) {
        base_media_ = mediaNow();
        paused_ = true;
      }
      const int64_t pos = base_media_;
      if (c.dir > 0) {
        if (mode_ != Mode::Forward) {
          resetAll(pos, Mode::Forward);
          flushDue(pos);
        }
        std::optional<int64_t> next;
        for (auto& r : readers_)
          if (const auto* h = r->head(); h && h->due) next = next ? std::min(*next, *h->due) : *h->due;
        if (!next) break;
        base_media_ = *next;
        flushDue(*next);
      } else if (c.dir < 0) {
        std::optional<int64_t> target;
        for (auto& r : readers_)
          if (auto t = r->prevFrameTs(pos)) target = target ? std::max(*target, *t) : *t;
        if (!target) break;
        resetAll(*target, Mode::Forward);
        flushDue(*target);
      }
      break;
    }
  }
}

void PlaybackSession::run() {
  std::unique_lock lk(mu_);
  resetAll(opts_.start_us, mode_);
  while (!stop_) {
    while (!commands_.empty()) {
      const Command c = commands_.front();
      commands_.pop_front();
      apply(c);
    }
    if (paused_ || eos_sent_) {
      cv_.wait(lk, [&] { return stop_ || !commands_.empty(); });
      continue;
    }
    if (writable_ && !writable_()) {
      // 송신 큐가 가득 찼다 — 시계를 멈춰 두었다가 비면 그 자리에서 이어 간다(손실 없이 느려진다).
      if (!frozen_) {
        base_media_ = mediaNow();
        frozen_ = true;
      }
      cv_.wait_for(lk, std::chrono::milliseconds(10));
      continue;
    }
    if (frozen_) {
      frozen_ = false;
      base_wall_ = Wall::now();
    }
    const int64_t now = mediaNow();
    flushDue(now);
    if (writable_ && !writable_()) continue;

    if (std::all_of(readers_.begin(), readers_.end(), [](const auto& r) { return r->ended(); })) {
      emit_(media::encodeJson(media::MsgType::Eos, opts_.stream_id, {{"stream_id", opts_.stream_id}}));
      eos_sent_ = true;
      continue;
    }
    std::optional<int64_t> next;
    bool active = false;
    for (auto& r : readers_) {
      if (r->ended()) continue;
      if (!r->inGap()) active = true;
      if (const auto* h = r->head(); h && h->due)
        next = !next ? *h->due : (reverse() ? std::max(*next, *h->due) : std::min(*next, *h->due));
    }
    if (!next) continue;
    if (!active) {
      // 모든 카메라가 녹화 공백에 있으면 기다리지 않고 다음 녹화로 시계를 옮긴다(동기는 그대로).
      rebase(*next);
      continue;
    }
    const double ahead = static_cast<double>(reverse() ? now - *next : *next - now) / std::abs(speed_);
    const auto wait = std::chrono::microseconds(std::clamp<int64_t>(static_cast<int64_t>(ahead), 0, 50'000));
    if (wait.count() > 0) cv_.wait_for(lk, wait);
  }
}

}  // namespace nvr::server::playback
