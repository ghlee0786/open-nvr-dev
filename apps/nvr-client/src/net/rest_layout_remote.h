#pragma once
// ILayoutRemote 의 REST 구현(계약 7) — GET/PUT /api/v1/me/layout(If-Match: <version>).
#include "common/layout_remote.h"

namespace nvr::client::net {

class SessionManager;

class RestLayoutRemote : public ILayoutRemote {
  Q_OBJECT
 public:
  explicit RestLayoutRemote(SessionManager* session, QObject* parent = nullptr);

  void fetch(std::function<void(LayoutRemoteResult)> done) override;
  // 200 Ok(layout=응답) · 409 Conflict(layout=응답의 layout) · 연결 실패 · 503 · Online 아님 Offline · 그 밖 Error
  void put(const nlohmann::json& layout, int64_t if_match, std::function<void(LayoutRemoteResult)> done) override;
  bool online() const override;

 private:
  SessionManager* session_;
  bool online_ = false;
};

}  // namespace nvr::client::net
