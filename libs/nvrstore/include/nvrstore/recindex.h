#pragma once
// 녹화 인덱스 recindex.db(스키마 v2) — 노드 로컬 캐시. 지우거나 깨지면 .nvb 와 keys.db 로 다시 만든다(rebuild).
// SQLite(WAL · synchronous=NORMAL), 쓰기 연결 1개 + 읽기 연결 4개(query_only). 스레드 안전하다.
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "nvrstore/block.h"
#include "nvrstore/event_index.h"

struct sqlite3;

namespace nvr::store {

// 행 구조체는 테이블 열 그대로이다. 문자열 "" 은 DB NULL 과 같다.
struct VolumeRow {
  int64_t id = 0;
  std::string path, role;  // role: record | event | spare
  int max_use_pct = 95;
  int reserve_gb = 20;
  std::string state = "active";  // active | draining | drained | offline | failed
  int64_t state_us = 0;
};

// 옛 키 표(키는 keys.db 에 있고, 여기에는 옛 KeyRing 어댑터가 비추는 메타 행만 있다). 그 호출부가 옮겨 가면 지운다.
struct KeyRow {
  int64_t id = 0;
  std::string camera_id, day;
  int suite = 0;
  std::vector<uint8_t> wrapped;
  std::string kek_id;
  int64_t created_us = 0;
};

struct FileRow {
  int64_t id = 0;  // = FileHeader.file_id = 파일 이름
  std::string camera_id;
  int stream = 0;
  int64_t volume_id = 0;
  std::string path;  // UTF-8
  int64_t key_id = 0;
  std::string day;  // 파일 날짜 = DEK 날짜(UTC yyyymmdd). 비우면 createFile 이 start_us 로 채운다.
  int64_t start_us = 0, end_us = 0;
  int64_t size = 0;
  std::optional<int64_t> last_seq;  // 닫힌 파일의 FILE_END seq
  std::string state = "open";       // open | closed | recovered | damaged | deleting
  int locked = 0;
};

inline constexpr int kTimeFlagClockUnsynced = 1, kTimeFlagDiscontinuity = 2;  // segments.time_flags

struct SegmentRow {
  int64_t id = 0;
  std::string camera_id;
  int stream = 0;
  int64_t file_id = 0;
  int64_t seg_no = 0;
  int64_t start_us = 0, end_us = 0;
  int64_t offset = 0, length = 0;
  int64_t frames = 0;
  int kind = 1;  // 1=continuous 2=schedule 3=event 4=manual
  int has_event = 0;
  std::vector<std::pair<int64_t, uint64_t>> keyframes;  // BLOB: (i64 ts_us, u64 offset) LE 16B 반복
  int time_flags = 0;  // bit0 CLOCK_UNSYNCED 레코드 포함 · bit1 DISCONTINUITY 로 시작
};

struct SpanRow {
  std::string camera_id;
  int stream = 0;
  int64_t start_us = 0, end_us = 0;
  int kind = 1;
};

// recoverFile 로 닫으려 한 파일 하나(감사 rec.recover 용). state: recovered · closed(이미 FILE_END 가 정상) · damaged
struct RecoveredFile {
  int64_t file_id = 0;
  std::string camera_id;
  std::string state;
  uint64_t truncated_bytes = 0;
  uint32_t auth_failed = 0;
};

// reconcile 이 본 「파일이 없는 행」(online 볼륨). 행은 지우지 않고 세그먼트 · span 만 지워 타임라인에서 뺐다 — 행은 보존
// (보존 기간 · DEK 파기 계수)이 지운다. 증거 잠금 행(locked)은 경보 대상.
struct MissingRow {
  int64_t file_id = 0;
  std::string camera_id;
  int64_t start_us = 0, end_us = 0;
  bool locked = false;
};

// rebuild · reconcile 결과(호출자가 로그 · 감사에 남긴다).
struct ScanStats {
  std::vector<MissingRow> missing;  // 파일이 없는 행(감사 rec.delete{reason: missing} · 잠긴 행은 경보 용)
  std::vector<RecoveredFile> files;  // recoverFile 을 부른 파일(open 행 · FILE_END 없는 고아)
  int indexed = 0;          // 새로 색인한 .nvb(고아)
  int recovered = 0;        // recoverFile 로 닫은 파일
  int damaged = 0;          // damaged 로 둔 파일
  int key_missing = 0;      // DEK 가 없어(파기됨) 읽을 수 없는 파일 — damaged 로 색인한다
  int missing_rows = 0;     // 파일이 없어 타임라인에서 뺀 행(행은 남긴다)
  int deletes_finished = 0;  // 마저 지운 deleting 행
};

class RecIndex {
 public:
  // 열기 전에 PRAGMA quick_check 와 meta.schema_version 을 본다. 깨졌거나 판이 2 가 아니면 recindex.db.bad-<UTC 시각>
  // 으로 옮기고(옛 판의 events 표는 옆 events.db 로 먼저 옮긴다) 새로 만든다. 실패하면 std::runtime_error.
  static std::unique_ptr<RecIndex> open(const std::filesystem::path& path);
  ~RecIndex();
  RecIndex(const RecIndex&) = delete;
  RecIndex& operator=(const RecIndex&) = delete;

  // 이번 open 이 DB 를 새로 만들었다(처음 · 옮겨 둔 뒤) — 볼륨을 ensureVolume 한 뒤 rebuild 를 부른다.
  bool needsRebuild() const { return needs_rebuild_; }
  // 옮겨 둔 옛 파일(없으면 빈 경로)
  const std::filesystem::path& movedAside() const { return moved_aside_; }

  // 옛 어댑터(keys_legacy 의 키 메타 행 · 녹화기의 경로 갱신)만 쓰는 쓰기 연결. 이 객체의 잠금 밖이다.
  [[deprecated("RecIndex 메서드를 쓴다")]]
  sqlite3* handle() { return w_; }

  // 이벤트는 events.db 에 있다. 서버 조립이 EventIndex 를 따로 열 때까지 recindex.db 옆의 events.db 를 처음 부를 때 연다.
  EventIndex& events();

  // 볼륨
  int64_t ensureVolume(const std::filesystem::path& path, const std::string& role);
  std::vector<VolumeRow> volumes();
  void setVolumeState(int64_t id, const std::string& state, int64_t now_us);
  // 용량 보호 값(PUT /storage/volumes/{id}). 없는 id 면 false.
  bool setVolumeLimits(int64_t id, int max_use_pct, int reserve_gb);
  // 파일이 디스크에 있다고 믿을 수 있는 상태(active · draining · drained)
  static bool isOnline(const std::string& volume_state);

  // 키(옛 표)
  std::optional<KeyRow> keyFor(const std::string& camera_id, const std::string& day);
  std::optional<KeyRow> keyById(int64_t id);
  int64_t insertKey(const KeyRow& row);
  void deleteKey(int64_t id);

  // 파일 — row.id 는 FileIdAllocator 가 준 file_id 이고 path 도 함께 넣는다. 같은 id 가 있으면 std::runtime_error
  // (행을 덮어쓰지 않는다). id 를 0 으로 주면 옛 호출부용으로 고수위 다음 번호를 쓴다. meta.file_id_hw 를 같은 트랜잭션에서 올린다.
  int64_t createFile(const FileRow& row);
  // last_seq 를 주면 함께 적는다(파일을 닫을 때).
  void updateFile(int64_t id, int64_t end_us, int64_t size, const std::string& state,
                  std::optional<int64_t> last_seq = std::nullopt);
  std::vector<FileRow> files(std::optional<std::string> state = std::nullopt);
  std::optional<FileRow> fileById(int64_t id);
  // 지우기 전에 상태를 deleting 으로 둔다 — 그 뒤 죽으면 reconcile 이 마저 지운다.
  void markDeleting(int64_t id);
  // markDeleting → spans 고침 → 세그먼트를 5,000행씩 따로 커밋하며 지움(사이에 녹화 커밋이 끼어들 수 있다) → 파일 행 삭제.
  void deleteFile(int64_t id);
  // 그 파일의 세그먼트를 지우고 spans 를 고친다(파일 행 · 상태는 그대로) — 디스크에서 사라진 녹화를 타임라인에서 뺄 때.
  void dropSegments(int64_t id);
  // max(meta.file_id_hw, rec_files 최대 id)
  int64_t fileIdHighWater();

  // 세그먼트 — addSegment 는 같은 트랜잭션에서 spans 를 갱신한다(같은 kind 이고 간격 < 2초면 늘린다).
  void addSegment(const SegmentRow& row);
  // [from_us, to_us] 와 겹치는 세그먼트(start_us 순)
  std::vector<SegmentRow> segments(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us);
  std::vector<SegmentRow> segmentsOfFile(int64_t file_id);
  std::optional<SegmentRow> segmentAtOrBefore(const std::string& camera_id, int stream, int64_t ts_us);
  std::optional<SegmentRow> nextSegment(const std::string& camera_id, int stream, int64_t after_start_us);
  std::optional<SegmentRow> prevSegment(const std::string& camera_id, int stream, int64_t before_start_us);
  std::vector<SpanRow> spans(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us);

  // 달력: 그 달(UTC + tz_offset_min 기준)의 모든 날 "YYYY-MM-DD" → 녹화 있음. 이벤트 수는 EventIndex::calendar.
  std::map<std::string, bool> calendar(const std::string& camera_id, int year, int month, int tz_offset_min);

  // rebuild · reconcile 은 녹화를 시작하기 전에 부른다(쓰는 중인 파일을 고아로 보고 닫지 않게).
  // rebuild: online 볼륨의 .nvb 중 rec_files 에 없는 것을 색인한다. 닫힌 파일은 헤더 · Tail · FILE_END 만 읽고,
  // FILE_END 가 없는 파일만 recoverFile 로 닫는다. 끝나면 has_event 를 events.db 로 다시 계산하고 meta.rebuilt_us 를 적는다.
  // locked 는 nvr.db 의 잠금 의도에서 서버가 다시 계산한다.
  ScanStats rebuild(const KeyResolver& resolver);
  // 시작 때 볼륨과 rec_files 를 맞춘다: 고아 .nvb 색인 · 파일이 없는 행 삭제 · open 행 recoverFile(마지막으로 색인된
  // 세그먼트 끝부터) · deleting 행 마저 삭제. offline · failed 볼륨의 행과 파일은 건드리지 않는다.
  ScanStats reconcile(const KeyResolver& resolver);

 private:
  void removeSegments(int64_t id, bool mark_deleting);
  struct Reader {
    sqlite3* db = nullptr;
    std::mutex mu;
  };
  class ReadLock;
  class WriteLock;

  RecIndex() = default;
  ReadLock reader();
  void indexOrphans(const KeyResolver& resolver, ScanStats& stats);
  void indexFile(int64_t volume_id, const std::filesystem::path& path, const FileHeaderInfo& hdr,
                 const KeyResolver& resolver, ScanStats& stats);
  void requestCheckpoint();
  void maintain();

  std::filesystem::path path_, moved_aside_;
  bool needs_rebuild_ = false;
  sqlite3* w_ = nullptr;
  std::mutex mu_;                  // 쓰기 연결
  std::atomic<int> waiting_{0};    // mu_ 를 기다리는 일반 쓰기 — 대량 삭제는 이들에게 먼저 양보한다
  std::atomic<int64_t> last_write_us_{0};  // 단조 시계
  std::array<Reader, 4> readers_;
  std::atomic<unsigned> next_reader_{0};

  std::mutex events_mu_;
  std::unique_ptr<EventIndex> events_;

  // 체크포인트는 커밋 경로 밖에서 따로 연 연결로 한다: WAL 이 1,000쪽을 넘거나 30초마다 PASSIVE,
  // 쓰기가 한가하면 5분마다 TRUNCATE.
  sqlite3* ck_ = nullptr;
  std::mutex maint_mu_;
  std::condition_variable maint_cv_;
  bool stop_ = false, ckpt_ = false;
  std::thread maint_;
};

}  // namespace nvr::store
