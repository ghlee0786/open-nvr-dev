#include "screens/export/export_widgets.h"

#include <algorithm>

#include <QDateTimeEdit>
#include <QDesktopServices>
#include <QDir>
#include <QGridLayout>
#include <QStandardPaths>
#include <QToolButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "net/rest_client.h"
#include "screens/export/export_queue.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::exporting {

namespace m = ui::metrics;

namespace {

constexpr int kLaneHeight = 14;
constexpr int kBarHeight = 6;

QColor token(QStringView name) { return ui::ThemeManager::instance().color(name); }

}  // namespace

LaneView::LaneView(QWidget* parent) : QWidget(parent) {
  setMinimumWidth(120);
  setFixedHeight(kLaneHeight);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void LaneView::setData(const CameraEstimate& e, qint64 from_us, qint64 to_us) {
  e_ = e;
  from_ = from_us;
  to_ = to_us;
  update();
}

QSize LaneView::sizeHint() const { return {320, kLaneHeight}; }

void LaneView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  p.setPen(Qt::NoPen);
  p.setBrush(token(u"rs"));
  p.drawRoundedRect(r, m::kRadiusXs, m::kRadiusXs);
  if (to_ <= from_) return;
  auto x = [&](qint64 t) { return r.left() + r.width() * std::clamp<double>(double(t - from_) / double(to_ - from_), 0, 1); };
  auto span = [&](const Range& s) { return QRectF(QPointF(x(s.first), r.top()), QPointF(x(s.second), r.bottom())); };
  // 미리보기는 녹화 길이와 빠진 구간만 준다 — 바탕을 녹화로 칠하고 빠진 구간을 덮는다
  if (e_.recorded_us > 0 || !e_.gaps.isEmpty()) {
    p.setBrush(token(u"lane"));
    p.drawRoundedRect(r, m::kRadiusXs, m::kRadiusXs);
  }
  for (const Range& s : e_.gaps) {
    p.fillRect(span(s), token(u"bg"));
    p.fillRect(span(s), QBrush(token(u"rec"), Qt::BDiagPattern));
  }
  for (const Range& s : e_.forbidden) p.fillRect(span(s), token(u"ln3"));
  for (const Range& s : e_.other_node) {
    p.fillRect(span(s), token(u"rs"));
    p.setPen(QPen(token(u"ln3"), 1, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(span(s));
    p.setPen(Qt::NoPen);
  }
}

QDateTimeEdit* timeEdit(const QString& id, QWidget* parent) {
  auto* e = new QDateTimeEdit(parent);
  e->setObjectName(id);
  e->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
  e->setCalendarPopup(true);
  e->setFont(ui::uiFont(m::kTextBody));
  return e;
}

void setEditUs(QDateTimeEdit* edit, qint64 utc_us, const QTimeZone& zone) {
  const QDateTime t = QDateTime::fromMSecsSinceEpoch(utc_us / 1000, zone);
  edit->setDateTime(QDateTime(t.date(), t.time()));
}

qint64 editUs(const QDateTimeEdit* edit, const QTimeZone& zone) {
  return QDateTime(edit->date(), edit->time(), zone).toMSecsSinceEpoch() * 1000;
}

QString defaultFolder() {
  QString base = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
  if (base.isEmpty()) base = QDir::homePath();
  return QDir(base).filePath(QStringLiteral("NVRExport"));
}

QToolButton* choiceButton(const QString& id, const QString& title, const QString& sub, QWidget* parent) {
  auto* b = new QToolButton(parent);
  b->setObjectName(id);
  b->setCheckable(true);
  b->setText(title + QLatin1Char('\n') + sub);
  b->setAccessibleName(title);
  b->setToolButtonStyle(Qt::ToolButtonTextOnly);
  b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  b->setMinimumHeight(m::kRow * 2);
  return b;
}

QWidget* laneLegend(QWidget* parent) {
  auto* w = new QWidget(parent);
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceLg);
  const std::pair<QString, CameraEstimate> items[] = {
      {QStringLiteral("녹화"), [] { CameraEstimate e; e.recorded_us = 1; return e; }()},
      {QStringLiteral("공백 ✕"), [] { CameraEstimate e; e.gaps = {{0, 10}}; return e; }()},
      {QStringLiteral("권한 밖"), [] { CameraEstimate e; e.forbidden = {{0, 10}}; return e; }()},
      {QStringLiteral("다른 노드"), [] { CameraEstimate e; e.other_node = {{0, 10}}; return e; }()},
  };
  for (const auto& [text, e] : items) {
    auto* sw = new LaneView(w);
    sw->setMinimumWidth(m::kIcon);
    sw->setFixedSize(m::kIcon, m::kIconXs);
    sw->setData(e, 0, 10);
    auto* l = new QLabel(text, w);
    l->setProperty("muted", true);
    row->addWidget(sw);
    row->addWidget(l);
  }
  row->addStretch();
  return w;
}

EstimateView::EstimateView(net::RestClient* rest, const QString& id, int debounce_ms, QWidget* parent)
    : QWidget(parent), rest_(rest), id_(id) {
  setObjectName(id);
  debounce_ = new QTimer(this);
  debounce_->setSingleShot(true);
  debounce_->setInterval(debounce_ms);
  connect(debounce_, &QTimer::timeout, this, &EstimateView::send);

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceSm);
  lanes_ = new QWidget(this);
  lanes_->setObjectName(id + QStringLiteral("-lanes"));
  auto* grid = new QGridLayout(lanes_);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(m::kSpaceMd);
  grid->setVerticalSpacing(m::kSpaceXs);
  grid->setColumnStretch(1, 1);
  col->addWidget(lanes_);
  auto* foot = new QHBoxLayout;
  foot->addWidget(laneLegend(this), 1);
  status_label_ = new QLabel(this);
  status_label_->setObjectName(id + QStringLiteral("-status"));
  status_label_->setProperty("muted", true);
  foot->addWidget(status_label_);
  recalc_ = ui::kit::ghostButton(QStringLiteral("다시 계산"), this);
  recalc_->setObjectName(id + QStringLiteral("-recalc"));
  recalc_->hide();
  connect(recalc_, &QPushButton::clicked, this, &EstimateView::recalc);
  foot->addWidget(recalc_);
  col->addLayout(foot);
  warn_ = new QLabel(this);
  warn_->setObjectName(id + QStringLiteral("-warn"));
  warn_->setProperty("tone", QStringLiteral("warn"));
  warn_->setWordWrap(true);
  warn_->hide();
  col->addWidget(warn_);
  ui::kit::setThemedStyle(this, QStringLiteral("QLabel[muted=\"true\"] { color: {{tx3}}; } QLabel[tone=\"warn\"] { color: {{evt}}; }"));
}

void EstimateView::setQuery(const QStringList& cameras, const QMap<QString, QString>& names, qint64 from_us, qint64 to_us,
                            const QString& stream) {
  names_ = names;
  // 같은 조건이면 다시 묻지 않는다(changed → 화면 갱신 → setQuery 로 다시 들어와도 돌지 않게)
  if (cameras == cameras_ && from_us == from_ && to_us == to_) {
    if (stream == stream_) {
      rebuildLanes();  // 이름만 바뀌었을 수 있다
      return;
    }
  }
  cameras_ = cameras;
  from_ = from_us;
  to_ = to_us;
  stream_ = stream;
  ++gen_;  // 늦게 온 앞 답은 버린다
  estimate_ = {};
  rebuildLanes();
  if (cameras_.isEmpty() || to_ <= from_) {
    setStatus(Status::Idle, cameras_.isEmpty() ? QStringLiteral("카메라를 하나 이상 고르세요") : QString());
    return;
  }
  setStatus(Status::Busy, QStringLiteral("계산 중…"));
  debounce_->start();
}

void EstimateView::recalc() {
  if (cameras_.isEmpty() || to_ <= from_) return;
  setStatus(Status::Busy, QStringLiteral("계산 중…"));
  send();
}

void EstimateView::send() {
  debounce_->stop();
  if (!rest_) return;
  const quint64 gen = ++gen_;
  QPointer<EstimateView> self(this);
  rest_->post(kExports + QStringLiteral("/estimate"), estimateBody(cameras_, from_, to_, stream_), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (!r.ok) {
      self->setStatus(Status::Failed, ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending
                                          ? QStringLiteral("예상 불가 · 서버 준비 중")
                                          : QStringLiteral("예상 불가"));
      return;
    }
    self->estimate_ = estimateFromJson(r.body);
    self->setStatus(Status::Ready, QStringLiteral("예상 %1 · 파일 %2개").arg(sizeLabel(self->estimate_.bytes())).arg(self->estimate_.files()));
  });
}

void EstimateView::rebuildLanes() {
  auto* grid = static_cast<QGridLayout*>(lanes_->layout());
  while (QLayoutItem* it = grid->takeAt(0)) {
    delete it->widget();
    delete it;
  }
  int row = 0;
  for (const QString& cam : cameras_) {
    CameraEstimate e;
    e.camera = cam;
    for (const CameraEstimate& c : estimate_.cameras)
      if (c.camera == cam) e = c;
    auto* name = new QLabel(names_.value(cam, cam), lanes_);
    name->setMinimumWidth(120);
    auto* lane = new LaneView(lanes_);
    lane->setObjectName(QStringLiteral("%1-lane-%2").arg(id_).arg(row));
    lane->setData(e, from_, to_);
    auto* sum = new QLabel(status_ == Status::Ready ? laneSummary(e) : QStringLiteral("—"), lanes_);
    sum->setObjectName(QStringLiteral("%1-sum-%2").arg(id_).arg(row));
    sum->setProperty("muted", true);
    grid->addWidget(name, row, 0);
    grid->addWidget(lane, row, 1);
    grid->addWidget(sum, row, 2);
    ++row;
  }
}

void EstimateView::setStatus(Status s, const QString& text) {
  status_ = s;
  status_label_->setText(text);
  recalc_->setVisible(s == Status::Failed);
  if (s == Status::Ready) rebuildLanes();
  const QString w = s == Status::Ready ? estimateWarning(estimate_) : QString();
  warn_->setText(w.isEmpty() ? QString() : QStringLiteral("▲ ") + w);
  warn_->setVisible(!w.isEmpty());
  emit changed();
}

DualProgress::DualProgress(QWidget* parent) : QWidget(parent) {
  setFixedHeight(kBarHeight);
  setMinimumWidth(80);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void DualProgress::setValues(double server, double received, bool failed) {
  server_ = std::clamp(server, 0.0, 1.0);
  received_ = std::clamp(received, 0.0, 1.0);
  failed_ = failed;
  update();
}

QSize DualProgress::sizeHint() const { return {200, kBarHeight}; }

void DualProgress::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const QRect r = rect();
  p.fillRect(r, token(u"rs"));
  p.fillRect(QRect(r.left(), r.top(), int(r.width() * server_), r.height()), token(u"acb"));
  p.fillRect(QRect(r.left(), r.top(), int(r.width() * received_), r.height()), failed_ ? token(u"rec") : token(u"ac"));
}

TaskRow::TaskRow(ExportTask* task, const QString& id, const QTimeZone& zone, QWidget* parent)
    : QWidget(parent), task_(task), zone_(zone) {
  setObjectName(id);
  setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  col->setSpacing(m::kSpaceXs);
  auto* head = new QHBoxLayout;
  title_ = new QLabel(this);
  title_->setObjectName(id + QStringLiteral("-title"));
  title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  state_ = new QLabel(this);
  state_->setObjectName(id + QStringLiteral("-state"));
  head->addWidget(title_, 1);
  head->addWidget(state_);
  col->addLayout(head);
  range_ = new QLabel(this);
  range_->setProperty("muted", true);
  col->addWidget(range_);
  bar_ = new DualProgress(this);
  bar_->setObjectName(id + QStringLiteral("-bar"));
  col->addWidget(bar_);
  detail_ = new QLabel(this);
  detail_->setObjectName(id + QStringLiteral("-detail"));
  detail_->setProperty("muted", true);
  detail_->setWordWrap(true);
  detail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  col->addWidget(detail_);

  auto* btns = new QHBoxLayout;
  btns->setSpacing(m::kSpaceXs);
  auto mk = [&](const QString& text, const QString& suffix) {
    QPushButton* b = ui::kit::ghostButton(text, this);
    b->setObjectName(id + suffix);
    btns->addWidget(b);
    return b;
  };
  pause_ = mk(QStringLiteral("일시정지"), QStringLiteral("-pause"));
  confirm_ = mk(QStringLiteral("확인 · 이어받기"), QStringLiteral("-confirm"));
  retry_ = mk(QStringLiteral("다시 시도"), QStringLiteral("-retry"));
  cancel_ = mk(QStringLiteral("취소"), QStringLiteral("-cancel"));
  folder_ = mk(QStringLiteral("폴더 열기"), QStringLiteral("-folder"));
  ledger_ = mk(QStringLiteral("반출 기록"), QStringLiteral("-ledger"));
  btns->addStretch();
  col->addLayout(btns);

  connect(pause_, &QPushButton::clicked, this, [this] {
    if (!task_) return;
    task_->phase() == ExportTask::Phase::Paused ? task_->resume() : task_->pause();
  });
  connect(confirm_, &QPushButton::clicked, this, [this] {
    if (task_) task_->confirmNodeSwitch();
  });
  connect(retry_, &QPushButton::clicked, this, [this] {
    if (task_) task_->retry();
  });
  connect(cancel_, &QPushButton::clicked, this, [this] {
    if (task_) task_->cancel();
  });
  connect(folder_, &QPushButton::clicked, this, [this] {
    if (task_) QDesktopServices::openUrl(QUrl::fromLocalFile(task_->folder()));
  });
  connect(ledger_, &QPushButton::clicked, this, &TaskRow::ledgerRequested);
  if (task_) connect(task_, &ExportTask::changed, this, &TaskRow::refresh);
  ui::kit::setThemedStyle(this, QStringLiteral("#%1 { border-bottom: 1px solid {{ln}}; }"
                                               " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                                               " QLabel[tone=\"ok\"] { color: {{okt}}; }"
                                               " QLabel[tone=\"bad\"] { color: {{rect}}; }"
                                               " QLabel[tone=\"warn\"] { color: {{evt}}; }"
                                               " QLabel[tone=\"run\"] { color: {{ac}}; }")
                                    .arg(id));
  refresh();
}

void TaskRow::refresh() {
  if (!task_) return;
  using P = ExportTask::Phase;
  const P ph = task_->phase();
  const ExportJob& j = task_->job();
  title_->setText(task_->title());
  state_->setText(task_->label());
  const char* tone = ph == P::Done ? "ok" : ph == P::Failed || ph == P::Cancelled ? "bad"
                     : ph == P::NodeSwitch || ph == P::Paused                     ? "warn"
                                                                                  : "run";
  if (state_->property("tone").toString() != QLatin1String(tone)) {
    state_->setProperty("tone", QString::fromLatin1(tone));
    ui::kit::repolish(state_);
  }
  range_->setText(rangeLabel(task_->request().from_us, task_->request().to_us, zone_));
  const qint64 total = task_->totalBytes();
  const bool server_done = j.state == QLatin1String("ready") || j.state == QLatin1String("partial");
  bar_->setValues(server_done ? 1.0 : j.progress, total > 0 ? double(task_->receivedBytes()) / double(total) : 0,
                  ph == P::Failed);

  QString detail;
  switch (ph) {
    case P::Failed: detail = task_->error(); break;
    case P::Cancelled: detail = QStringLiteral("서버 작업을 지웠습니다"); break;
    case P::NodeSwitch:
      detail = QStringLiteral("▲ %1 로 전환됨 — 받은 파일은 그대로 두고 남은 구간을 이어받습니다")
                   .arg(task_->node().isEmpty() ? QStringLiteral("다른 노드") : task_->node());
      break;
    case P::Done: {
      QStringList hashes;
      for (const ExportFile& f : j.files)
        if (task_->isVerified(f.n) || task_->folder().isEmpty())
          hashes << QStringLiteral("%1  SHA-256 %2").arg(f.name, f.sha256.isEmpty() ? QStringLiteral("—") : f.sha256);
      detail = QStringLiteral("파일 %1개 · %2\n%3").arg(j.files.size()).arg(sizeLabel(total), hashes.join(QLatin1Char('\n')));
      break;
    }
    default: {
      QStringList parts;
      if (j.state == QLatin1String("awaiting_approval")) parts << QStringLiteral("결재를 기다립니다 — 승인되면 자동으로 준비합니다");
      else if (!server_done && !j.id.isEmpty()) parts << QStringLiteral("서버 준비 %1%").arg(qRound(j.progress * 100));
      if (total > 0) parts << QStringLiteral("받음 %1 / %2").arg(sizeLabel(task_->receivedBytes()), sizeLabel(total));
      if (ph == P::Downloading) {
        parts << speedLabel(task_->bytesPerSecond());
        const int eta = task_->etaSeconds();
        if (eta >= 0) parts << QStringLiteral("남은 시간 %1").arg(durationLabel(qint64(eta) * 1'000'000));
      }
      detail = parts.join(QStringLiteral(" · "));
    }
  }
  detail_->setText(detail);
  detail_->setProperty("tone", ph == P::Failed ? QStringLiteral("bad") : QString());
  ui::kit::repolish(detail_);

  pause_->setVisible(!task_->finished() && ph != P::NodeSwitch);
  pause_->setText(ph == P::Paused ? QStringLiteral("재개") : QStringLiteral("일시정지"));
  confirm_->setVisible(ph == P::NodeSwitch);
  retry_->setVisible(ph == P::Failed);
  cancel_->setVisible(!task_->finished());
  folder_->setVisible(!task_->folder().isEmpty() && task_->verifiedFiles() > 0);
  ledger_->setVisible(task_->finished() && !j.id.isEmpty());
}

}  // namespace nvr::client::screens::exporting
