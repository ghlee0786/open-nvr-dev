#pragma once
// 서버의 녹화 구간 · 이벤트 표시(GET /api/v1/recordings/timeline)를 타임라인 레인 · 깃발로 바꾼다.
// 판정은 실제 호출 결과로 한다: 404 · 405 · 501 → ServerPending · 403 → NoPermission · 연결 실패 → Error(가짜 데이터 없음).
#include <functional>

#include <QList>
#include <QObject>
#include <QStringList>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "timeline/timeline_model.h"
#include "ui/kit/feature_probe.h"

namespace nvr::client::timeline {

// 서버 span kind(1 연속 · 2 스케줄 · 3 이벤트 · 4 수동) → 레인 막대 종류
SpanKind spanKindFromServer(int kind);
// 서버 이벤트 severity(정수) → "critical"(3 이상) · "warning"(2) · "info"
QString severityFromServer(int severity);

// timeline 응답 본문 → 레인(요청한 카메라 순서, 응답에 없는 카메라는 뺀다). [from_us, until_us) 안에서 녹화가 없는
// 틈은 Gap 으로 채운다 — until_us 는 보통 min(to, 지금)이라 아직 오지 않은 시각은 공백으로 그리지 않는다.
QList<Lane> lanesFromTimeline(const nlohmann::json& body, const QStringList& cameras, qint64 from_us, qint64 until_us);
QList<Flag> flagsFromTimeline(const nlohmann::json& body);

class RecordingIndexClient : public QObject {
  Q_OBJECT
 public:
  struct Result {
    ui::kit::Probe probe = ui::kit::Probe::Error;
    net::ApiResult api;
    QList<Lane> lanes;
    QList<Flag> flags;
  };
  using Done = std::function<void(const Result&)>;

  explicit RecordingIndexClient(net::RestClient* rest, QObject* parent = nullptr);

  static QString endpoint() { return QStringLiteral("GET /api/v1/recordings/timeline"); }

  // res_ms 보다 짧은 틈은 서버가 이어 붙인다(화면 폭에 맞는 개수). 이 객체가 사라졌으면 done 을 부르지 않는다.
  void fetch(const QStringList& cameras, qint64 from_us, qint64 to_us, qint64 res_ms, Done done);

 private:
  net::RestClient* rest_;
};

}  // namespace nvr::client::timeline
