#pragma once
// 이벤트 색인 events.db. 노드 로컬 SQLite(WAL). recindex.db 는 지우고 다시 만드는 캐시라 .nvb 에서 되살릴 수 없는
// 이벤트는 따로 둔다. 스레드 안전하다.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <array>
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

class EventIndex {
 public:
  // WAL 모드로 열고 스키마를 만든다. 실패하면 std::runtime_error.
  static std::unique_ptr<EventIndex> open(const std::filesystem::path& path);
  ~EventIndex();
  EventIndex(const EventIndex&) = delete;
  EventIndex& operator=(const EventIndex&) = delete;

  // 같은 id 면 덮어쓴다. 저장한 뒤(잠금 밖에서) 알림 콜백을 부른다.
  void insert(const nvr::dto::Event& ev);
  // 이벤트가 저장될 때마다 부를 콜백(서버가 SSE event 로 낸다 — PRD R12.4). 빈 함수면 떼어 낸다. 콜백은 insert 를 부른
  // 스레드에서 돈다 — 짧게 끝내야 한다.
  void setInsertListener(std::function<void(const nvr::dto::Event&)> fn);
  // 이벤트가 처음 확인될 때 부를 콜백(서버가 SSE event_acked 로 낸다 — PRD R12.4). 받는 값은 id · camera_id · acked_by ·
  // acked_us 만 채운다. 이미 확인된 것을 다시 확인하거나 없는 id 면 부르지 않는다. 빈 함수면 떼어 낸다. 잠금 밖에서 ack 를 부른
  // 스레드에서 돈다.
  void setAckListener(std::function<void(const nvr::dto::Event&)> fn);
  std::optional<nvr::dto::Event> byId(const std::string& id);
  // 저장된 이벤트의 snapshot_path 만 바꾼다(알림 콜백은 부르지 않는다 — 이벤트는 이미 알렸다). 없는 id 면 false.
  bool setSnapshotPath(const std::string& id, const std::string& path);
  // 그 카메라의 snapshot_path 가 있는 이벤트, start_us ∈ [from_us, to_us) 오래된 것부터 limit 개(스냅샷 보존 정리, R6).
  std::vector<nvr::dto::Event> withSnapshot(const std::string& camera_id, int64_t from_us, int64_t to_us, int limit = 1000);

  struct Query {
    int64_t from_us = 0, to_us = INT64_MAX;  // start_us ∈ [from_us, to_us)
    std::vector<std::string> cameras, types;  // 비면 거르지 않는다
    std::optional<int> min_severity;
    std::optional<bool> acked;
    // 하루 중 시각(초) [tod_from_s, tod_to_s). from > to 면 자정을 넘는 구간이다. 시각은 UTC + tz_offset_min.
    std::optional<int> tod_from_s, tod_to_s;
    int tz_offset_min = 0;
    // 요일(현지 시각) bit0 = 월 … bit6 = 일. 0 이면 거르지 않는다.
    int dow_mask = 0;
    std::string cursor;  // 앞 결과의 next_cursor
    int limit = 100;
  };
  // 최신 것부터(start_us 내림차순). 더 있으면 next_cursor 가 비지 않는다. 커서가 틀리면 std::invalid_argument.
  std::pair<std::vector<nvr::dto::Event>, std::string> search(const Query& q);
  // 같은 조건(cursor · limit 은 보지 않는다)에 드는 이벤트 전체의 건수 · 현지 시각대(0~23)별 · 유형별 건수(GET /events facets)
  struct Facets {
    int64_t total = 0;
    std::array<int64_t, 24> hour{};
    std::map<std::string, int64_t> type;
  };
  Facets facets(const Query& q);
  // 확인 — memo 는 data.ack_memo 에 남긴다(PRD 1659). 없는 이벤트면 false.
  bool ack(const std::string& id, const std::string& user, int64_t ts_us, const std::string& memo = {});
  // 이벤트가 하나라도 있는 카메라
  std::vector<std::string> cameras();
  // (ts_us, type, id, severity), start_us ∈ [from_us, to_us) 오름차순
  std::vector<std::tuple<int64_t, std::string, std::string, int>> marks(const std::string& camera_id, int64_t from_us,
                                                                       int64_t to_us);
  // 그 달(UTC + tz_offset_min 기준)의 모든 날 "YYYY-MM-DD" → 이벤트 수. 연월이 틀리면 std::invalid_argument.
  std::map<std::string, int> calendar(const std::string& camera_id, int year, int month, int tz_offset_min);

 private:
  explicit EventIndex(sqlite3* db) : db_(db) {}
  void insertLocked(const nvr::dto::Event& ev);

  sqlite3* db_;
  std::mutex mu_;
  std::mutex listener_mu_;
  std::function<void(const nvr::dto::Event&)> listener_;
  std::function<void(const nvr::dto::Event&)> ack_listener_;
};

}  // namespace nvr::store
