#pragma once
// 반출 · 열람 요청(S5-08) — 거름(전체 · 결재 대기 · 열람 요구 · 종결) · 요청 카드(종류 · 제목 · 요청자 · 카메라 · 구간 · 형식
// · 기한 D-n · 사유). export.approve 보유자만 [승인] · [반려] · [제공 · 종결] — 셋 다 사유 + 2차 확인(DangerConfirm,
// 대상 = 요청 번호). 본인 요청은 결재 불가(서버도 403). 권한이 없으면 숨기지 않고 비활성 + 툴팁.
// 서버: GET /api/v1/exports · POST /exports/{id}/approve {reason} · …/reject {reason} · …/close {method, delivered_us, note}.
#include <functional>

#include <QList>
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
class DangerConfirm;
class ScreenState;
}  // namespace nvr::client::ui::kit

namespace nvr::client::screens::exporting {

class RequestsPanel : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    // 전역 권한 보유 여부(export.approve)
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
  const QList<ExportJob>& jobs() const { return jobs_; }
  int waitingCount() const;
  ui::kit::ScreenState* state() const { return state_; }

  // 확인 창을 연다(시험이 채워 누를 수 있게 돌려준다 — 닫히면 스스로 지워진다). 할 수 없으면 nullptr.
  ui::kit::DangerConfirm* askApprove(const QString& id);
  ui::kit::DangerConfirm* askReject(const QString& id);
  ui::kit::DangerConfirm* askClose(const QString& id);

 signals:
  void notice(QString text);
  void waitingCountChanged(int n);

 private:
  const ExportJob* find(const QString& id) const;
  bool mine(const ExportJob& j) const;
  bool canApprove() const;
  void rebuild();
  QWidget* card(const ExportJob& j);
  ui::kit::DangerConfirm* confirm(const QString& id, const QString& title, const QString& impact, const QString& action,
                                  const QString& suffix);
  void post(const QString& path, const nlohmann::json& body, const QString& done_text);
  qint64 now() const;

  Deps deps_;
  QList<ExportJob> jobs_;
  RequestFilter filter_ = RequestFilter::All;
  quint64 gen_ = 0;
  bool loaded_ = false;
  QButtonGroup* filters_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;
  QWidget* list_ = nullptr;
  QVBoxLayout* list_box_ = nullptr;
};

}  // namespace nvr::client::screens::exporting
