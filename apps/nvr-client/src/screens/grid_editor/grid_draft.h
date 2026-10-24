#pragma once
// 그리드 편집의 작업본 — 탭 하나의 칸 모양 · 탭 설정 · 순환 규칙 · 순환 순서를 레이아웃 모델과 따로 들고 있다가
// [적용] 때 지금 모델 판 위에 덮어쓴다(applyTo). 바꾸는 함수마다 앞 판을 되돌리기 목록에 쌓고, 그 수가 "바꾼 내용 n건".
// 위젯 없이 시험한다.
//
// 숨김 카메라: 칸이 모자라 그리드에서 빠진 카메라는 버리지 않고 탭의 "hidden"(카메라 id 배열)에 남긴다.
// 칸 모양이 바뀔 때마다 빈 칸이 생기면 행 우선으로 다시 들어간다.
#include <optional>
#include <string>
#include <vector>

#include <QPoint>
#include <QRect>
#include <QString>

#include "layout/layout.h"

namespace nvr::client::screens::grid_editor {

struct EditorPreset {
  QString id;     // objectName 꼬리("S2-01-" + id)
  QString label;  // 화면 글자
};
// 1 · 2×2 · 3×3 · 4×4 · 5×5 · 1+5 · 1+7 · 1+12 · 2+8
const std::vector<EditorPreset>& editorPresets();
// 프리셋 모양의 빈 그리드(정규화됨). 모르는 id 면 nullopt.
std::optional<layout::Grid> editorPresetGrid(const QString& id);
// 칸 모양(카메라는 보지 않음)이 같은 프리셋 id. 없으면 빈 문자열.
QString editorPresetOf(const layout::Grid& grid);

// 행 · 열 편집 범위
inline constexpr int kMaxEditDim = 8;
// 머무는 시간 선택지(초)
inline constexpr int kDwellChoices[] = {15, 30, 60};

class GridDraft {
 public:
  struct State {
    layout::Tab tab;                  // 편집 중인 탭(grid · name · dwell_s · in_rotation)
    std::vector<std::string> hidden;  // 숨김 카메라(순서 유지)
    std::vector<std::string> order;   // 탭 id 순서(모든 탭)
    bool pause_on_event = true, pause_on_input = true, rotate_windows = false;
    friend bool operator==(const State&, const State&) = default;
  };

  // tab 이 l 에 없으면 valid() 가 거짓이다.
  GridDraft(const layout::Layout& l, const QString& tab);

  bool valid() const { return valid_; }
  const State& state() const { return state_; }
  const layout::Grid& grid() const { return state_.tab.grid; }
  int changes() const { return static_cast<int>(history_.size()); }
  // 마지막 변경을 되돌린다. 없으면 false.
  bool undo();

  // 아래 함수는 실제로 바뀌었을 때만 되돌리기 목록에 쌓고, 화면에 띄울 짧은 알림(되돌리기 토스트)을 돌려준다.
  // 바뀐 게 없으면 빈 문자열.
  QString applyPreset(const QString& id);
  QString resize(int rows, int cols);  // 1~kMaxEditDim 로 맞춘다
  // 선택(행열 영역)을 감싸는 최소 직사각형으로 합친다(grid_engine mergeKeeping). 병합할 수 없으면 빈 문자열.
  QString merge(const QRect& selection);
  // spots(QPoint x = 열, y = 행)에 걸친 병합 칸을 모두 푼다
  QString unmerge(const std::vector<QPoint>& spots);
  bool canMerge(const QRect& selection) const;
  // spots 에 걸친 병합 칸 수
  int mergedTouched(const std::vector<QPoint>& spots) const;

  bool setName(const QString& name);
  bool setInRotation(bool on);
  bool setDwell(int seconds);
  bool moveTab(const QString& id, int index);
  bool setRotationRules(bool pause_on_event, bool pause_on_input, bool rotate_windows);

  // "4×4 · 칸 13 · 병합 1"
  QString summary() const;

  // 지금 모델 판 current 위에 작업본을 덮어쓴 판. 그 사이 다른 곳에서 바뀐 것(다른 탭 내용 · 카메라 드롭 전의 탭 등)은
  // 이 화면이 다루는 값만 빼고 그대로 둔다. 편집하던 탭이 그 사이 지워졌으면 그 탭은 되살리지 않는다.
  layout::Layout applyTo(layout::Layout current) const;

  // 레이아웃의 숨김 · 순환 규칙 키(모르는 키로 서버에 그대로 저장된다)
  static std::vector<std::string> hiddenOf(const layout::Tab& t);

 private:
  // fn 이 state_ 를 바꾸면 앞 판을 쌓는다
  template <class Fn>
  bool commit(Fn&& fn);
  // 칸 모양이 바뀐 뒤 숨김 카메라를 빈 칸에 다시 넣는다
  void refillHidden();

  bool valid_ = false;
  State state_;
  std::vector<State> history_;
};

}  // namespace nvr::client::screens::grid_editor
