#pragma once
// 스트림 사다리(PRD R20): 카메라의 H.264/H.265 프로파일을 해상도 순으로 두고, 타일 픽셀 높이에 맞는 단계를 고른다.
// LiveHub 채널은 (카메라, stream 번호)이므로 프로파일을 stream 번호에 대응시킨다:
//   record_profile → 0(녹화 채널) · live_profile → 1(라이브 채널) · 그 밖의 프로파일 → 2 + media_profiles 안의 위치.
// 실제 RTSP 채널을 여는 쪽(ingest)은 ILiveChannelControl::acquireLive(camera, stream) 의 stream 을
// profileForStream 으로 프로파일 토큰으로 되돌려 쓴다.
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::live {

struct LadderStep {
  std::string profile;  // ONVIF 프로파일 토큰
  int width = 0, height = 0;
  double fps = 0;
  int kbps = 0;
  int stream = 0;  // LiveHub 채널 번호
};

inline constexpr int kDefaultMaxSessions = 3;
// 세션 예산의 전이 예비(재배치 겹침 make-before-break 몫, PRD R20.2)
inline constexpr int kTransitionReserve = 1;

struct CameraLadder {
  std::vector<LadderStep> steps;           // 높이 오름차순
  int max_sessions = kDefaultMaxSessions;  // effectiveMaxSessions — 모든 노드를 합친 카메라 RTSP 세션 한도
  // 라이브와 상관없이 늘 쓰는 세션: 녹화 채널(녹화가 켜져 있으면 1) + 서브 녹화. 녹화 채널이 열려 있으면 records.
  int fixed_sessions = 1;
  bool records = true;
  int peer_sessions = 0;  // 다른 노드가 이 카메라에 연 세션 수(하트비트 camera_sessions)
};

// 카메라 세션 한도(PRD R20.2): 관리자 값(cam.max_sessions) → 실측(rtsp_cache.observed_max_sessions) → 3.
// capabilities.max_sessions 는 읽지 않는다 — 카메라가 스스로 알리는 값은 실제 RTSP 세션 수와 맞지 않는다.
int effectiveMaxSessions(const nvr::dto::Camera& cam);

// 카메라 행으로 사다리를 만든다. peer_sessions 는 다른 노드가 이 카메라에 연 세션 수.
CameraLadder ladderOf(const nvr::dto::Camera& cam, int peer_sessions = 0);
// 프로파일 토큰 ↔ stream 번호. 없는 토큰이면 -1 / "".
int streamForProfile(const nvr::dto::Camera& cam, const std::string& token);
std::string profileForStream(const nvr::dto::Camera& cam, int stream);

// 타일 높이 이상인 단계 중 가장 작은 것(없으면 가장 큰 것). 그 단계가 열려 있지 않고, 열면
// used(고정 사용 + 전이 예비 1 + 피어 세션 + 열린 라이브 단계) + 1 이 max_sessions 를 넘으면 새 세션을 열지 않고
// 열린 단계(녹화 채널 팬아웃 stream 0 포함) 가운데 높이가 가장 가까운 것(같으면 큰 쪽)을 준다. 사다리가 비면 nullopt.
std::optional<LadderStep> pickStep(const CameraLadder& ladder, int tile_h, const std::vector<int>& open_streams);

struct ILadderSource {
  virtual ~ILadderSource() = default;
  virtual std::optional<CameraLadder> ladder(const std::string& camera_id) = 0;
};

// nvr.db cameras 에서 읽는 구현
class DbLadderSource : public ILadderSource {
 public:
  explicit DbLadderSource(db::Database& db) : db_(db) {}
  std::optional<CameraLadder> ladder(const std::string& camera_id) override;
  // 다른 노드의 카메라별 세션 수(하트비트 camera_sessions). 기본은 빈 맵(단일 구성).
  void setPeerSessionCounts(std::function<std::map<std::string, int>()> fn) { peers_ = std::move(fn); }

 private:
  db::Database& db_;
  std::function<std::map<std::string, int>()> peers_;
};

}  // namespace nvr::server::live
