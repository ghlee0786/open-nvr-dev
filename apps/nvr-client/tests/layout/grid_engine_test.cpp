// src/layout 그리드 엔진 시험 — 정규화 · 병합/해제 · 크기 바꾸기 · 프리셋 · cellRects · 드롭 규칙
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "layout/grid_engine.h"

using namespace nvr::client::layout;

namespace {

// rows×cols 1×1 칸에 카메라 "a","b",… 를 행 우선으로
Grid filled(int rows, int cols) {
  Grid g{rows, cols};
  for (int i = 0; i < rows * cols; ++i) g.cells.push_back(Cell{i / cols, i % cols, 1, 1, std::string(1, char('a' + i))});
  return normalize(g);
}

std::vector<std::string> camerasOf(const Grid& g) {
  std::vector<std::string> out;
  for (const Cell& c : g.cells)
    if (c.camera) out.push_back(*c.camera);
  return out;
}

const Cell& at(const Grid& g, int r, int c) {
  const int i = cellAt(g, r, c);
  EXPECT_GE(i, 0) << r << "," << c;
  return g.cells[static_cast<size_t>(i)];
}

// 모든 자리를 정확히 한 번씩 덮는가
void expectTiles(const Grid& g) {
  std::vector<int> cover(static_cast<size_t>(g.rows * g.cols), 0);
  for (const Cell& c : g.cells)
    for (int r = c.r; r < c.r + c.rs; ++r)
      for (int k = c.c; k < c.c + c.cs; ++k) {
        ASSERT_TRUE(r >= 0 && r < g.rows && k >= 0 && k < g.cols);
        ++cover[static_cast<size_t>(r * g.cols + k)];
      }
  for (int v : cover) EXPECT_EQ(v, 1);
}

}  // namespace

TEST(GridEngine, NormalizeFillsHolesAndRemovesOverlaps) {
  Grid g{2, 3, {Cell{1, 1, 1, 2, "x"}, Cell{0, 0, 2, 2, "big"}, Cell{1, 2, 1, 1, "y"}}};
  g = normalize(g);
  expectTiles(g);
  // "big" 은 "x" 와 겹치지만 왼쪽 위(0,0)가 비어 1×1 로 남는다. "y" 는 "x" 와 겹치고 자리가 차 있어 버려진다
  EXPECT_EQ(at(g, 0, 0), (Cell{0, 0, 1, 1, "big"}));
  EXPECT_EQ(at(g, 1, 1), (Cell{1, 1, 1, 2, "x"}));
  EXPECT_EQ(camerasOf(g), (std::vector<std::string>{"big", "x"}));
  ASSERT_EQ(g.cells.size(), 5u);
  // 행 우선 정렬
  for (size_t i = 1; i < g.cells.size(); ++i) {
    const Cell &a = g.cells[i - 1], &b = g.cells[i];
    EXPECT_TRUE(a.r < b.r || (a.r == b.r && a.c < b.c));
  }
  EXPECT_EQ(normalize(g), g);

  Grid big{40, 0};
  big = normalize(big);
  EXPECT_EQ(big.rows, kMaxGridDim);
  EXPECT_EQ(big.cols, 1);
  EXPECT_EQ(big.cells.size(), 16u);
}

TEST(GridEngine, CustomSizesUpTo16) {
  const std::pair<int, int> sizes[] = {{1, 1}, {8, 8}, {3, 7}, {16, 16}, {16, 1}};
  for (auto [r, c] : sizes) {
    Grid g = normalize(Grid{r, c});
    EXPECT_EQ(g.rows, r);
    EXPECT_EQ(g.cols, c);
    EXPECT_EQ(g.cells.size(), static_cast<size_t>(r * c));
    expectTiles(g);
  }
}

TEST(GridEngine, MergeKeepsTopLeftFirstCamera) {
  Grid g = filled(3, 3);
  const QRect area(0, 0, 2, 2);  // 열 0~1 · 행 0~1
  ASSERT_TRUE(canMerge(g, area));
  auto dropped = merge(g, area);
  ASSERT_TRUE(dropped.has_value());
  EXPECT_EQ(*dropped, 3);  // b d e
  expectTiles(g);
  EXPECT_EQ(g.cells.size(), 6u);
  EXPECT_EQ(at(g, 1, 1), (Cell{0, 0, 2, 2, "a"}));
  EXPECT_EQ(camerasOf(g), (std::vector<std::string>{"a", "c", "f", "g", "h", "i"}));

  // 왼쪽 위가 비어 있으면 행 우선으로 첫 카메라
  Grid h = filled(2, 2);
  h.cells[0].camera.reset();
  EXPECT_EQ(merge(h, QRect(0, 0, 2, 2)), 2);
  EXPECT_EQ(h.cells.size(), 1u);
  EXPECT_EQ(h.cells[0].camera, "b");

  // 빈 칸만 합치면 0
  Grid e = normalize(Grid{2, 2});
  EXPECT_EQ(merge(e, QRect(0, 1, 2, 1)), 0);
  EXPECT_EQ(at(e, 1, 1), (Cell{1, 0, 1, 2}));
}

TEST(GridEngine, MergeAbsorbsInnerMergedCells) {
  Grid g = filled(4, 4);
  ASSERT_TRUE(merge(g, QRect(1, 1, 2, 2)).has_value());  // f g j k → f
  // 바깥 3×3 은 안쪽 병합 칸을 모두 품으므로 된다
  auto dropped = merge(g, QRect(0, 0, 3, 3));
  ASSERT_TRUE(dropped.has_value());
  EXPECT_EQ(*dropped, 5);  // b c e f i 가 버려지고 a 가 남는다
  EXPECT_EQ(at(g, 2, 2), (Cell{0, 0, 3, 3, "a"}));
  expectTiles(g);
  EXPECT_EQ(g.cells.size(), 8u);
}

TEST(GridEngine, MergeRefusedCases) {
  Grid g = filled(4, 4);
  ASSERT_TRUE(merge(g, QRect(1, 1, 2, 2)).has_value());
  const Grid before = g;
  // 병합 칸에 걸치기만 하는 영역
  EXPECT_FALSE(canMerge(g, QRect(0, 0, 2, 2)));
  EXPECT_FALSE(merge(g, QRect(0, 0, 2, 2)).has_value());
  EXPECT_FALSE(canMerge(g, QRect(2, 0, 2, 2)));
  // 칸 하나뿐(이미 병합된 칸 자체 · 1×1)
  EXPECT_FALSE(canMerge(g, QRect(1, 1, 2, 2)));
  EXPECT_FALSE(canMerge(g, QRect(0, 0, 1, 1)));
  // 그리드 밖 · 빈 영역
  EXPECT_FALSE(canMerge(g, QRect(3, 3, 2, 1)));
  EXPECT_FALSE(canMerge(g, QRect(-1, 0, 2, 1)));
  EXPECT_FALSE(canMerge(g, QRect(0, 0, 0, 3)));
  EXPECT_EQ(g, before);
  // 병합 칸을 통째로 감싸는 영역은 된다
  EXPECT_TRUE(canMerge(g, QRect(1, 0, 2, 3)));
}

TEST(GridEngine, Unmerge) {
  Grid g = filled(3, 3);
  ASSERT_TRUE(merge(g, QRect(1, 1, 2, 2)).has_value());
  EXPECT_TRUE(unmerge(g, 2, 2));  // 병합 칸 안 어느 자리로도 된다
  expectTiles(g);
  EXPECT_EQ(g.cells.size(), 9u);
  EXPECT_EQ(at(g, 1, 1).camera, "e");
  EXPECT_FALSE(at(g, 1, 2).camera.has_value());
  EXPECT_FALSE(at(g, 2, 2).camera.has_value());
  EXPECT_FALSE(unmerge(g, 0, 0));  // 1×1
  EXPECT_FALSE(unmerge(g, 5, 5));  // 밖
}

TEST(GridEngine, ResizeKeepsRowMajorOrder) {
  Grid g = filled(3, 3);
  auto cut = resize(g, 2, 2);
  EXPECT_EQ(cut, (std::vector<std::string>{"e", "f", "g", "h", "i"}));
  EXPECT_EQ(g.rows, 2);
  EXPECT_EQ(camerasOf(g), (std::vector<std::string>{"a", "b", "c", "d"}));
  expectTiles(g);

  cut = resize(g, 3, 4);
  EXPECT_TRUE(cut.empty());
  EXPECT_EQ(g.cells.size(), 12u);
  EXPECT_EQ(camerasOf(g), (std::vector<std::string>{"a", "b", "c", "d"}));
  EXPECT_EQ(at(g, 0, 3).camera, "d");  // 행 우선으로 다시 채운다
  EXPECT_FALSE(at(g, 1, 0).camera.has_value());

  // stream 도 카메라와 함께 간다
  g.cells[1].stream = "sub";
  resize(g, 1, 2);
  EXPECT_EQ(g.cells[1].camera, "b");
  EXPECT_EQ(g.cells[1].stream, "sub");
}

TEST(GridEngine, ResizeKeepsMergesThatFit) {
  Grid g = filled(4, 4);
  ASSERT_TRUE(merge(g, QRect(0, 0, 2, 2)).has_value());
  ASSERT_TRUE(merge(g, QRect(2, 2, 2, 2)).has_value());
  resize(g, 3, 3);
  expectTiles(g);
  EXPECT_EQ(at(g, 0, 0), (Cell{0, 0, 2, 2, "a"}));  // 들어가는 병합은 남는다
  EXPECT_EQ(at(g, 2, 2).rs, 1);                     // 범위를 넘는 병합은 풀린다
  EXPECT_EQ(g.cells.size(), 6u);
}

TEST(GridEngine, PresetShapes) {
  struct Expect {
    const char* name;
    int dim;
    size_t cells;
    std::vector<Cell> bigs;
  };
  const std::vector<Expect> cases = {
      {"1+5", 3, 6, {Cell{0, 0, 2, 2}}},
      {"1+7", 4, 8, {Cell{0, 0, 3, 3}}},
      {"1+12", 4, 13, {Cell{1, 1, 2, 2}}},
      {"2+8", 4, 10, {Cell{0, 0, 2, 2}, Cell{0, 2, 2, 2}}},
  };
  for (const auto& e : cases) {
    auto g = preset(e.name);
    ASSERT_TRUE(g.has_value()) << e.name;
    EXPECT_EQ(g->rows, e.dim) << e.name;
    EXPECT_EQ(g->cols, e.dim) << e.name;
    EXPECT_EQ(g->cells.size(), e.cells) << e.name;
    expectTiles(*g);
    std::vector<Cell> bigs;
    for (const Cell& c : g->cells) {
      EXPECT_FALSE(c.camera.has_value());
      if (c.rs > 1 || c.cs > 1) bigs.push_back(c);
    }
    EXPECT_EQ(bigs, e.bigs) << e.name;
  }
  EXPECT_FALSE(preset("3+3").has_value());
  EXPECT_FALSE(preset("").has_value());
}

TEST(GridEngine, RefillIntoPreset) {
  Grid from = filled(3, 3);
  Grid p = *preset("1+5");
  auto cut = refill(p, from);
  EXPECT_EQ(cut, (std::vector<std::string>{"g", "h", "i"}));
  EXPECT_EQ(at(p, 0, 0).camera, "a");  // 큰 칸이 첫 카메라
  EXPECT_EQ(camerasOf(p), (std::vector<std::string>{"a", "b", "c", "d", "e", "f"}));
}

TEST(GridEngine, CellRectsSumToArea) {
  const std::vector<Grid> grids = {normalize(Grid{1, 1}), normalize(Grid{3, 3}), normalize(Grid{7, 5}),
                                   *preset("1+5"),        *preset("1+7"),        *preset("1+12"),
                                   *preset("2+8"),        normalize(Grid{16, 16})};
  for (const Grid& g : grids) {
    for (QSize area : {QSize(1920, 1080), QSize(1001, 997), QSize(640, 360)}) {
      for (int gap : {0, 1, 4}) {
        const auto rects = cellRects(g, area, gap);
        ASSERT_EQ(rects.size(), g.cells.size());
        // 같은 모양의 1×1 그리드로 나눈 행 · 열 폭의 합 + 간격 = 영역
        const Grid uniform = normalize(Grid{g.rows, g.cols});
        const auto unit = cellRects(uniform, area, gap);
        int width = 0, height = 0;
        for (int c = 0; c < g.cols; ++c) width += unit[static_cast<size_t>(c)].width();
        for (int r = 0; r < g.rows; ++r) height += unit[static_cast<size_t>(r * g.cols)].height();
        EXPECT_EQ(width + gap * (g.cols - 1), area.width());
        EXPECT_EQ(height + gap * (g.rows - 1), area.height());

        long long sum = 0;
        for (size_t i = 0; i < rects.size(); ++i) {
          const Cell& cell = g.cells[i];
          const QRect& rc = rects[i];
          EXPECT_TRUE(QRect(QPoint(0, 0), area).contains(rc));
          // 병합 칸 = 덮는 1×1 칸들을 감싼 사각형(안쪽 간격 포함)
          const QRect tl = unit[static_cast<size_t>(cell.r * g.cols + cell.c)];
          const QRect br = unit[static_cast<size_t>((cell.r + cell.rs - 1) * g.cols + cell.c + cell.cs - 1)];
          EXPECT_EQ(rc, tl.united(br));
          for (size_t k = 0; k < i; ++k) EXPECT_FALSE(rc.intersects(rects[k]));
          sum += static_cast<long long>(rc.width()) * rc.height();
        }
        if (gap == 0) {
          EXPECT_EQ(sum, static_cast<long long>(area.width()) * area.height());
        }
        // 오른쪽 · 아래 끝 칸은 영역 끝에 닿는다
        const QRect& last = unit.back();
        EXPECT_EQ(last.x() + last.width(), area.width());
        EXPECT_EQ(last.y() + last.height(), area.height());
      }
    }
  }
}

TEST(GridEngine, DropCamerasReplaces) {
  Grid g = filled(2, 2);
  auto left = dropCameras(g, 1, 0, {"x"});
  EXPECT_TRUE(left.empty());
  EXPECT_EQ(camerasOf(g), (std::vector<std::string>{"a", "b", "x", "d"}));
  // 여러 대: 놓은 칸부터 행 우선으로, 넘치면 돌려준다
  left = dropCameras(g, 1, 0, {"p", "q", "r"});
  EXPECT_EQ(left, (std::vector<std::string>{"r"}));
  EXPECT_EQ(camerasOf(g), (std::vector<std::string>{"a", "b", "p", "q"}));
  // 밖이면 그대로 돌려준다
  EXPECT_EQ(dropCameras(g, 2, 0, {"z"}), (std::vector<std::string>{"z"}));
}

TEST(GridEngine, DropTileMovesOrSwaps) {
  Grid g = filled(2, 2);
  g.cells[0].stream = "main";
  ASSERT_TRUE(dropTile(g, 0, 0, 1, 1, false));  // 이동: d 가 a 로 바뀌고 원래 칸은 빈다
  EXPECT_FALSE(at(g, 0, 0).camera.has_value());
  EXPECT_EQ(at(g, 0, 0).stream, "auto");
  EXPECT_EQ(at(g, 1, 1).camera, "a");
  EXPECT_EQ(at(g, 1, 1).stream, "main");

  ASSERT_TRUE(dropTile(g, 0, 1, 1, 0, true));  // Shift: 교환
  EXPECT_EQ(at(g, 0, 1).camera, "c");
  EXPECT_EQ(at(g, 1, 0).camera, "b");

  EXPECT_FALSE(dropTile(g, 0, 1, 0, 1, true));  // 같은 칸
  EXPECT_FALSE(dropTile(g, 0, 1, 3, 3, false));  // 밖
}

TEST(GridEngine, MergeAreaGrowsOverTouchedMergedCells) {
  Grid g = filled(4, 4);
  ASSERT_TRUE(merge(g, QRect(1, 1, 2, 2)).has_value());  // 가운데 2×2
  // 가운데 병합 칸에 걸치면 그 칸이 다 들어가게 넓힌다
  EXPECT_EQ(mergeArea(g, QRect(0, 0, 2, 2)), QRect(0, 0, 3, 3));
  EXPECT_EQ(mergeArea(g, QRect(3, 3, 1, 1)), QRect(3, 3, 1, 1));
  // 넓히다 걸친 다른 병합 칸도 흡수한다
  Grid h = filled(4, 4);
  merge(h, QRect(0, 0, 2, 1));  // 행 0 · 열 0~1
  merge(h, QRect(1, 1, 2, 1));  // 행 1 · 열 1~2
  EXPECT_EQ(mergeArea(h, QRect(0, 0, 1, 2)), QRect(0, 0, 3, 2));
  // 그리드 밖은 잘라 내고, 완전히 밖이면 빈 사각형
  EXPECT_EQ(mergeArea(g, QRect(3, 3, 5, 5)), QRect(3, 3, 1, 1));
  EXPECT_TRUE(mergeArea(g, QRect(9, 9, 1, 1)).isEmpty());
}

TEST(GridEngine, FillEmptyPlacesInRowMajorOrder) {
  Grid g = filled(2, 2);
  g.cells[1].camera.reset();
  g.cells[3].camera.reset();
  EXPECT_EQ(fillEmpty(g, {"x", "y", "z"}), (std::vector<std::string>{"z"}));
  EXPECT_EQ(camerasOf(g), (std::vector<std::string>{"a", "x", "c", "y"}));
  EXPECT_EQ(fillEmpty(g, {"w"}), (std::vector<std::string>{"w"}));  // 빈 칸이 없다
  EXPECT_TRUE(fillEmpty(g, {}).empty());
}

TEST(GridEngine, MergeKeepingKeepsTopLeftAndMovesOthers) {
  // a b c
  // d e f   ← 왼쪽 위 2×2(a b d e)를 합치면 a 가 남고 b d e 는 빈 칸으로 간다
  // g h .
  Grid g = filled(3, 3);
  g.cells[8].camera.reset();
  g.cells[5].camera.reset();  // f 자리도 비운다
  auto moved = mergeKeeping(g, QRect(0, 0, 2, 2));
  ASSERT_TRUE(moved.has_value());
  EXPECT_EQ(*moved, (std::vector<std::string>{"e"}));  // 빈 칸 둘(f · 오른쪽 아래)에 b d, e 는 자리가 없다
  EXPECT_EQ(at(g, 0, 0).rs, 2);
  EXPECT_EQ(at(g, 0, 0).camera, "a");
  EXPECT_EQ(at(g, 1, 2).camera, "b");
  EXPECT_EQ(at(g, 2, 2).camera, "d");
  EXPECT_EQ(at(g, 0, 2).camera, "c");

  // 왼쪽 위가 비어 있으면 합친 칸도 빈 칸이라 옮기는 카메라가 행 우선으로 먼저 들어간다
  Grid h = filled(2, 2);
  h.cells[0].camera.reset();
  moved = mergeKeeping(h, QRect(0, 0, 2, 1));
  ASSERT_TRUE(moved.has_value());
  EXPECT_TRUE(moved->empty());
  EXPECT_EQ(at(h, 0, 0).camera, "b");

  // 안쪽 병합 칸을 흡수하고, 한 칸뿐이면 병합하지 않는다
  Grid k = filled(4, 4);
  merge(k, QRect(1, 1, 2, 2));
  ASSERT_TRUE(mergeKeeping(k, QRect(0, 0, 2, 2)).has_value());
  EXPECT_EQ(at(k, 0, 0).rs, 3);
  EXPECT_EQ(at(k, 0, 0).cs, 3);
  const Grid before = k;
  EXPECT_FALSE(mergeKeeping(k, QRect(1, 1, 1, 1)).has_value());
  EXPECT_EQ(k, before);
}
