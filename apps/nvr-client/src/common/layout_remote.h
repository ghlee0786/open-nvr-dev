#pragma once
// 레이아웃 원격 저장소 인터페이스 — layout::LayoutSync 가 쓰고 net::RestLayoutRemote 가 구현한다.
// 서로의 클래스를 직접 알지 않도록 common 에 둔다.
#include <cstdint>
#include <functional>

#include <QObject>
#include <QString>
#include <nlohmann/json.hpp>

namespace nvr::client {

struct LayoutRemoteResult {
  // 연결 실패 · 로그아웃 상태는 Offline, 409 는 Conflict
  enum class Status { Ok, Conflict, Offline, Error } status = Status::Error;
  nlohmann::json layout;  // Ok: 서버 판(저장 결과), Conflict: 서버 판
  QString code, message;
};

class ILayoutRemote : public QObject {
  Q_OBJECT
 public:
  using QObject::QObject;
  // GET /api/v1/me/layout — 없으면 서버가 {"version":0} 을 준다.
  virtual void fetch(std::function<void(LayoutRemoteResult)> done) = 0;
  // PUT /api/v1/me/layout(If-Match: if_match). 새 version 은 서버가 정하므로 결과 layout 의 것을 다음에 쓴다.
  virtual void put(const nlohmann::json& layout, int64_t if_match, std::function<void(LayoutRemoteResult)> done) = 0;
  virtual bool online() const = 0;

 signals:
  void onlineChanged(bool online);
};

}  // namespace nvr::client
