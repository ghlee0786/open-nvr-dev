#pragma once
// 화면 상태 틀 — 모든 화면(과 화면 안 구역)은 내용 위젯을 이것으로 감싸 상태를 보인다.
//   불러오는 중 · 내용 · 빈 상태(원인 + 다음 행동) · 오류(원인 + 다시 시도, 내용이 있었으면 흐리게 유지)
//   · 권한 없음 · 서버 준비 중(서버에 아직 없는 기능 — 필요한 엔드포인트는 ? 도움말에).
// 가짜 데이터로 채우지 않는다: 판정은 실제 호출 결과로 한다(feature_probe.h).
// E2E 드라이버용: property("screenState") = loading|ready|empty|error|no_permission|server_pending.
#include <QString>
#include <QStringList>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QPushButton;
class QStackedWidget;

namespace nvr::client::ui {
class HelpButton;
}

namespace nvr::client::ui::kit {

class ScreenState : public QWidget {
  Q_OBJECT
 public:
  enum class State { Loading, Ready, Empty, Error, NoPermission, ServerPending };

  // content 는 이 틀이 소유한다. 처음 상태는 Loading.
  explicit ScreenState(QWidget* content = nullptr, QWidget* parent = nullptr);

  void setContent(QWidget* content);
  QWidget* content() const { return content_; }
  State state() const { return state_; }

  void showLoading(const QString& text = QStringLiteral("불러오는 중…"));
  void showReady();
  // action 이 있으면 그 글자의 버튼 → actionRequested
  void showEmpty(const QString& reason, const QString& next = {}, const QString& action = {});
  // [다시 시도] → retryRequested. 직전에 내용이 보였으면 내용을 흐리게(비활성) 두고 위에 띠로 알린다.
  void showError(const QString& reason);
  // permission 은 사람이 읽는 권한 이름(예: "EXPORT")
  void showNoPermission(const QString& permission = {});
  // endpoints 는 이 화면이 기다리는 서버 엔드포인트("GET /api/v1/exports" …)
  void showServerPending(const QStringList& endpoints);

  static QString stateId(State s);

 signals:
  void stateChanged(nvr::client::ui::kit::ScreenState::State state);
  void retryRequested();
  void actionRequested();

 private:
  void showCard(State s, const QString& title, const QString& body, const QString& action);
  void setState(State s);

  State state_ = State::Loading;
  QWidget* content_ = nullptr;
  QStackedWidget* stack_;
  QWidget* banner_;
  QLabel* banner_text_;
  QWidget* card_;
  QHBoxLayout* head_;
  QLabel* title_;
  QLabel* body_;
  QPushButton* action_;
  HelpButton* help_ = nullptr;
};

}  // namespace nvr::client::ui::kit
