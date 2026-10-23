#pragma once
// 녹화 인덱스 recindex.db(PRD R2.3, 계약 4). 노드 로컬 SQLite(WAL). 스레드 안전하다.
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "nvrcore/dto.h"

struct sqlite3;

namespace nvr::store {

// 행 구조체는 테이블 열 그대로이다. 문자열 "" 은 DB NULL 과 같다.
struct VolumeRow {
  int64_t id = 0;
  std::string path, role;
  int max_use_pct = 95;
  int reserve_gb = 20;
  std::string state;
};

struct KeyRow {
  int64_t id = 0;
  std::string camera_id, day;
  int suite = 0;
  std::vector<uint8_t> wrapped;
  std::string kek_id;
  int64_t created_us = 0;
};

struct FileRow {
  int64_t id = 0;
  std::string camera_id;
  int stream = 0;
  int64_t volume_id = 0;
  std::string path;  // UTF-8
  int64_t key_id = 0;
  int64_t start_us = 0, end_us = 0;
  int64_t size = 0;
  std::string state = "open";  // open | closed | damaged
  int locked = 0;
};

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
};

struct SpanRow {
  std::string camera_id;
  int stream = 0;
  int64_t start_us = 0, end_us = 0;
  int kind = 1;
};

class RecIndex {
 public:
  // WAL 모드로 열고 R2.3 스키마를 만든다. 실패하면 std::runtime_error.
  static std::unique_ptr<RecIndex> open(const std::filesystem::path& path);
  ~RecIndex();
  RecIndex(const RecIndex&) = delete;
  RecIndex& operator=(const RecIndex&) = delete;

  // 다른 스레드가 이 객체를 쓰는 동안 직접 쓰지 않는다(이 객체의 잠금 밖이다).
  sqlite3* handle() { return db_; }
  int64_t ensureVolume(const std::filesystem::path& path, const std::string& role);

  // 키(DEK)
  std::optional<KeyRow> keyFor(const std::string& camera_id, const std::string& day);
  std::optional<KeyRow> keyById(int64_t id);
  int64_t insertKey(const KeyRow& row);
  void deleteKey(int64_t id);

  // 파일 — createFile 이 돌려주는 id 가 곧 file_id 이다.
  int64_t createFile(const FileRow& row);
  void updateFile(int64_t id, int64_t end_us, int64_t size, const std::string& state);
  std::vector<FileRow> files(std::optional<std::string> state = std::nullopt);
  std::optional<FileRow> fileById(int64_t id);
  // 파일 행과 그 세그먼트를 지우고, 걸친 spans 를 남은 세그먼트로 다시 만든다.
  void deleteFile(int64_t id);

  // 세그먼트 — addSegment 는 같은 트랜잭션에서 spans 를 갱신한다(같은 kind 이고 간격 < 2초면 늘린다).
  void addSegment(const SegmentRow& row);
  // [from_us, to_us] 와 겹치는 세그먼트(start_us 순)
  std::vector<SegmentRow> segments(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us);
  std::optional<SegmentRow> segmentAtOrBefore(const std::string& camera_id, int stream, int64_t ts_us);
  std::optional<SegmentRow> nextSegment(const std::string& camera_id, int stream, int64_t after_start_us);
  std::optional<SegmentRow> prevSegment(const std::string& camera_id, int stream, int64_t before_start_us);
  std::vector<SpanRow> spans(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us);

  // 이벤트
  void insertEvent(const nvr::dto::Event& ev);
  struct EventQuery {
    int64_t from_us = 0, to_us = INT64_MAX;  // start_us ∈ [from_us, to_us)
    std::vector<std::string> cameras, types;  // 비면 거르지 않는다
    std::optional<int> min_severity;
    std::optional<bool> acked;
    // 하루 중 시각(초) [tod_from_s, tod_to_s). from > to 면 자정을 넘는 구간이다. 시각은 UTC + tz_offset_min.
    std::optional<int> tod_from_s, tod_to_s;
    int tz_offset_min = 0;
    std::string cursor;  // 앞 결과의 next_cursor
    int limit = 100;
  };
  // 최신 것부터(start_us 내림차순). 더 있으면 next_cursor 가 비지 않는다.
  std::pair<std::vector<nvr::dto::Event>, std::string> searchEvents(const EventQuery& q);
  bool ackEvent(const std::string& id, const std::string& user, int64_t ts_us);
  // (ts_us, type, id, severity), start_us ∈ [from_us, to_us) 오름차순
  std::vector<std::tuple<int64_t, std::string, std::string, int>> eventMarks(const std::string& camera_id,
                                                                            int64_t from_us, int64_t to_us);

  // 달력: 그 달(UTC + tz_offset_min 기준)의 모든 날 "YYYY-MM-DD" → (녹화 있음, 이벤트 수)
  std::map<std::string, std::pair<bool, int>> calendar(const std::string& camera_id, int year, int month,
                                                       int tz_offset_min);

 private:
  explicit RecIndex(sqlite3* db) : db_(db) {}

  sqlite3* db_;
  std::mutex mu_;
};

}  // namespace nvr::store
