#pragma once
// 반출 · 열람 요청(S5-08) — 머리(제목 · 거름 알약 전체 · 결재 대기 · 열람 요구 · 종결 · ?) · 요청 카드(종류 꼬리표 · 제목 · 번호 ·
// 상태 / 요청자 · 카메라 · 구간 · 형식 · 기한(또는 접수) / 사유). 와이어프레임 DCLogic 과 같은 전환:
//   [승인] → 바로 승인(POST approve) · [반려] → 카드 안 반려 사유 줄(사유 필수 → [반려 확정] · [그만두기])
//   · [제공 · 종결] → 카드 안 확인 줄("▲ 종결하면 더 받을 수 없고 대장이 닫힙니다." [종결] · [그만두기]) · [증거 보존 보기](S21).
// 본인 요청은 결재 단추 대신 "본인 요청 — 다른 결재자가 처리합니다". 권한이 없으면 숨기지 않고 비활성 + 툴팁.
// 종결 권한: 열람 요구 = request.manage, 그 밖 = 본인 반출(EXPORT) 또는 export.approve(PRD 권한 표).
// 서버: GET /api/v1/exports · POST /exports/{id}/approve · …/reject {reason} · …/close {method, delivered_us, note}.
#include <functional>

#include <QList>
#include <QSet>
#include <QStringList>
#include <QTimeZone>
#include <QVariantMap>
#include <QWidget>

#include "screens/export/export_logic.h"

class QButtonGroup;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::ui::kit {
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::exporting {

class RequestsPanel : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    // 전역 권한 보유 여부(export.approve · request.manage)
    std::function<bool(const QString&)> can;
    // 로그인한 사용자를 가리키는 값들(user id · username) — created_by 와 맞춰 본인 요청을 가린다
    std::function<QStringList()> me;
    QTimeZone zone = QTimeZone::systemTimeZone();
    std::function<qint64()> now;
    std::function<QString(const QString&)> camera_name;
  };

  explicit RequestsPanel(Deps deps, QWidget* parent = nullptr);

  void reload();
  void setFilter(RequestFilter f);
  // 카메라 이름이 늦게 왔을 때 카드만 다시 그린다
  void redraw() { rebuild(); }
  const QList<ExportJob>& jobs() const { return jobs_; }
  int waitingCount() const;
  ui::kit::ScreenState* state() const { return state_; }

  // 와이어프레임 핸들러(단추와 같다). 할 수 없으면 false.
  bool approve(const QString& id);
  bool askReject(const QString& id);
  bool reject(const QString& id, const QString& reason);
  bool askClose(const QString& id);
  bool close(const QString& id);
  void clearAsk();
  // "" · "rj-<id>" · "cl-<id>"
  QString ask() const { return ask_; }

 signals:
  void notice(QString text);
  void waitingCountChanged(int n);
  void intentRequested(QString id, QVariantMap args);

 private:
  const ExportJob* find(const QString& id) const;
  bool mine(const ExportJob& j) const;
  bool canApprove() const;
  bool canCloseJob(const ExportJob& j) const;
  bool closable(const ExportJob& j) const;
  QString myName() const;
  void rebuild();
  QWidget* card(const ExportJob& j);
  void post(const QString& path, const nlohmann::json& body, const QString& done_text, std::function<void()> ok = {});
  qint64 now() const;

  Deps deps_;
  QList<ExportJob> jobs_;
  QSet<QString> approved_here_;  // 이 창에서 승인한 요청(서버가 approved_by 를 주지 않을 때 "✓ 승인 · 나")
  RequestFilter filter_ = RequestFilter::All;
  QString ask_;
  quint64 gen_ = 0;
  bool loaded_ = false;
  QButtonGroup* filters_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QWidget* list_ = nullptr;
  QVBoxLayout* list_box_ = nullptr;
};

}  // namespace nvr::client::screens::exporting
