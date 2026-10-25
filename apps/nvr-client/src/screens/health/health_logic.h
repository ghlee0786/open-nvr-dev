#pragma once
// 스트림 진단(S7) · 시스템 상태(S18)의 순수 계산 — 서버 응답 해석 · 시도 요약 · 단계 워터폴 · 지연 판정 · 녹화 무결성 칸.
// 위젯과 떨어뜨려 시험에서 바로 부른다.
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <nlohmann/json.hpp>

#include "common/resource_types.h"
#include "video/latency_stats.h"

namespace nvr::client::screens::health {

// ---------------------------------------------------------------- 스트림 진단(GET /api/v1/cameras/{id}/diagnostics)

// t_ms 는 시도 시작부터 그 단계가 끝난 때까지
struct Stage {
  QString name, detail;
  qint64 t_ms = 0;
  bool ok = false, skipped = false;
};

struct Attempt {
  int number = 0;
  qint64 started_us = 0;
  bool ok = false;  // STREAMING 까지 갔다
  std::vector<Stage> stages;
};

struct ChannelDiag {
  QString state;  // idle | connecting | streaming | backoff
  double bitrate_kbps = 0, fps = 0, jitter_ms = 0;
  qint64 lost = 0;  // 누적 RTP 손실 패킷
  std::optional<qint64> clock_skew_ms;  // 카메라 시계 − 서버 시계(RTCP SR 이 없으면 비었다)
  // GOP 측정(서버가 아직 주지 않는다 — 있으면 S7-04 권고에 쓴다. 서버 공용 요청: stats.gop_ms · gov_length · codec)
  std::optional<qint64> gop_ms;
  std::optional<int> gov_length;
  QString codec;
  std::vector<Attempt> attempts;  // 오래된 것부터
};

struct CameraDiag {
  ChannelDiag record, live;
};

CameraDiag diagnosticsFromJson(const nlohmann::json& body);

enum class AttemptResult { Success, Failed, Dropped, InProgress, Closed };

struct AttemptRow {
  int number = 0;
  qint64 started_us = 0;
  QString path;           // 최초 연결 · 빠른 재연결 · 재연결
  AttemptResult result = AttemptResult::Closed;
  QString stopped_stage;  // 성공이면 STREAMING
  QString cause;          // 실패 · 끊김의 원인(서버 detail)
  qint64 first_keyframe_ms = -1;
};

// latest = 채널의 마지막 시도 — 끝 표시(FAILED)가 없으면 아직 진행 중이다.
AttemptRow summarizeAttempt(const Attempt& a, bool latest);
// "성공" · "실패" · "끊김" · "진행 중" · "닫힘" — 화면은 기호 아이콘(✓ ✕ ▲ ○)을 함께 그린다
QString resultText(AttemptResult r);
// 실패 · 끊김(시도 기록의 '실패 · 끊김' 거름)
bool isBad(AttemptResult r);
// 캐시로 OPTIONS 를 건너뛴 시도
bool isFastPath(const Attempt& a);

struct WaterfallBar {
  QString stage;
  QString label;  // 화면 글 — "DESCRIBE → 401" · "SETUP video"(짧은 detail 을 붙인다)
  qint64 start_ms = 0, dur_ms = 0;
  bool skipped = false, failed = false;
};

// STREAMING · FAILED 표시는 뺀 단계 막대. 각 단계는 앞 단계가 끝난 때부터 자기 t_ms 까지.
std::vector<WaterfallBar> waterfall(const Attempt& a);
qint64 waterfallTotalMs(const std::vector<WaterfallBar>& bars);
// 비교할 두 시도 — 마지막 일반 경로 · 마지막 빠른 경로. 첫 I-frame 까지 간 시도를 먼저 고르고, 없으면 마지막 시도(없으면 nullptr).
const Attempt* latestAttempt(const ChannelDiag& ch, bool fast);
// 끊김 시도 index 뒤 녹화 공백 — 끊긴 때(FAILED) → 다음 시도의 첫 I-frame. 아직 다시 붙지 않았으면 -1.
qint64 dropGapUs(const ChannelDiag& ch, size_t index);
// 권고 GOP(ms) · GovLength — 지금 GOP 이 1초를 넘으면 1초로. 권고가 없으면 nullopt.
constexpr qint64 kAdviceGopMs = 1000;
std::optional<int> adviceGovLength(const ChannelDiag& ch);

// "4.1 Mbps" · "850 kbps"
QString bitrateText(double kbps);
// "+2.4초" · "−3분 12초"(U+2212)
QString skewText(qint64 skew_ms);
// 카메라 시계 차이가 2초를 넘으면 시스템 상태 경보 대상이다
constexpr qint64 kSkewWarnMs = 2000;

// ---------------------------------------------------------------- 프레임 지연(LivePipeline::latency)

enum class Verdict { None, Ok, Over, Unknown };

struct LatencyRow {
  QString name, key, goal;
  double p50 = -1, p95 = -1, p99 = -1;  // 값이 없으면 -1(p95 는 파이프라인이 공개하지 않아 늘 -1)
  Verdict verdict = Verdict::None;
  bool total = false;  // 합계 줄(굵게)
};

// 서버 내부 · 네트워크 · 지터 버퍼 · 디코딩 · 표시 대기 · PC 합계 · 시스템 추가 지연.
// 통계는 p50 · p99 만 있다 — p95 목표는 p99 가 목표 안이면 안, p50 이 넘으면 넘음, 그 사이는 판정 보류(Unknown).
std::vector<LatencyRow> latencyRows(const video::LatencyStats& s);
// "목표 안" · "목표 넘음" · "판정 보류" · "—"(화면은 기호 아이콘을 함께 그린다)
QString verdictText(Verdict v);
// 측정 창(1분 · 10분 · 1시간) — 1초마다 읽은 파이프라인 통계(각각 최근 300 프레임)를 모은다.
// 분포 값은 창 안 표본의 p50 중앙값 · p99 최댓값(보수적 상한), 측정 프레임은 표시한 프레임 수의 증가분.
struct LatencySnapshot {
  qint64 t_us = 0;
  video::LatencyStats s;
};
video::LatencyStats windowStats(const std::vector<LatencySnapshot>& snaps, qint64 from_us);
// "12.3" · 값 없음 "—"
QString msText(double ms);

// ---------------------------------------------------------------- 시스템 상태(GET /api/v1/system/health)

struct HealthInfo {
  QString kcrypto_state;     // APPROVED · ERROR … (없으면 빈 문자열)
  int cameras = -1, recording = -1;  // 없으면 -1
  QString role;              // active · standby
  qint64 epoch = -1;
  // 서버 시계(R2.4 clock:{synced, offset_ms, source, checked_us}) — 없으면 has_clock=false
  bool has_clock = false, clock_synced = false;
  qint64 clock_offset_ms = 0, clock_checked_us = 0;
  QString clock_source;
  ResourceSnapshot server;   // sysmon::fromHealthJson — 볼륨 · CPU …(없는 값은 percent -1)
};

HealthInfo healthFromJson(const nlohmann::json& body);
// 암호 모듈 상태: APPROVED = 정상, ERROR = 심각, 그 밖(SELFTEST · 빈 값 …) = 주의
bool cryptoOk(const QString& state);
bool cryptoError(const QString& state);

// ---------------------------------------------------------------- 녹화 무결성(GET /api/v1/recordings/timeline)

// Untrusted = 녹화는 됐지만 시각 신뢰 낮음(timeline untrusted — 서버 시계 미동기 구간)
enum class Cell { Ok, Gap, NoRecording, Future, Untrusted };

struct IntegrityRow {
  QString camera;
  std::vector<Cell> cells;  // 오래된 칸부터
  qint64 gap_us = 0;        // 칸 안 공백 합계
  bool ongoing = false;     // 마지막 칸의 공백이 지금까지 이어진다
  bool problem() const { return gap_us > 0; }
};

// 칸마다 녹화 구간(spans)이 덮지 못한 시간을 공백으로 본다. 칸 안 공백이 tolerance 이하면 정상.
// 아직 닫히지 않은 세그먼트는 색인에 없으므로 지금부터 grace 만큼은 공백으로 치지 않는다.
// 24시간 동안 구간이 하나도 없는 카메라는 녹화하지 않는 카메라로 보고 모두 NoRecording.
// 문제 카메라(지금 이어지는 공백 먼저, 그다음 공백 큰 순)가 먼저, 그다음 정상 카메라(입력 순서).
struct IntegrityOptions {
  qint64 from_us = 0, cell_us = 3'600'000'000LL, now_us = 0;
  int cells = 24;
  qint64 tolerance_us = 2'000'000, grace_us = 120'000'000;
};
std::vector<IntegrityRow> integrityFromTimeline(const nlohmann::json& body, const IntegrityOptions& opt);
// "8.2초" · "13분" · "3분+"(진행 중) · 0 이면 "0초"
QString gapText(qint64 gap_us, bool ongoing);

// ---------------------------------------------------------------- 카메라 연결 · 시계(카메라별 GET /cameras/{id}/diagnostics)

struct CameraLink {
  QString camera;
  QString state;  // 녹화 채널 상태
  std::optional<qint64> skew_ms;
  int drops_today = 0;          // day_start 뒤 끊김 · 실패
  std::vector<qint64> fast_ms;  // 빠른 재연결 성공의 첫 I-frame 까지(ms)
};
CameraLink cameraLink(const QString& camera, const CameraDiag& d, qint64 day_start_us);

struct LinkSummary {
  int connected = 0, total = 0, drops_today = 0;
  double fast_avg_ms = -1;  // 빠른 재연결 평균(없으면 -1)
};
LinkSummary summarizeLinks(const std::vector<CameraLink>& links);
// 카메라 시계 차이가 경보 대상인가(|skew| > 2초)
bool skewAlert(qint64 skew_ms);

}  // namespace nvr::client::screens::health
