#pragma once
// E-map 지도 판 안의 상태 카드(S17-01-state) — 와이어프레임의 지도 틀 안 세 상태.
//   빈 상태: 빗금 바탕 + 카드(지도 아이콘 · "평면도 없음 · <지도>" · ? · "카메라 n대 · 목록에서 보기" · [평면도 올리기] 주 버튼)
//   오류: bb 바탕 · bl 테두리 카드(✕ 기호 + "평면도를 불러오지 못했습니다" · "<지도> · <원인> · 시도 n회" · [다시 시도])
//   불러오는 중: rs 자리표시 + "평면도 불러오는 중…"
// 판 전체를 덮고(범례 · 확대 단추 포함), Ready 면 숨는다. 화면 전체의 상태(지역 · 카메라 불러오기)는 ScreenState(S17-state)가 맡는다.
// E2E 드라이버용: property("screenState") = ready|loading|empty|error.
#include <functional>

#include <QColor>
#include <QPixmap>
#include <QString>
#include <QWidget>

class QFrame;
class QLabel;
class QPushButton;
class QHBoxLayout;

namespace nvr::client::ui {
class HelpButton;
}

namespace nvr::client::screens::emap {

// 선 아이콘(24×24 viewBox 의 SVG path · 선 굵기 2) — res/icons 에 없는 E-map 전용 모양(지도 · 화면에 맞춤 · 다른 모니터).
// 색은 토큰에서 받아 그린다(테마가 바뀌면 다시 부른다).
inline constexpr char kIconMap[] = "M3 6l6-3 6 3 6-3v15l-6 3-6-3-6 3z M9 3v15 M15 6v15";
inline constexpr char kIconPlus[] = "M12 5v14 M5 12h14";
inline constexpr char kIconMinus[] = "M5 12h14";
inline constexpr char kIconFit[] = "M4 9V4h5 M20 9V4h-5 M4 15v5h5 M20 15v5h-5";
inline constexpr char kIconDetach[] = "M3 5h13v9H3z M9 18h6 M12 14v4 M18 9h4v8h-6";
QPixmap lineIcon(const char* path, int px, const QColor& color, qreal dpr, double stroke = 2.0);

class MapStateView : public QWidget {
 public:
  enum class State { Ready, Loading, Empty, Error };

  explicit MapStateView(QWidget* parent);

  State state() const { return state_; }
  void showReady();
  void showLoading(const QString& text);
  // action 이 비면 버튼 없음. enabled = false 면 비활성 + tip(권한 없음 등)
  void showEmpty(const QString& title, const QString& sub, const QString& action, bool enabled, const QString& tip);
  void showError(const QString& title, const QString& sub);

  std::function<void()> on_action;  // [평면도 올리기]
  std::function<void()> on_retry;   // [다시 시도]

 protected:
  void paintEvent(QPaintEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void setState(State s);
  void fit();

  State state_ = State::Ready;
  QFrame* card_;
  QLabel* icon_;
  QLabel* inline_icon_;
  QLabel* title_;
  QLabel* sub_;
  QWidget* skeleton_;
  ui::HelpButton* help_;
  QPushButton* action_;
  QPushButton* retry_;
};

}  // namespace nvr::client::screens::emap
