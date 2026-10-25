#pragma once
// 라이브 도구줄의 분할 프리셋 — 1 · 2×2 · 3×3 · 4×4 병합(왼쪽 위 2×2) · 1+7. 위젯 없이 시험한다.
// 적용하면 칸 모양을 바꾸고 카메라를 행 우선 순서대로 다시 채운다(넘친 카메라는 돌려준다).
#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>

#include "layout/layout.h"

namespace nvr::client::layout {
class LayoutModel;
}

namespace nvr::client::screens::live {

struct GridPreset {
  QString id;    // objectName 꼬리("S1-03-" + id)
  QString name;  // 접근 이름 · 툴팁
  int rows = 1, cols = 1;
  QRect big;  // 병합 칸(x = 열, y = 행). 없으면 빈 사각형
};

const QList<GridPreset>& gridPresets();
// 프리셋 모양의 빈 그리드(정규화됨). 모르는 id 면 1×1.
layout::Grid presetGrid(const QString& id);
// 이 그리드의 칸 모양이 어느 프리셋인가(카메라는 보지 않는다). 아니면 빈 문자열.
QString presetOf(const layout::Grid& grid);
// tab 에 프리셋을 적용한다. 칸이 모자라 빠진 카메라를 순서대로 돌려준다. 없는 탭 · 모르는 id 면 아무것도 하지 않는다.
QStringList applyGridPreset(layout::LayoutModel* model, const QString& tab, const QString& id);

}  // namespace nvr::client::screens::live
