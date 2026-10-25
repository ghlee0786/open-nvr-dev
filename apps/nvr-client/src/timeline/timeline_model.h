#pragma once
// 타임라인 자료형과 순수 계산(배율 · 보이는 구간 · 시각↔픽셀 · 눈금 · 깃발 묶음). 위젯 없이 시험한다.
// 시각은 모두 UTC μs(qint64). 눈금은 보는 PC 의 표준시(zone) 기준으로 맞춘다.
#include <QList>
#include <QMetaType>
#include <QString>
#include <QTimeZone>

namespace nvr::client::timeline {

enum class Scale { H24, H12, H6, H1, M30, M10, M1 };

enum class SpanKind { Continuous, Event, Gap };

struct Span {
  qint64 s = 0, e = 0;
  SpanKind kind = SpanKind::Continuous;
};

struct Lane {
  QString camera;
  QList<Span> spans;
  QString label;  // 레인 머리의 이름 — 비면 camera 를 보인다
};

// severity: "critical"(◆) · "warning"(▲) · "info"(●)
struct Flag {
  qint64 at_us = 0;
  QString type;
  QString severity;
  QString camera;
  QString id;  // 서버 이벤트 id(스냅샷 · 상세 조회용). 없으면 빈 값
};

struct Bookmark {
  qint64 s = 0, e = 0;  // s == e 면 한 시점
  QString name;
};

struct Window {
  qint64 from_us = 0, to_us = 0;
  qint64 span() const { return to_us - from_us; }
};

struct Tick {
  qint64 at_us = 0;
  QString label;
};

// 깃발 묶음 — 가까운 깃발을 하나로 그리고 개수를 붙인다. severity 는 묶음 안에서 가장 높은 것.
struct FlagCluster {
  double x = 0;  // 첫 깃발의 위치
  QString severity;
  QList<Flag> flags;  // 시각 오름차순
};

QList<Scale> allScales();          // 넓은 것 → 좁은 것
QString scaleName(Scale scale);    // "24h" … "1m"
qint64 scaleSpanUs(Scale scale);   // 화면 폭이 나타내는 길이
qint64 tickStepUs(Scale scale);    // 눈금 간격
// 한 단계 좁게(in) · 넓게(out). 끝이면 그대로.
Scale zoomed(Scale scale, bool in);

// 보이는 구간: 배율 길이가 range 이상이면 range 전체(24h 는 0~24시), 아니면 재생 위치를 가운데 두고 range 안으로 민다.
// playhead 가 range 밖이면 range 가운데를 쓴다.
Window visibleWindow(Scale scale, qint64 range_from, qint64 range_to, qint64 playhead);

// [x0, x0+width] ↔ window. 밖의 값도 직선으로 늘린다(호출자가 자른다).
double timeToX(qint64 t, const Window& w, double x0, double width);
qint64 xToTime(double x, const Window& w, double x0, double width);

// 눈금 위치는 zone 의 현지 시각에서 step 의 배수. 글자는 formatTime 표기 — 보이는 길이가 10분 이하면 "HH:MM:SS",
// 그보다 길면 "HH:MM".
QList<Tick> ticks(const Window& w, Scale scale, const QTimeZone& zone);

// 한 레인의 깃발을 시각 순으로 보며 앞 묶음의 첫 깃발에서 min_gap_px 안에 드는 것을 묶는다. window 밖 깃발은 뺀다.
QList<FlagCluster> clusterFlags(const QList<Flag>& flags, const Window& w, double x0, double width,
                                double min_gap_px);
int severityRank(const QString& severity);  // critical 3 · warning 2 · 그 밖 1
QString severitySymbol(const QString& severity);  // ◆ ▲ ●

}  // namespace nvr::client::timeline

Q_DECLARE_METATYPE(nvr::client::timeline::Flag)
