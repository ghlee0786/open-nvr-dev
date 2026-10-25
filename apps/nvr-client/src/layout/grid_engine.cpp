#include "layout/grid_engine.h"

#include <algorithm>
#include <utility>

namespace nvr::client::layout {
namespace {

QRect areaOf(const Cell& cell) { return QRect(cell.c, cell.r, cell.cs, cell.rs); }

void sortCells(std::vector<Cell>& cells) {
  std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) {
    return a.r != b.r ? a.r < b.r : a.c < b.c;
  });
}

void clearCamera(Cell& cell) {
  cell.camera.reset();
  cell.stream = "auto";
}

// 길이를 n 칸으로 나눌 때 칸 i 의 시작 좌표(i = n 이면 끝 + gap). 간격을 뺀 길이를 정수로 등분한다.
std::vector<int> edges(int length, int n, int gap) {
  const int avail = std::max(0, length - gap * (n - 1));
  std::vector<int> start(static_cast<size_t>(n) + 1);
  for (int i = 0; i <= n; ++i) start[static_cast<size_t>(i)] = avail * i / n + gap * i;
  return start;
}

}  // namespace

Grid normalize(Grid g) {
  g.rows = std::clamp(g.rows, 1, kMaxGridDim);
  g.cols = std::clamp(g.cols, 1, kMaxGridDim);
  std::vector<bool> used(static_cast<size_t>(g.rows * g.cols), false);
  auto slot = [&](int r, int c) { return used[static_cast<size_t>(r * g.cols + c)]; };
  auto isFree = [&](const Cell& cell) {
    for (int r = cell.r; r < cell.r + cell.rs; ++r)
      for (int c = cell.c; c < cell.c + cell.cs; ++c)
        if (slot(r, c)) return false;
    return true;
  };

  std::vector<Cell> out;
  for (Cell cell : g.cells) {
    if (cell.r < 0 || cell.c < 0 || cell.r >= g.rows || cell.c >= g.cols) continue;
    cell.rs = std::clamp(cell.rs, 1, g.rows - cell.r);
    cell.cs = std::clamp(cell.cs, 1, g.cols - cell.c);
    if (cell.camera && cell.camera->empty()) cell.camera.reset();
    if (cell.stream.empty()) cell.stream = "auto";
    if (!isFree(cell)) {
      if (slot(cell.r, cell.c)) continue;
      cell.rs = cell.cs = 1;
    }
    for (int r = cell.r; r < cell.r + cell.rs; ++r)
      for (int c = cell.c; c < cell.c + cell.cs; ++c) used[static_cast<size_t>(r * g.cols + c)] = true;
    out.push_back(std::move(cell));
  }
  for (int r = 0; r < g.rows; ++r)
    for (int c = 0; c < g.cols; ++c)
      if (!slot(r, c)) out.push_back(Cell{r, c});
  sortCells(out);
  g.cells = std::move(out);
  return g;
}

int cellAt(const Grid& g, int r, int c) {
  for (size_t i = 0; i < g.cells.size(); ++i) {
    const Cell& cell = g.cells[i];
    if (r >= cell.r && r < cell.r + cell.rs && c >= cell.c && c < cell.c + cell.cs) return static_cast<int>(i);
  }
  return -1;
}

bool canMerge(const Grid& g, const QRect& area) {
  if (area.width() < 1 || area.height() < 1) return false;
  if (area.x() < 0 || area.y() < 0 || area.x() + area.width() > g.cols || area.y() + area.height() > g.rows)
    return false;
  int n = 0;
  for (const Cell& cell : g.cells) {
    const QRect cr = areaOf(cell);
    if (!cr.intersects(area)) continue;
    if (!area.contains(cr)) return false;
    ++n;
  }
  return n >= 2;
}

std::optional<int> merge(Grid& g, const QRect& area) {
  if (!canMerge(g, area)) return std::nullopt;
  Cell merged{area.y(), area.x(), area.height(), area.width()};
  int dropped = 0;
  std::vector<Cell> rest;
  sortCells(g.cells);
  for (const Cell& cell : g.cells) {
    if (!areaOf(cell).intersects(area)) {
      rest.push_back(cell);
    } else if (cell.camera) {
      if (!merged.camera) {
        merged.camera = cell.camera;
        merged.stream = cell.stream;
      } else {
        ++dropped;
      }
    }
  }
  rest.push_back(std::move(merged));
  g.cells = std::move(rest);
  g = normalize(std::move(g));
  return dropped;
}

QRect mergeArea(const Grid& g, const QRect& selection) {
  QRect area = selection.intersected(QRect(0, 0, g.cols, g.rows));
  if (area.isEmpty()) return {};
  for (bool grew = true; grew;) {
    grew = false;
    for (const Cell& cell : g.cells) {
      const QRect cr = areaOf(cell);
      if (cr.intersects(area) && !area.contains(cr)) {
        area = area.united(cr);
        grew = true;
      }
    }
  }
  return area;
}

std::vector<std::string> fillEmpty(Grid& g, const std::vector<std::string>& cameras) {
  size_t next = 0;
  for (Cell& cell : g.cells) {
    if (next == cameras.size()) break;
    if (cell.camera) continue;
    cell.camera = cameras[next++];
    cell.stream = "auto";
  }
  return std::vector<std::string>(cameras.begin() + static_cast<std::ptrdiff_t>(next), cameras.end());
}

std::optional<std::vector<std::string>> mergeKeeping(Grid& g, const QRect& selection) {
  const QRect area = mergeArea(g, selection);
  if (!canMerge(g, area)) return std::nullopt;
  // 왼쪽 위 칸만 카메라를 남겨 merge 가 그 카메라를 고르게 하고, 나머지는 합친 뒤 빈 칸으로 옮긴다
  sortCells(g.cells);
  const int top_left = cellAt(g, area.y(), area.x());
  std::vector<std::string> moving;
  for (size_t i = 0; i < g.cells.size(); ++i) {
    Cell& cell = g.cells[i];
    if (static_cast<int>(i) == top_left || !area.contains(areaOf(cell)) || !cell.camera) continue;
    moving.push_back(*cell.camera);
    clearCamera(cell);
  }
  merge(g, area);
  return fillEmpty(g, moving);
}

bool unmerge(Grid& g, int r, int c) {
  const int i = cellAt(g, r, c);
  if (i < 0) return false;
  const Cell big = g.cells[static_cast<size_t>(i)];
  if (big.rs == 1 && big.cs == 1) return false;
  g.cells.erase(g.cells.begin() + i);
  for (int dr = 0; dr < big.rs; ++dr)
    for (int dc = 0; dc < big.cs; ++dc) g.cells.push_back(Cell{big.r + dr, big.c + dc});
  Cell& top_left = g.cells[g.cells.size() - static_cast<size_t>(big.rs * big.cs)];
  top_left.camera = big.camera;
  top_left.stream = big.stream;
  g = normalize(std::move(g));
  return true;
}

std::vector<std::string> refill(Grid& target, const Grid& from) {
  std::vector<std::pair<std::string, std::string>> cams;  // camera, stream
  for (const Cell& cell : normalize(from).cells)
    if (cell.camera) cams.emplace_back(*cell.camera, cell.stream);
  size_t next = 0;
  for (Cell& cell : target.cells) {
    if (next < cams.size()) {
      cell.camera = cams[next].first;
      cell.stream = cams[next].second;
      ++next;
    } else {
      clearCamera(cell);
    }
  }
  std::vector<std::string> cut;
  for (; next < cams.size(); ++next) cut.push_back(cams[next].first);
  return cut;
}

std::vector<std::string> resize(Grid& g, int rows, int cols) {
  Grid out;
  out.rows = std::clamp(rows, 1, kMaxGridDim);
  out.cols = std::clamp(cols, 1, kMaxGridDim);
  for (const Cell& cell : g.cells)
    if ((cell.rs > 1 || cell.cs > 1) && cell.r + cell.rs <= out.rows && cell.c + cell.cs <= out.cols)
      out.cells.push_back(Cell{cell.r, cell.c, cell.rs, cell.cs});
  out = normalize(std::move(out));
  auto cut = refill(out, g);
  g = std::move(out);
  return cut;
}

std::optional<Grid> preset(const std::string& name) {
  struct Big {
    int r, c, n;
  };
  auto make = [](int dim, std::initializer_list<Big> bigs) {
    Grid g{dim, dim};
    for (const Big& b : bigs) g.cells.push_back(Cell{b.r, b.c, b.n, b.n});
    return normalize(std::move(g));
  };
  if (name == "1+5") return make(3, {{0, 0, 2}});
  if (name == "1+7") return make(4, {{0, 0, 3}});
  if (name == "1+12") return make(4, {{1, 1, 2}});
  if (name == "2+8") return make(4, {{0, 0, 2}, {0, 2, 2}});
  return std::nullopt;
}

std::vector<QRect> cellRects(const Grid& g, QSize area, int gap) {
  gap = std::max(0, gap);
  const int rows = std::max(1, g.rows), cols = std::max(1, g.cols);
  const auto xs = edges(area.width(), cols, gap);
  const auto ys = edges(area.height(), rows, gap);
  std::vector<QRect> out;
  out.reserve(g.cells.size());
  for (const Cell& cell : g.cells) {
    const int c0 = std::clamp(cell.c, 0, cols - 1), r0 = std::clamp(cell.r, 0, rows - 1);
    const int c1 = std::clamp(cell.c + cell.cs, c0 + 1, cols), r1 = std::clamp(cell.r + cell.rs, r0 + 1, rows);
    const int x = xs[static_cast<size_t>(c0)], y = ys[static_cast<size_t>(r0)];
    out.emplace_back(x, y, std::max(0, xs[static_cast<size_t>(c1)] - gap - x),
                     std::max(0, ys[static_cast<size_t>(r1)] - gap - y));
  }
  return out;
}

std::vector<std::string> dropCameras(Grid& g, int r, int c, const std::vector<std::string>& cameras) {
  const int start = cellAt(g, r, c);
  if (start < 0) return cameras;
  size_t k = 0;
  for (size_t i = static_cast<size_t>(start); i < g.cells.size() && k < cameras.size(); ++i, ++k) {
    g.cells[i].camera = cameras[k];
    g.cells[i].stream = "auto";
  }
  return std::vector<std::string>(cameras.begin() + static_cast<std::ptrdiff_t>(k), cameras.end());
}

bool dropTile(Grid& g, int from_r, int from_c, int to_r, int to_c, bool swap) {
  const int a = cellAt(g, from_r, from_c), b = cellAt(g, to_r, to_c);
  if (a < 0 || b < 0 || a == b) return false;
  Cell& src = g.cells[static_cast<size_t>(a)];
  Cell& dst = g.cells[static_cast<size_t>(b)];
  if (swap) {
    std::swap(src.camera, dst.camera);
    std::swap(src.stream, dst.stream);
  } else {
    dst.camera = src.camera;
    dst.stream = src.stream;
    clearCamera(src);
  }
  return true;
}

}  // namespace nvr::client::layout
