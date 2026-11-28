#pragma once
// 스트림 사다리(PRD R20): 카메라의 H.264/H.265 프로파일을 해상도 순으로 두고, 타일 픽셀 높이에 맞는 단계를 고른다.
// LiveHub 채널은 (카메라, stream 번호)이므로 프로파일을 stream 번호에 대응시킨다:
//   record_profile → 0(녹화 채널) · live_profile → 1(라이브 채널) · 그 밖의 프로파일 → 2 + media_profiles 안의 위치.
// 실제 RTSP 채널을 여는 쪽(ingest)은 ILiveChannelControl::acquireLive(camera, stream) 의 stream 을
// profileForStream 으로 프로파일 토큰으로 되돌려 쓴다.
#include <functional>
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

struct CameraLadder {
  std::vector<LadderStep> steps;  // 높이 오름차순
  int max_sessions = 3;           // 이 노드가 쓸 수 있는 카메라 RTSP 세션 수(녹화 채널 1개 포함)
};

inline constexpr int kDefaultMaxSessions = 3;

// 카메라 행으로 사다리를 만든다. max_sessions 는 세션 예산 한도(PRD R20.2 — ingest::effectiveMaxSessions: 관리자 값 →
// 실측 observed_max_sessions → 기본 3).
CameraLadder ladderOf(const nvr::dto::Camera& cam);
// 프로파일 토큰 ↔ stream 번호. 없는 토큰이면 -1 / "".
int streamForProfile(const nvr::dto::Camera& cam, const std::string& token);
std::string profileForStream(const nvr::dto::Camera& cam, int stream);

// 타일 높이 이상인 단계 중 가장 작은 것(없으면 가장 큰 것). 그 단계가 열려 있지 않고 열린 세션 수(녹화 채널 포함)가
// 한도에 닿았으면 열린 단계 가운데 높이가 가장 가까운 것(같으면 큰 쪽)을 준다. 사다리가 비면 nullopt.
std::optional<LadderStep> pickStep(const CameraLadder& ladder, int tile_h, const std::vector<int>& open_streams);

struct ILadderSource {
  virtual ~ILadderSource() = default;
  virtual std::optional<CameraLadder> ladder(const std::string& camera_id) = 0;
};

// nvr.db cameras 에서 읽는 구현. peer_sessions 를 주면 다른 노드가 그 카메라에 연 세션 수(하트비트 합, R20.2 「모든 노드의 세션
// 합」)를 한도에서 뺀다 — 녹화 채널 하나는 남긴다(팬아웃).
class DbLadderSource : public ILadderSource {
 public:
  explicit DbLadderSource(db::Database& db, std::function<int(const std::string& camera_id)> peer_sessions = {})
      : db_(db), peer_sessions_(std::move(peer_sessions)) {}
  std::optional<CameraLadder> ladder(const std::string& camera_id) override;

 private:
  db::Database& db_;
  std::function<int(const std::string&)> peer_sessions_;
};

}  // namespace nvr::server::live
