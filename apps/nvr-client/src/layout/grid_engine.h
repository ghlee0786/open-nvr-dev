#pragma once
// 그리드 엔진(계약 10) — 상태 없는 함수만 둔다. 행열 영역은 QRect(x = 열, y = 행, width = 열 수, height = 행 수).
// 아래 함수는 normalize 된 그리드를 받는다고 가정하고, 바꾼 그리드도 정규화된 상태로 남긴다.
#include <optional>
#include <string>
#include <vector>

#include <QRect>
#include <QSize>

#include "layout/layout.h"

namespace nvr::client::layout {

// 행 · 열 상한. 프리셋은 1~8×8 이고, 사용자 N×M 은 16×16 까지 받는다(넘으면 16 으로 줄인다).
inline constexpr int kMaxGridDim = 16;

// 행열을 1~kMaxGridDim 로 맞추고, 범위 밖 칸은 버리고 넘치는 rs · cs 는 잘라 낸다.
// 앞 칸과 겹치는 칸은 왼쪽 위 자리가 비어 있으면 1×1 로 줄여 카메라를 살리고, 아니면 버린다.
// 남은 빈자리는 1×1 빈 칸으로 채우고 (r,c) 행 우선으로 정렬한다. 빈 카메라 문자열은 빈 칸, 빈 stream 은 "auto".
Grid normalize(Grid g);

// (r,c) 를 덮는 칸의 cells 인덱스. 없으면 -1.
int cellAt(const Grid& g, int r, int c);

// area 가 그리드 안이고, area 와 겹치는 칸이 모두 area 안에 들어가며, 그런 칸이 둘 이상일 때만 참.
bool canMerge(const Grid& g, const QRect& area);
// area 를 한 칸으로 합친다. 카메라는 행 우선으로 첫 카메라(왼쪽 위)를 남긴다.
// 병합할 수 없으면 nullopt(g 는 그대로), 아니면 남기지 못한 카메라 수.
std::optional<int> merge(Grid& g, const QRect& area);
// 선택(행열 영역)을 감싸는 가장 작은 병합 영역 — 걸친 칸이 모두 들어갈 때까지 넓힌다(안쪽 병합 흡수). 그리드 밖은 잘라 낸다.
QRect mergeArea(const Grid& g, const QRect& selection);
// 빈 칸에 행 우선으로 카메라를 차례로 넣고(stream "auto"), 자리가 없어 남은 카메라 id 를 순서대로 돌려준다.
std::vector<std::string> fillEmpty(Grid& g, const std::vector<std::string>& cameras);
// 편집 화면의 병합 규칙: mergeArea(selection) 로 합치되 왼쪽 위 칸의 카메라를 남기고, 나머지 카메라는 빈 칸(행 우선)으로
// 옮긴다. 병합할 수 없으면 nullopt(g 는 그대로), 아니면 자리가 없어 옮기지 못한 카메라 id.
std::optional<std::vector<std::string>> mergeKeeping(Grid& g, const QRect& selection);
// (r,c) 를 덮는 병합 칸을 1×1 칸들로 푼다. 카메라는 왼쪽 위 칸에 남긴다. 병합 칸이 아니면 false.
bool unmerge(Grid& g, int r, int c);

// target 의 칸 모양은 그대로 두고, from 의 카메라를 행 우선 순서대로 target 의 칸에 차례로 채운다.
// 자리가 모자라 넣지 못한 카메라 id 를 순서대로 돌려준다.
std::vector<std::string> refill(Grid& target, const Grid& from);
// 행열을 바꾼다. 새 범위 안에 다 들어가는 병합 칸은 남기고 나머지는 1×1 로 채운 뒤 카메라를 refill 한다.
// 넘쳐서 잘린 카메라 id 를 돌려준다.
std::vector<std::string> resize(Grid& g, int rows, int cols);
// 프리셋 칸 모양(카메라 없음): "1+5" 3×3 왼쪽 위 2×2 · "1+7" 4×4 왼쪽 위 3×3 · "1+12" 4×4 가운데 2×2 ·
// "2+8" 4×4 위쪽 2×2 두 칸. 모르는 이름이면 nullopt.
std::optional<Grid> preset(const std::string& name);

// cells 순서와 같은 순서의 칸 사각형(정수 픽셀, 원점 0,0). 칸 사이 간격은 gap 픽셀이고,
// 행 · 열 경계를 정수로 나눠 마지막 칸이 영역 끝에 정확히 닿는다(병합 칸은 안쪽 간격을 포함).
std::vector<QRect> cellRects(const Grid& g, QSize area, int gap);

// 드롭 규칙(S1-13 · T9)
// 카메라 드롭 = 바꾸기: (r,c) 칸부터 행 우선으로 칸마다 하나씩 넣는다(있던 카메라는 바뀐다).
// 칸이 모자라 넣지 못한 카메라 id 를 돌려준다. (r,c) 가 그리드 밖이면 전부 돌려준다.
std::vector<std::string> dropCameras(Grid& g, int r, int c, const std::vector<std::string>& cameras);
// 같은 그리드 안의 타일 드롭: 이동이면 놓은 칸이 원래 칸의 카메라로 바뀌고 원래 칸은 빈다.
// swap(Shift)이면 두 칸의 카메라를 맞바꾼다. 위치가 틀리거나 같은 칸이면 false.
bool dropTile(Grid& g, int from_r, int from_c, int to_r, int to_c, bool swap);

}  // namespace nvr::client::layout
