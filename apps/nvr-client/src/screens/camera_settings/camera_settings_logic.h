#pragma once
// 카메라 설정 · 프라이버시 화면의 순수 부분 — 위젯 없이 시험한다.
//   주간 스케줄(7×24 칸) ↔ JSON · 프로파일 표기 · 세그먼트 길이 미리 계산 · 예상 사용량 · 바뀐 항목 · 저장 본문
//   · 마스크(정규화 좌표 다각형) ↔ JSON.
#include <array>
#include <vector>

#include <QPointF>
#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

namespace nvr::client::screens::camera_settings {

// 스케줄 칸 값 — 서버 JSON 의 글자 그대로
constexpr char kContinuous = 'c', kEvent = 'e', kNone = '-';
constexpr int kDays = 7, kHours = 24;

struct Schedule {
  QString tz = QStringLiteral("Asia/Seoul");
  std::array<char, kDays * kHours> cells;  // 월요일 0시부터
  Schedule() { cells.fill(kContinuous); }
  char at(int day, int hour) const { return cells[day * kHours + hour]; }
  friend bool operator==(const Schedule&, const Schedule&) = default;
};

// {"tz", "week": [24글자 × 7]}. null · 잘못된 값이면 모두 연속, 모르는 글자는 연속으로 읽는다.
Schedule scheduleFromJson(const nlohmann::json& j);
nlohmann::json scheduleToJson(const Schedule& s);

// "profile1 · H.265 2560×1440 · 20fps · 4,096 kbps · GOP 20"
QString profileLabel(const nlohmann::json& profile);
// media_profiles 에서 token 이 같은 것(없으면 nullptr)
const nlohmann::json* findProfile(const nlohmann::json& camera, const QString& token);
// GOP 길이(초) = gov / fps. 모르면 1초.
double gopSeconds(const nlohmann::json* profile);

constexpr int kSegmentMin = 1, kSegmentMax = 60, kSegmentDefault = 4;
struct SegmentStats {
  double actual_min = 0, actual_max = 0;  // 세그먼트는 목표 길이를 넘긴 다음 I-frame 에서 닫혀 GOP 만큼 길어질 수 있다
  int per_day = 0;                        // 하루 세그먼트 수(100 단위 반올림)
  double index_mb = 0;                    // 하루 인덱스 크기(세그먼트당 약 70바이트)
};
SegmentStats segmentStats(int seconds, double gop_s);

// 실측 비트레이트(kbps)로 하루 · 보존 기간 사용량. "43.2 GB/일 · 30일 1.30 TB"
QString bytesText(double gb);
QString usagePerNode(double kbps, int days);
// 합계 — 이중 녹화면 ×2
QString usageTotal(double kbps, int days, bool dual);

// 화면에서 고칠 수 있는 카메라 필드 · 녹화 설정 필드
const QStringList& cameraKeys();
const QStringList& recordingKeys();
// draft 가 base 와 다른 항목 — 카메라 필드는 그 이름, 녹화 설정은 "recording.<키>". password 는 비어 있지 않을 때만 바뀐 것.
QStringList changedKeys(const nlohmann::json& base, const nlohmann::json& draft);
// PUT /cameras/{id} 본문 — 바뀐 카메라 필드 + (녹화 설정이 하나라도 바뀌었으면) recording 전체.
// 한 요청이라 일부만 반영되는 일이 없다. 바뀐 것이 없으면 빈 객체.
nlohmann::json savePatch(const nlohmann::json& base, const nlohmann::json& draft);

// ---- 프라이버시 마스크

struct Mask {
  enum class Kind { Rect, Polygon };
  QString id, name;
  Kind kind = Kind::Rect;
  std::vector<QPointF> points;  // 영상 기준 0~1 좌표. 사각형도 네 점으로 둔다.
  friend bool operator==(const Mask&, const Mask&) = default;
};

QString maskKindName(Mask::Kind k);
// 사각형 — 두 꼭짓점(정규화)으로 네 점, 0~1 로 자른다
Mask rectMask(const QString& id, const QString& name, QPointF a, QPointF b);
// 다음 마스크 이름 번호("마스크 n" 의 n 최댓값 + 1)
int nextMaskNumber(const std::vector<Mask>& masks);

// 마스크 · 적용 범위 — 서버 필드 privacy_masks 의 모양
//   {masks:[{id,name,kind,points}], scopes:{live,playback,export}, burn_in, live_unmask, resolution_review:{from,to}|null,
//    preset?}
//   live_unmask · resolution_review 는 PRD R15 에 이름이 없어 이 화면이 정한 모양이다(fidelity/s10-camera.md 의 계약 요청).
struct PrivacyDraft {
  std::vector<Mask> masks;
  bool live = true, playback = true, exporting = false;
  bool burn_in = false;  // 원본 녹화에 입히기(되돌릴 수 없음)
  bool live_unmask = false;  // 라이브에서도 UNMASK 해제 허용(S22-03)
  // 해상도 변경 재확인(S22-06) — 서버가 해상도 차이를 감지하면 채운다("2560×1440" → "1920×1080").
  // 비어 있지 않으면 마스크 위치를 확인할 때까지 마스크 내보내기가 막힌다. [위치 확인 완료] 는 둘 다 비운다.
  QString review_from, review_to;
  bool reviewPending() const { return !review_from.isEmpty() || !review_to.isEmpty(); }
  // 마스크를 그린 PTZ 프리셋 token(privacy_masks.preset) — PTZ 카메라의 마스크 좌표는 이 화각 기준이다. 영상 판에
  // "· 프리셋 1 정문 전경" 으로 보인다. 비면 표시하지 않는다(이 화면이 정한 이름 — 계약 요청).
  QString preset;
  friend bool operator==(const PrivacyDraft&, const PrivacyDraft&) = default;
};
nlohmann::json privacyToJson(const PrivacyDraft& d);
PrivacyDraft privacyFromJson(const nlohmann::json& j);

// PTZ 제한 — 서버 필드 ptz_limits 의 모양. 기본은 제한 없음.
struct PtzLimits {
  int pan_min = -180, pan_max = 180, tilt_min = -90, tilt_max = 90;
  int home_return_s = 0;  // 0 = 안 함
  QString home_preset;    // 홈 복귀 프리셋 token(ptz_limits.home_preset) — "2분 뒤 · 프리셋 1". 비면 카메라 홈 위치
  // 허용 프리셋 token. restrict_presets 가 거짓이면 모든 프리셋 허용(JSON null), 참이면 이 목록만(빈 목록 = 프리셋 이동 금지)
  bool restrict_presets = false;
  QStringList presets;
  friend bool operator==(const PtzLimits&, const PtzLimits&) = default;
};
nlohmann::json ptzToJson(const PtzLimits& p);
PtzLimits ptzFromJson(const nlohmann::json& j);

}  // namespace nvr::client::screens::camera_settings
