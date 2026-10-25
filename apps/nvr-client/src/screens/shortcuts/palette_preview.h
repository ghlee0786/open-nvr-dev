#pragma once
// S15-01 명령 팔레트 — 단축키 화면 왼쪽의 미리보기 겸 검색(objectName "S15-01").
//   머리(명령 팔레트 · ?) → 영상 바탕 위 팔레트 틀(돋보기 · 입력 · ✕ · 무리별 결과 / 결과 없음) → 예시 검색어 줄.
// 결과는 shortcuts::paletteGroups 로 만든다(동작 · 카메라 · 그룹 · 지역 · 북마크 · 탭 · 시각). 위 · 아래 화살표로 고르고 Enter 로 실행,
// Esc 는 검색어를 비운다. 고른 항목에 키가 없으면 키 자리에 Enter 를 보인다.
#include <QFont>
#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "screens/shortcuts/shortcuts_logic.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace nvr::client::screens::shortcuts {

// 키 · id 글꼴(IBM Plex Mono → Consolas)
QFont keyFont(int px);

class PalettePreview : public QWidget {
  Q_OBJECT
 public:
  explicit PalettePreview(QWidget* parent = nullptr);

  void setSources(const PaletteSources& src);
  const PaletteSources& sources() const { return src_; }
  // 예시 검색어(누르면 그 검색어). 고른 예시는 on.
  void setExamples(const QStringList& examples);
  QStringList examples() const { return examples_; }
  void pickExample(int index);
  int currentExample() const { return example_; }

  void setQuery(const QString& q);
  QString query() const;
  const QList<PaletteGroup>& groups() const { return groups_; }
  // 무리를 펼친 순서의 항목 수 · 고른 항목(-1 = 없음)
  int entryCount() const;
  int selected() const { return selected_; }
  void select(int index);
  // 고른 항목 실행 → activated
  void activate();
  // 카메라 · 그룹을 받는 중 · 받지 못함 · 받음(""). "loading" 이면 결과 자리에 회색 자리표시(S15-01-loading),
  // "error" 면 예시 줄 끝에 원인(text) + [다시 시도].
  void setSourceState(const QString& state, const QString& text);
  QString sourceState() const { return source_state_; }

 signals:
  void activated(const nvr::client::screens::shortcuts::PaletteEntry& entry);
  void retryRequested();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void rebuild();
  void restyleRows();
  void showResultArea();
  const PaletteEntry* entryAt(int index) const;

  PaletteSources src_;
  QStringList examples_;
  int example_ = -1;
  QList<PaletteGroup> groups_;
  int selected_ = -1;

  QLineEdit* input_ = nullptr;
  QToolButton* close_ = nullptr;
  QWidget* results_ = nullptr;
  QVBoxLayout* results_box_ = nullptr;
  QWidget* empty_ = nullptr;
  QWidget* loading_ = nullptr;
  QString source_state_;
  QList<QWidget*> rows_;
  QList<QLabel*> keys_;
  QWidget* examples_row_ = nullptr;
  QList<QPushButton*> example_buttons_;
  QLabel* source_ = nullptr;
  QPushButton* retry_ = nullptr;
};

}  // namespace nvr::client::screens::shortcuts
