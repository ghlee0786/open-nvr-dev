#pragma once
// 의미 배지 — 색 + 모양(아이콘 12) + 글자. 색만으로 뜻을 구분하지 않는다(빨강 = 녹화 · 오류, 주황 = 이벤트 · 주의를
// 아이콘 모양으로 가른다). 높이 20 · 모서리 6 · 안쪽 0 7 · 글자 12/500. 테마가 바뀌면 다시 칠한다.
#include <QString>
#include <QWidget>

class QLabel;

namespace nvr::client::ui::kit {

enum class BadgeKind {
  Recording,     // record-fill · "REC"
  NotRecording,  // circle · "녹화 안 됨"
  Event,         // flag-fill · 유형 · 시각
  Warning,       // triangle-fill · "주의" + 값
  Error,         // x-circle-fill · 원인
  Gap,           // warning · "녹화 공백 n초"
  Critical,      // diamond-fill · "심각" + 유형
  Ok,            // check-circle-fill · "정상"
  Info,          // info
  Switching,     // arrows-clockwise · "전환 중"
  Selected,      // 아이콘 없음
  Bookmark,      // bookmark-simple-fill
};

// 배지의 아이콘 이름(없으면 빈 문자열). res/icons 에 아직 없는 아이콘이면 글자만 보인다.
QString badgeIcon(BadgeKind kind);

class Badge : public QWidget {
  Q_OBJECT
 public:
  Badge(BadgeKind kind, const QString& text, QWidget* parent = nullptr);

  void setKind(BadgeKind kind);
  void setText(const QString& text);
  BadgeKind kind() const { return kind_; }
  QString text() const;

 protected:
  // 다른 배율의 모니터로 옮기면 아이콘을 그 배율로 다시 만든다(K11 — 흐려지지 않게)
  bool event(QEvent* e) override;

 private:
  void restyle();

  BadgeKind kind_;
  QLabel* icon_;
  QLabel* text_;
};

}  // namespace nvr::client::ui::kit
