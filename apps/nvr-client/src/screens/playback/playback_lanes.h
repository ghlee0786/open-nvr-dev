#pragma once
// 재생 화면(S4-10 · S4-11) 타임라인의 순수 계산 — 축척 9단계 · 눈금 · 레인 구간 종류(빈 구간 원인 6종) · 녹화 모드 부제.
// 위젯 없이 시험한다. 시각은 UTC μs, 눈금 · 스케줄 시간은 zone 의 현지 시각.
//
// 빈 구간 원인(캔버스 Playback.dc.html kinds · 요소 표 S4-11):
//   연속 · 이벤트(녹화 막대) / ⚠ 장애 공백(녹화해야 했는데 못 함) / 스케줄 외(스케줄상 쉬는 시간) /
//   권한 밖(서버 forbidden — 영상 요청 안 함) / 다른 노드(서버 elsewhere — 다른 노드가 녹화, 지금 닿지 않음) / 없음(그 밖, 바탕만)
// 서버 계약: GET /recordings/timeline → cameras[]{spans:[[s,e,kind]], forbidden:[[s,e]], elsewhere:[[s,e,node]],
//            gap_reason:[[s,e,"원인"]](요소 표 S4-11 — 있으면 장애 공백 툴팁)}. 스케줄은 GET /cameras 의 recording.
#include <functional>

#include <QDate>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <nlohmann/json.hpp>

#include "timeline/timeline_model.h"

namespace nvr::client::screens::playback {

// S4-10 축척(넓은 것 → 좁은 것): 24h 12h 6h 4h 1h 30m 10m 5m 1m
enum class Scale { H24, H12, H6, H4, H1, M30, M10, M5, M1 };
QList<Scale> allScales();
QString scaleName(Scale scale);
qint64 scaleSpanUs(Scale scale);
// 캔버스 stepMin 그대로: 24h 2시간 · 12h 1시간 · 6h · 4h 30분 · 1h · 30m 5분 · 10m 1분 · 5m 30초 · 1m 10초
qint64 tickStepUs(Scale scale);
Scale zoomed(Scale scale, bool in);
// 24h(또는 범위보다 넓은 축척)는 범위 전체, 아니면 재생 위치를 가운데 두고 범위 안으로 민다
timeline::Window visibleWindow(Scale scale, qint64 range_from, qint64 range_to, qint64 playhead);
// 눈금 — 보이는 구간의 끝도 넣는다(24h 면 "24:00" 까지, 캔버스 t <= w1). 보이는 길이가 10분 이하면 "HH:MM:SS".
QList<timeline::Tick> scaleTicks(const timeline::Window& w, Scale scale, const QTimeZone& zone);

enum class SpanKind { Continuous, Event, Fail, Schedule, Denied, Elsewhere };
struct Span {
  qint64 s = 0, e = 0;
  SpanKind kind = SpanKind::Continuous;
  QString why;  // 툴팁 덧말(장애 원인 · 다른 노드 이름)
};
struct Lane {
  QString camera;
  QString label;  // 카메라 이름
  QString mode;   // 이름 아래 녹화 모드("연속" · "스케줄 07:00~"), 불러오는 중이면 비움
  QList<Span> spans;
};
// "연속 녹화" · "이벤트 녹화" · "장애 공백" · "스케줄 외" · "권한 밖" · "다른 노드"
QString spanKindName(SpanKind kind);
// 범례 · 시험 이름: continuous · event · fail · schedule · denied · elsewhere
QString spanKindId(SpanKind kind);
// 막대 위에 이름을 쓰는 종류(빈 구간 원인 4종 — 녹화 막대는 쓰지 않는다)
bool spanKindLabeled(SpanKind kind);
// 막대의 가장 작은 폭(px) — 녹화 막대는 24h 에서 몇 분이어도 보이게 3, 빈 구간 원인은 1(U-046 시연 결함 3)
double minBarWidth(SpanKind kind);

// 그날 녹화 계획 — 시간(0~23)마다 'c'(연속) · 'e'(이벤트만 — 비어도 공백 아님) · '-'(스케줄 외).
// recording.mode: continuous → 모두 c · event → 모두 e · off → 모두 - · schedule → schedule.week[월요일 0] 의 그 요일.
// recording 이 없거나 모르는 값이면 모두 c(빈 곳은 장애 공백으로 본다).
QString dayPlan(const nlohmann::json& camera, QDate day);
// 레인 이름 아래 부제: "연속" · "이벤트" · "녹화 안 함" · "스케줄 07:00~" · "스케줄 07:00~19:00"(모르면 빈 값)
QString recordingModeLabel(const nlohmann::json& camera, QDate day);

// timeline 응답의 한 카메라 → 레인 구간. [from_us, until_us) 를 원인별로 나눈다(앞의 것이 이긴다):
//   권한 밖(forbidden) > 녹화(spans) > 다른 노드(elsewhere) > 계획 '-' = 스케줄 외 · 'c' = 장애 공백 · 'e' = 없음.
// until_us 뒤(아직 오지 않은 시각)는 그리지 않는다. 이웃한 같은 종류는 하나로 잇는다.
QList<Span> laneSpans(const nlohmann::json& entry, qint64 from_us, qint64 until_us, const QString& plan, QDate day,
                      const QTimeZone& zone);
// 응답 전체 → 레인(요청한 카메라 순서 · 응답에 없는 카메라는 빈 레인). camera_json(id) 은 GET /cameras 항목.
QList<Lane> lanesFromTimeline(const nlohmann::json& body, const QStringList& cameras, qint64 from_us, qint64 until_us,
                              QDate day, const QTimeZone& zone,
                              const std::function<nlohmann::json(const QString&)>& camera_json);
// 레인에 녹화 막대가 하나라도 있나
bool hasRecording(const QList<Lane>& lanes);

}  // namespace nvr::client::screens::playback
