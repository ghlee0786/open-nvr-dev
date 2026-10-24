#include "screens/camera_tree/camera_tree.h"

#include <algorithm>

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDrag>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/mime.h"
#include "nvrcore/dto.h"
#include "ui/icons.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::camera_tree {

using nlohmann::json;
namespace m = ui::metrics;
using ui::kit::Probe;

namespace {

constexpr int kIndent = 16;
constexpr int kDot = 7;
constexpr int kChevron = 12;

QString statusId(Status s) {
  switch (s) {
    case Status::Ok: return QStringLiteral("ok");
    case Status::NotRecording: return QStringLiteral("not_recording");
    case Status::Offline: return QStringLiteral("offline");
    case Status::Unknown: break;
  }
  return QStringLiteral("unknown");
}

QString jstr(const json& d, const char* key) {
  auto it = d.find(key);
  return it != d.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

}  // namespace

// 행 하나 — 들여쓰기 · (폴더) 펼침 삼각형 · (카메라) 상태 점 · 이름 · 태그를 직접 그린다.
class TreeRow : public QWidget {
 public:
  TreeRow(CameraTree* tree, int index, const Row& row, QWidget* parent) : QWidget(parent), tree_(tree), index_(index), row_(row) {
    setObjectName(QStringLiteral("S1-08-row-%1").arg(index));
    setProperty("kind", row.folder ? QStringLiteral("folder") : QStringLiteral("camera"));
    setProperty("key", row.key);
    setProperty("label", row.label);
    setProperty("tag", row.tag);
    if (!row.folder) setProperty("status", statusId(row.status));
    if (row.folder) setProperty("expanded", row.expanded);
    setFixedHeight(m::kRow);
    setToolTip(row.label);
    setAccessibleName(row.tag.isEmpty() ? row.label : row.label + QStringLiteral(" · ") + row.tag);
  }

  void setSelected(bool on) {
    if (selected_ == on) return;
    selected_ = on;
    setProperty("selected", on);
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    auto& tm = ui::ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (selected_) p.fillRect(rect(), tm.color(u"sel"));
    else if (underMouse()) p.fillRect(rect(), tm.color(u"rs"));

    int x = m::kSpaceLg + row_.depth * kIndent;
    const int cy = height() / 2;
    if (row_.folder) {
      // 펼침 표시는 글리프 대신 직접 그린다(대체 글꼴 · 이모지로 바뀌지 않게)
      QPainterPath tri;
      if (row_.expanded) {
        tri.moveTo(x + 2, cy - 2);
        tri.lineTo(x + 10, cy - 2);
        tri.lineTo(x + 6, cy + 3);
      } else {
        tri.moveTo(x + 4, cy - 4);
        tri.lineTo(x + 9, cy);
        tri.lineTo(x + 4, cy + 4);
      }
      tri.closeSubpath();
      p.fillPath(tri, tm.color(u"tx4"));
      x += kChevron + m::kSpaceSm;
    } else {
      const QRectF dot(x, cy - kDot / 2.0, kDot, kDot);
      if (row_.status == Status::NotRecording && !row_.event) {
        // 속이 빈 점 = 연결됐지만 녹화 안 됨
        p.setPen(QPen(tm.color(u"tx4"), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(dot.adjusted(0.75, 0.75, -0.75, -0.75));
      } else {
        const char16_t* tok = row_.status == Status::Offline ? u"rec"
                              : row_.event                    ? u"ev"
                              : row_.status == Status::Ok     ? u"ok"
                                                              : u"tx4";
        p.setPen(Qt::NoPen);
        p.setBrush(tm.color(tok));
        p.drawEllipse(dot);
      }
      x += kDot + m::kSpaceSm;
    }

    const int right = width() - m::kSpaceLg;
    int text_right = right;
    if (!row_.tag.isEmpty()) {
      QFont f = ui::uiFont(m::kTextXs);
      p.setFont(f);
      const int w = QFontMetrics(f).horizontalAdvance(row_.tag);
      const char16_t* tok = row_.folder                       ? u"tx4"
                            : row_.status == Status::Offline  ? u"rect"
                            : row_.event                      ? u"evt"
                                                              : u"tx4";
      p.setPen(tm.color(tok));
      p.drawText(QRect(right - w, 0, w, height()), Qt::AlignVCenter | Qt::AlignRight, row_.tag);
      text_right = right - w - m::kSpaceSm;
    }
    const QFont f = ui::uiFont(m::kTextBody, row_.folder ? QFont::Medium : QFont::Normal);
    p.setFont(f);
    const bool dim = !row_.folder && (row_.status == Status::Offline || !tree_->liveCameras({row_.key}).size());
    p.setPen(tm.color(dim ? u"tx3" : u"tx"));
    const QRect tr(x, 0, std::max(0, text_right - x), height());
    p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(f).elidedText(row_.label, Qt::ElideRight, tr.width()));
  }

  void enterEvent(QEnterEvent*) override { update(); }
  void leaveEvent(QEvent*) override { update(); }

  void mousePressEvent(QMouseEvent* e) override {
    tree_->setFocus(Qt::MouseFocusReason);
    tree_->selectRow(index_);
    if (e->button() == Qt::LeftButton) {
      press_ = e->position().toPoint();
      // 폴더의 삼각형을 누르면 바로 접고 편다
      const int x = m::kSpaceLg + row_.depth * kIndent;
      if (row_.folder && press_.x() >= x - m::kSpaceXs && press_.x() < x + kChevron + m::kSpaceXs) {
        tree_->setExpanded(row_.key, !row_.expanded);
        press_ = {-1, -1};
      }
    }
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if (!(e->buttons() & Qt::LeftButton) || press_.x() < 0) return;
    if ((e->position().toPoint() - press_).manhattanLength() < QApplication::startDragDistance()) return;
    press_ = {-1, -1};
    tree_->startDrag(index_);  // 이 안에서 이 행이 지워질 수 있어 뒤에서 this 를 쓰지 않는다
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton) tree_->activateRow(index_);
  }
  void contextMenuEvent(QContextMenuEvent* e) override {
    tree_->selectRow(index_);
    tree_->runMenu(index_, e->globalPos());
  }

 private:
  CameraTree* tree_;
  int index_;
  Row row_;
  bool selected_ = false;
  QPoint press_{-1, -1};
};

CameraTree::CameraTree(net::RestClient* rest, QWidget* parent) : QWidget(parent), rest_(rest) {
  setObjectName(QStringLiteral("S1-08"));
  setFocusPolicy(Qt::ClickFocus);
  setAttribute(Qt::WA_StyledBackground);
  // 앱 QSS 에 없는 세그먼트 · 칩 모양(캔버스의 .seg · .chip)
  ui::kit::setThemedStyle(this, QStringLiteral(
      "#S1-08 { background: {{pn}}; }"
      "#S1-08-modes { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %1px; }"
      "#S1-08-modes QPushButton { border: 0; border-radius: %2px; min-height: %3px; padding: 0 12px;"
      " background: transparent; color: {{tx3}}; }"
      "#S1-08-modes QPushButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
      "QToolButton[chip=\"true\"] { border: 1px solid {{ln2}}; border-radius: %4px; min-height: %5px; padding: 0 8px;"
      " background: transparent; color: {{tx2}}; }"
      "QToolButton[chip=\"true\"]:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; }"
      "#S1-08-filter-offline { color: {{rect}}; } #S1-08-filter-not_recording { color: {{tx3}}; }"
      "#S1-08-filter-event { color: {{evt}}; }"
      "#S1-08-list { background: {{pn}}; border-top: 1px solid {{ln}}; }")
      .arg(m::kRadiusMd).arg(m::kRadiusSm).arg(m::kControlSmall).arg(m::kBadge / 2).arg(m::kBadge));

  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);

  auto* head = new ui::kit::SectionHeader(QStringLiteral("카메라"), ui::kit::SectionHeader::Level::Panel, this);
  head->setObjectName(QStringLiteral("S1-08-header"));
  head->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, 0);
  count_ = new QLabel(head);
  count_->setObjectName(QStringLiteral("S1-08-count"));
  count_->setFont(ui::uiFont(m::kTextSm));
  count_->setForegroundRole(QPalette::PlaceholderText);
  head->addWidget(count_);
  head->setHelp(QStringLiteral("카메라 트리"),
                QStringLiteral("카메라나 폴더를 그리드 칸으로 끌어다 놓으면 배치되고, 서버에 자동 저장되어 다른 PC 에서도 같은 "
                               "화면이 열립니다."),
                QStringLiteral("폴더를 놓으면 빈 칸부터 차례로 채웁니다. 이미 카메라가 있는 칸에 놓으면 바꾸고, Shift 를 누른 채 "
                               "놓으면 자리를 바꿉니다. 지역 · 그룹 · 전체 보기는 같은 카메라를 다른 기준으로 묶은 것입니다. "
                               "속이 빈 점 = 연결됐지만 녹화 안 됨. 더블클릭하면 그 카메라를 크게 보고, 오른쪽 클릭으로 재생 · "
                               "녹화 다운로드 · 진단을 엽니다."));
  box->addWidget(head);

  auto* seg_wrap = new QWidget(this);
  auto* seg_box = new QHBoxLayout(seg_wrap);
  seg_box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, 0);
  auto* seg = new QWidget(seg_wrap);
  seg->setObjectName(QStringLiteral("S1-08-modes"));
  seg->setAttribute(Qt::WA_StyledBackground);
  auto* seg_in = new QHBoxLayout(seg);
  seg_in->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  seg_in->setSpacing(m::kSpace2xs);
  modes_ = new QButtonGroup(this);
  const std::pair<Mode, const char*> modes[] = {{Mode::Region, "region"}, {Mode::Group, "group"}, {Mode::All, "all"}};
  const QString mode_names[] = {QStringLiteral("지역"), QStringLiteral("그룹"), QStringLiteral("전체")};
  for (int i = 0; i < 3; ++i) {
    auto* b = new QPushButton(mode_names[i], seg);
    b->setObjectName(QStringLiteral("S1-08-mode-") + QLatin1String(modes[i].second));
    b->setCheckable(true);
    b->setFont(ui::uiFont(m::kTextBody));
    b->setChecked(modes[i].first == mode_);
    modes_->addButton(b, static_cast<int>(modes[i].first));
    seg_in->addWidget(b);
  }
  connect(modes_, &QButtonGroup::idClicked, this, [this](int id) { setMode(static_cast<Mode>(id)); });
  seg_box->addWidget(seg);
  box->addWidget(seg_wrap);

  auto* search_wrap = new QWidget(this);
  auto* search_box = new QHBoxLayout(search_wrap);
  search_box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  search_ = new QLineEdit(search_wrap);
  search_->setObjectName(QStringLiteral("S1-08-search"));
  search_->setPlaceholderText(QStringLiteral("이름 · IP · 모델 검색"));
  search_->setAccessibleName(QStringLiteral("카메라 검색"));
  search_->setClearButtonEnabled(true);
  search_->addAction(ui::themedIcon(QStringLiteral("magnifying-glass")), QLineEdit::LeadingPosition);
  connect(search_, &QLineEdit::textChanged, this, &CameraTree::setQuery);
  search_box->addWidget(search_);
  box->addWidget(search_wrap);

  // 도크 폭(240~290)에 한 줄로 다 들어가지 않아 캔버스처럼 이벤트 칩을 둘째 줄에 둔다
  auto* chips_wrap = new QWidget(this);
  auto* chips_rows = new QVBoxLayout(chips_wrap);
  chips_rows->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, m::kSpaceMd);
  chips_rows->setSpacing(m::kSpaceSm);
  QHBoxLayout* chips_box = nullptr;
  const std::tuple<Filter, const char*, const char*, const char16_t*> chips[] = {
      {Filter::All, "all", "", u""},
      {Filter::Offline, "offline", "x-circle-fill", u"rect"},
      {Filter::NotRecording, "not_recording", "circle", u"tx3"},
      {Filter::Event, "event", "flag-fill", u"evt"},
  };
  for (const auto& [f, id, icon, tok] : chips) {
    auto* b = new QToolButton(chips_wrap);
    b->setObjectName(QStringLiteral("S1-08-filter-") + QLatin1String(id));
    b->setProperty("chip", true);
    b->setCheckable(true);
    b->setChecked(f == filter_);
    b->setFont(ui::uiFont(m::kTextSm));
    b->setToolButtonStyle(*icon ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonTextOnly);
    if (*icon) {
      const QString name = QLatin1String(icon);
      const QString token = QString::fromUtf16(tok);
      auto paint = [b, name, token] { b->setIcon(ui::colorIcon(name, ui::ThemeManager::instance().color(token))); };
      paint();
      connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, b, paint);
      b->setIconSize(QSize(m::kIconXs, m::kIconXs));
    }
    // 켜진 칩을 다시 누르면 전체로 돌아간다
    connect(b, &QToolButton::clicked, this, [this, f = f] { setFilter(filter_ == f ? Filter::All : f); });
    chips_[f] = b;
    if (!chips_box || f == Filter::Event) {
      if (chips_box) chips_box->addStretch();
      chips_box = new QHBoxLayout;
      chips_box->setSpacing(m::kSpaceSm);
      chips_rows->addLayout(chips_box);
    }
    chips_box->addWidget(b);
  }
  chips_box->addStretch();
  box->addWidget(chips_wrap);

  list_ = new QWidget;
  list_->setObjectName(QStringLiteral("S1-08-rows"));
  list_box_ = new QVBoxLayout(list_);
  list_box_->setContentsMargins(0, 0, 0, 0);
  list_box_->setSpacing(0);
  list_box_->addStretch();
  scroll_ = new QScrollArea;
  scroll_->setObjectName(QStringLiteral("S1-08-list"));
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll_->setWidget(list_);
  body_ = new ui::kit::ScreenState(scroll_, this);
  body_->setObjectName(QStringLiteral("S1-08-body"));
  connect(body_, &ui::kit::ScreenState::retryRequested, this, &CameraTree::reload);
  box->addWidget(body_, 1);

  event_timer_ = new QTimer(this);
  event_timer_->setInterval(30 * 1000);
  connect(event_timer_, &QTimer::timeout, this, &CameraTree::pruneEvents);

  setMinimumWidth(240);
  updateCounts();
}

void CameraTree::reload() {
  const quint64 gen = ++gen_;
  pending_ = 3;
  if (!loaded_) body_->showLoading();
  struct Target {
    const char* path;
    Probe* probe;
    net::ApiResult* result;
  };
  for (const Target& t : {Target{"/api/v1/cameras", &cameras_probe_, &cameras_result_},
                          Target{"/api/v1/regions", &regions_probe_, &regions_result_},
                          Target{"/api/v1/groups", &groups_probe_, &groups_result_}}) {
    ui::kit::featureProbe(rest_, QLatin1String(t.path), this, [this, gen, t](Probe p, const net::ApiResult& r) {
      if (gen != gen_) return;
      *t.probe = p;
      *t.result = r;
      if (--pending_ == 0) onLoaded();
    });
  }
}

void CameraTree::onLoaded() {
  loaded_ = true;
  if (cameras_probe_ == Probe::Available) {
    cameras_ = camerasFromJson(cameras_result_.body);
    // 목록 응답에 상태가 실려 오면 그것으로 시작한다(SSE 가 뒤에 덮어쓴다)
    if (cameras_result_.body.is_array())
      for (const json& c : cameras_result_.body) {
        const LiveState s = liveStateFromJson(c);
        const QString id = jstr(c, "id");
        if (id.isEmpty()) continue;
        LiveState& cur = states_[id];
        if (!s.connection.isEmpty()) cur.connection = s.connection;
        if (!s.recording.isEmpty()) cur.recording = s.recording;
      }
  }
  regions_ = regions_probe_ == Probe::Available ? regionsFromJson(regions_result_.body) : std::vector<Region>{};
  groups_ = groups_probe_ == Probe::Available ? groupsFromJson(groups_result_.body) : std::vector<Group>{};
  rebuild();
}

void CameraTree::handleSse(const net::SseEvent& ev) {
  const json& d = ev.data;
  if (ev.event == QLatin1String("reset") || ev.event == QLatin1String("perm_changed")) return reload();
  if (!d.is_object()) return;
  if (ev.event == QLatin1String("config_changed")) {
    const QString table = jstr(d, "table");
    if (table.startsWith(QLatin1String("camera")) || table.startsWith(QLatin1String("region")) ||
        table.startsWith(QLatin1String("group")))
      reload();
    return;
  }
  if (ev.event == QLatin1String("camera_state") || ev.event == QLatin1String("recording_state")) {
    const QString camera = jstr(d, "camera");
    if (camera.isEmpty()) return;
    LiveState& s = states_[camera];
    (ev.event == QLatin1String("camera_state") ? s.connection : s.recording) = jstr(d, "state");
    scheduleRebuild();
  } else if (ev.event == QLatin1String("event")) {
    const QString camera = jstr(d, "camera_id");
    if (camera.isEmpty()) return;
    event_at_ms_[camera] = QDateTime::currentMSecsSinceEpoch();
    states_[camera].event = true;
    if (!event_timer_->isActive()) event_timer_->start();
    scheduleRebuild();
  }
}

void CameraTree::pruneEvents() {
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  bool changed = false;
  for (auto it = event_at_ms_.begin(); it != event_at_ms_.end();) {
    if (now - it->second >= kEventHoldMs) {
      states_[it->first].event = false;
      it = event_at_ms_.erase(it);
      changed = true;
    } else {
      ++it;
    }
  }
  if (event_at_ms_.empty()) event_timer_->stop();
  if (changed) scheduleRebuild();
}

void CameraTree::focusSearch() {
  search_->setFocus(Qt::ShortcutFocusReason);
  search_->selectAll();
}

void CameraTree::setMode(Mode mode) {
  if (QAbstractButton* b = modes_->button(static_cast<int>(mode))) b->setChecked(true);
  if (mode_ == mode) return;
  mode_ = mode;
  rebuild();
}

void CameraTree::setQuery(const QString& query) {
  if (search_->text() != query) search_->setText(query);  // textChanged 가 다시 부른다
  if (query_ == query) return;
  query_ = query;
  rebuild();
}

void CameraTree::setFilter(Filter filter) {
  for (auto& [f, b] : chips_) b->setChecked(f == filter);
  if (filter_ == filter) return;
  filter_ = filter;
  rebuild();
}

void CameraTree::setExpanded(const QString& folder_key, bool expanded) {
  if (expanded == !collapsed_.count(folder_key)) return;
  if (expanded) collapsed_.erase(folder_key);
  else collapsed_.insert(folder_key);
  rebuild();
}

QWidget* CameraTree::rowWidget(int index) const {
  return index >= 0 && index < static_cast<int>(row_widgets_.size()) ? row_widgets_[index] : nullptr;
}

int CameraTree::currentRow() const {
  for (size_t i = 0; i < rows_.size(); ++i)
    if (rows_[i].key == selected_ && !selected_.isEmpty()) return static_cast<int>(i);
  return -1;
}

void CameraTree::selectRow(int index) {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return;
  selected_ = rows_[index].key;
  for (size_t i = 0; i < row_widgets_.size(); ++i) row_widgets_[i]->setSelected(static_cast<int>(i) == index);
  scroll_->ensureWidgetVisible(row_widgets_[index], 0, 0);
}

Counts CameraTree::counts() const { return countStates(cameras_, states_); }

void CameraTree::scheduleRebuild() {
  if (rebuild_queued_) return;
  rebuild_queued_ = true;
  // SSE 가 몰려 와도 한 번만 다시 그린다
  QTimer::singleShot(0, this, [this] {
    rebuild_queued_ = false;
    rebuild();
  });
}

void CameraTree::rebuild() {
  updateCounts();
  if (!loaded_) return;
  // 끌기 · 메뉴가 도는 동안(중첩 이벤트 루프) 행을 지우면 그 행의 이벤트 처리기가 지워진 객체로 돌아가므로 끝난 뒤로 미룬다
  if (hold_) {
    rebuild_after_drag_ = true;
    return;
  }
  // 상태 틀: 카메라 목록이 먼저, 그다음 이 모드가 기다리는 목록
  if (!ui::kit::applyProbe(body_, cameras_probe_, cameras_result_, {QStringLiteral("GET /api/v1/cameras")})) {
    rows_.clear();
  } else if (mode_ == Mode::Region &&
             !ui::kit::applyProbe(body_, regions_probe_, regions_result_, {QStringLiteral("GET /api/v1/regions")})) {
    rows_.clear();
  } else if (mode_ == Mode::Group &&
             !ui::kit::applyProbe(body_, groups_probe_, groups_result_, {QStringLiteral("GET /api/v1/groups")})) {
    rows_.clear();
  } else {
    BuildInput in;
    in.mode = mode_;
    in.cameras = &cameras_;
    in.regions = &regions_;
    in.groups = &groups_;
    in.states = &states_;
    in.query = query_;
    in.filter = filter_;
    in.collapsed = &collapsed_;
    rows_ = buildRows(in);
    if (!rows_.empty()) body_->showReady();
    else if (cameras_.empty())
      body_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"), QStringLiteral("카메라 탐색에서 카메라를 추가하세요"));
    else if (!query_.trimmed().isEmpty() || filter_ != Filter::All)
      body_->showEmpty(QStringLiteral("맞는 카메라가 없습니다"), QStringLiteral("검색어나 상태 필터를 바꿔 보세요"));
    else if (mode_ == Mode::Group)
      body_->showEmpty(QStringLiteral("그룹이 없습니다"), QStringLiteral("설정 › 지역 · 그룹에서 그룹을 만드세요"));
    else
      body_->showEmpty(QStringLiteral("보일 카메라가 없습니다"));
  }

  // 행 자신의 클릭 · 더블클릭 처리 안에서도 불리므로 바로 지우지 않는다
  for (TreeRow* w : row_widgets_) {
    w->hide();
    list_box_->removeWidget(w);
    w->deleteLater();
  }
  row_widgets_.clear();
  for (size_t i = 0; i < rows_.size(); ++i) {
    auto* w = new TreeRow(this, static_cast<int>(i), rows_[i], list_);
    w->setSelected(!selected_.isEmpty() && rows_[i].key == selected_);
    list_box_->insertWidget(static_cast<int>(i), w);
    row_widgets_.push_back(w);
  }
}

void CameraTree::updateCounts() {
  const Counts n = counts();
  count_->setText(loaded_ && cameras_probe_ == Probe::Available ? QStringLiteral("%1/%2").arg(n.connected).arg(n.total)
                                                                : QString());
  count_->setToolTip(QStringLiteral("연결 %1 · 전체 %2").arg(n.connected).arg(n.total));
  chips_[Filter::All]->setText(QStringLiteral("전체"));
  chips_[Filter::Offline]->setText(QStringLiteral("끊김 %1").arg(n.offline));
  chips_[Filter::NotRecording]->setText(QStringLiteral("녹화 안 됨 %1").arg(n.not_recording));
  chips_[Filter::Event]->setText(QStringLiteral("이벤트 %1").arg(n.event));
}

uint32_t CameraTree::permsOf(const QString& camera) const {
  for (const Camera& c : cameras_)
    if (c.id == camera) return c.perms;
  return 0;
}

QStringList CameraTree::liveCameras(const QStringList& cameras) const {
  QStringList out;
  for (const QString& c : cameras)
    if (permsOf(c) & nvr::perm::LIVE) out << c;
  return out;
}

QMimeData* CameraTree::dragMime(int index) const {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return nullptr;
  const QStringList cams = liveCameras(rows_[index].cameras);
  return cams.isEmpty() ? nullptr : layout::makeCameraMime(cams);
}

void CameraTree::startDrag(int index) {
  QMimeData* mime = dragMime(index);
  if (!mime) return;
  auto* drag = new QDrag(row_widgets_[index]);
  drag->setMimeData(mime);
  ++hold_;
  drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::CopyAction);
  release();
}

void CameraTree::runMenu(int index, const QPoint& global_pos) {
  QPointer<QMenu> menu = contextMenu(index, this);
  ++hold_;
  menu->exec(global_pos);
  delete menu;
  release();
}

void CameraTree::release() {
  if (--hold_ == 0 && rebuild_after_drag_) {
    rebuild_after_drag_ = false;
    scheduleRebuild();
  }
}

void CameraTree::invoke(const QString& id, const QVariantMap& args) {
  if (intent_) intent_(id, args);
}

void CameraTree::activateRow(int index) {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return;
  const Row& r = rows_[index];
  if (r.folder) return setExpanded(r.key, !r.expanded);
  invoke(QStringLiteral("live.focusCamera"), {{QStringLiteral("camera"), r.key}});
}

QMenu* CameraTree::contextMenu(int index, QWidget* parent) {
  auto* menu = new QMenu(parent);
  menu->setObjectName(QStringLiteral("S1-08-menu"));
  if (index < 0 || index >= static_cast<int>(rows_.size())) return menu;
  const Row& r = rows_[index];
  QStringList playable, exportable;
  for (const QString& c : r.cameras) {
    if (permsOf(c) & nvr::perm::PLAYBACK) playable << c;
    if (permsOf(c) & nvr::perm::EXPORT) exportable << c;
  }
  // 재생은 조금 전부터, 다운로드 구간은 최근 1시간을 처음 값으로 연다(받는 화면에서 바꾼다)
  QAction* play = menu->addAction(QStringLiteral("재생"), this, [this, playable] {
    invoke(QStringLiteral("playback.open"),
           {{QStringLiteral("cameras"), playable}, {QStringLiteral("at_us"), nowUs() - 30LL * 1000 * 1000}});
  });
  play->setObjectName(QStringLiteral("S1-08-menu-playback"));
  play->setEnabled(!playable.isEmpty());
  QAction* down = menu->addAction(QStringLiteral("녹화 다운로드…"), this, [this, exportable] {
    const qint64 end = nowUs();
    invoke(QStringLiteral("download.open"), {{QStringLiteral("cameras"), exportable},
                                             {QStringLiteral("start_us"), end - 3600LL * 1000 * 1000},
                                             {QStringLiteral("end_us"), end}});
  });
  down->setObjectName(QStringLiteral("S1-08-menu-download"));
  down->setEnabled(!exportable.isEmpty());
  menu->addSeparator();
  QAction* diag = menu->addAction(QStringLiteral("진단"), this, [this, camera = r.key] {
    invoke(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), camera}});
  });
  diag->setObjectName(QStringLiteral("S1-08-menu-diagnose"));
  diag->setEnabled(!r.folder);
  return menu;
}

void CameraTree::keyPressEvent(QKeyEvent* event) {
  const int cur = currentRow();
  const int n = static_cast<int>(rows_.size());
  switch (event->key()) {
    case Qt::Key_Down:
      if (n) selectRow(cur < 0 ? 0 : std::min(cur + 1, n - 1));
      return;
    case Qt::Key_Up:
      if (n) selectRow(cur < 0 ? 0 : std::max(cur - 1, 0));
      return;
    case Qt::Key_Left:
    case Qt::Key_Right:
      if (cur >= 0 && rows_[cur].folder) setExpanded(rows_[cur].key, event->key() == Qt::Key_Right);
      return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      if (cur >= 0) activateRow(cur);
      return;
    case Qt::Key_Menu:
      if (QWidget* w = rowWidget(cur)) runMenu(cur, w->mapToGlobal(QPoint(w->width() / 2, w->height())));
      return;
    default: QWidget::keyPressEvent(event);
  }
}

}  // namespace nvr::client::screens::camera_tree
