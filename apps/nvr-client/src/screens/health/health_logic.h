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
// "✓ 성공" · "✕ 실패" · "▲ 끊김" · "○ 진행 중" · "○ 닫힘" — 색만으로 가르지 않게 기호를 붙인다
QString resultText(AttemptResult r);
// 실패 · 끊김(시도 기록의 '실패 · 끊김' 거름)
bool isBad(AttemptResult r);
// 캐시로 OPTIONS 를 건너뛴 시도
bool isFastPath(const Attempt& a);

struct WaterfallBar {
  QString stage;
  qint64 start_ms = 0, dur_ms = 0;
  bool skipped = false, failed = false;
};

// STREAMING · FAILED 표시는 뺀 단계 막대. 각 단계는 앞 단계가 끝난 때부터 자기 t_ms 까지.
std::vector<WaterfallBar> waterfall(const Attempt& a);
qint64 waterfallTotalMs(const std::vector<WaterfallBar>& bars);
// 비교할 두 시도 — 마지막 일반 경로 · 마지막 빠른 경로(없으면 nullptr)
const Attempt* latestAttempt(const ChannelDiag& ch, bool fast);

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
  double p50 = -1, p99 = -1;  // 값이 없으면 -1
  Verdict verdict = Verdict::None;
  bool total = false;  // 합계 줄(굵게)
};

// 서버 내부 · 네트워크 · 지터 버퍼 · 디코딩 · 표시 대기 · PC 합계 · 시스템 추가 지연.
// 통계는 p50 · p99 만 있다 — p95 목표는 p99 가 목표 안이면 안, p50 이 넘으면 넘음, 그 사이는 판정 보류(Unknown).
std::vector<LatencyRow> latencyRows(const video::LatencyStats& s);
QString verdictText(Verdict v);
// "12.3" · 값 없음 "—"
QString msText(double ms);

// ---------------------------------------------------------------- 시스템 상태(GET /api/v1/system/health)

struct HealthInfo {
  QString kcrypto_state;     // APPROVED · ERROR … (없으면 빈 문자열)
  int cameras = -1, recording = -1;  // 없으면 -1
  QString role;              // active · standby
  qint64 epoch = -1;
  ResourceSnapshot server;   // sysmon::fromHealthJson — 볼륨 · CPU …(없는 값은 percent -1)
};

HealthInfo healthFromJson(const nlohmann::json& body);
// 암호 모듈 상태: APPROVED = 정상, ERROR = 심각, 그 밖(SELFTEST · 빈 값 …) = 주의
bool cryptoOk(const QString& state);
bool cryptoError(const QString& state);

// ---------------------------------------------------------------- 녹화 무결성(GET /api/v1/recordings/timeline)

enum class Cell { Ok, Gap, NoRecording, Future };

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
// 문제(공백 큰 순) 카메라가 먼저, 그다음 정상 카메라(입력 순서).
struct IntegrityOptions {
  qint64 from_us = 0, cell_us = 3'600'000'000LL, now_us = 0;
  int cells = 24;
  qint64 tolerance_us = 2'000'000, grace_us = 120'000'000;
};
std::vector<IntegrityRow> integrityFromTimeline(const nlohmann::json& body, const IntegrityOptions& opt);
// "8.2초" · "13분" · "3분+"(진행 중) · 0 이면 "0초"
QString gapText(qint64 gap_us, bool ongoing);

}  // namespace nvr::client::screens::health
