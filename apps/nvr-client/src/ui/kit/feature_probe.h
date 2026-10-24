#pragma once
// 서버 기능 확인 — 화면이 쓰는 엔드포인트를 실제로 불러 보고 그 결과로 화면 상태를 정한다(가짜 데이터 없음).
//   200대 → Available · 404 · 405 · 501 → ServerPending(서버에 아직 없음) · 403 → NoPermission
//   · 연결 실패(http 0) · 그 밖의 오류 → Error(다시 시도)
#include <functional>

#include <QString>
#include <QStringList>

#include "net/rest_client.h"

class QObject;

namespace nvr::client::ui::kit {

class ScreenState;

enum class Probe { Available, ServerPending, NoPermission, Error };

Probe classifyProbe(const net::ApiResult& result);

// GET path 를 불러 판정한다. context 가 사라졌으면 done 을 부르지 않는다.
void featureProbe(net::RestClient* rest, const QString& path, QObject* context,
                  std::function<void(Probe, const net::ApiResult&)> done);

// 판정을 화면 상태로: Available 이면 아무것도 하지 않고 true(호출자가 내용을 채운다), 그 밖은 해당 상태를 보이고 false.
// endpoints 는 ServerPending 의 도움말에 보일 이름, permission 은 NoPermission 에 보일 권한 이름.
bool applyProbe(ScreenState* state, Probe probe, const net::ApiResult& result, const QStringList& endpoints,
                const QString& permission = {});

}  // namespace nvr::client::ui::kit
