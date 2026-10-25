#include "screens/export/requests_panel.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::exporting {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;

namespace {

const QString kApprovePerm = QStringLiteral("export.approve");

QLabel* muted(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  return l;
}

QString kindText(const ExportJob& j) {
  if (j.kind == QLatin1String("subject_request")) return QStringLiteral("◆ 열람 요구");
  return j.origin == QLatin1String("download") ? QStringLiteral("녹화 다운로드") : QStringLiteral("반출");
}

}  // namespace

RequestsPanel::RequestsPanel(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S5-08"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);

  auto* chips = new QHBoxLayout;
  chips->setSpacing(m::kSpaceSm);
  filters_ = new QButtonGroup(this);
  const std::pair<RequestFilter, QString> items[] = {{RequestFilter::All, QStringLiteral("전체")},
                                                     {RequestFilter::Waiting, QStringLiteral("결재 대기")},
                                                     {RequestFilter::Subject, QStringLiteral("열람 요구")},
                                                     {RequestFilter::Closed, QStringLiteral("종결")}};
  const char* ids[] = {"all", "waiting", "subject", "closed"};
  for (int i = 0; i < 4; ++i) {
    auto* b = new QToolButton(this);
    b->setObjectName(QStringLiteral("S5-08-filter-%1").arg(QLatin1String(ids[i])));
    b->setText(items[i].second);
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    filters_->addButton(b, static_cast<int>(items[i].first));
    chips->addWidget(b);
  }
  filters_->button(static_cast<int>(RequestFilter::All))->setChecked(true);
  connect(filters_, &QButtonGroup::idClicked, this, [this](int id) { setFilter(static_cast<RequestFilter>(id)); });
  chips->addStretch();
  QPushButton* refresh = ui::kit::ghostButton(QStringLiteral("새로 고침"), this);
  refresh->setObjectName(QStringLiteral("S5-08-refresh"));
  connect(refresh, &QPushButton::clicked, this, &RequestsPanel::reload);
  chips->addWidget(refresh);
  col->addLayout(chips);

  list_ = new QWidget;
  list_box_ = new QVBoxLayout(list_);
  list_box_->setContentsMargins(0, 0, 0, 0);
  list_box_->setSpacing(m::kSpaceMd);
  list_box_->addStretch();
  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidget(list_);
  state_ = new ui::kit::ScreenState(scroll, this);
  state_->setObjectName(QStringLiteral("S5-08-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &RequestsPanel::reload);
  // 빈 상태의 [전체 보기]
  connect(state_, &ui::kit::ScreenState::actionRequested, this, [this] { setFilter(RequestFilter::All); });
  col->addWidget(state_, 1);

  ui::kit::setThemedStyle(this, QStringLiteral("QFrame[card=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                                               " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                                               " QLabel[tone=\"warn\"] { color: {{evt}}; }"
                                               " QLabel[tone=\"ok\"] { color: {{okt}}; }"
                                               " QLabel[tone=\"bad\"] { color: {{rect}}; }")
                                    .arg(m::kRadiusLg));
}

void RequestsPanel::reload() {
  if (!deps_.rest) return;
  if (jobs_.isEmpty()) state_->showLoading();
  const quint64 gen = ++gen_;
  QPointer<RequestsPanel> self(this);
  deps_.rest->get(kExports + QStringLiteral("?limit=200"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    const Probe probe = ui::kit::classifyProbe(r);
    if (!ui::kit::applyProbe(self->state_, probe, r,
                             {QStringLiteral("GET %1").arg(kExports), QStringLiteral("POST %1/{id}/approve").arg(kExports),
                              QStringLiteral("POST %1/{id}/reject").arg(kExports), QStringLiteral("POST %1/{id}/close").arg(kExports)},
                             QStringLiteral("EXPORT"))) {
      // 오류는 직전 목록을 흐리게 남긴다(ScreenState) — 서버 준비 중 · 권한 없음은 목록을 버린다
      if (probe != Probe::Error) self->loaded_ = false;
      return;
    }
    self->loaded_ = true;
    self->jobs_ = jobsFromJson(r.body);
    self->rebuild();
    emit self->waitingCountChanged(self->waitingCount());
  });
}

void RequestsPanel::setFilter(RequestFilter f) {
  filter_ = f;
  if (QAbstractButton* b = filters_->button(static_cast<int>(f))) b->setChecked(true);
  rebuild();
}

int RequestsPanel::waitingCount() const {
  return static_cast<int>(std::count_if(jobs_.begin(), jobs_.end(), [](const ExportJob& j) { return j.state == QLatin1String("awaiting_approval"); }));
}

const ExportJob* RequestsPanel::find(const QString& id) const {
  for (const ExportJob& j : jobs_)
    if (j.id == id) return &j;
  return nullptr;
}

bool RequestsPanel::mine(const ExportJob& j) const {
  if (j.created_by.isEmpty() || !deps_.me) return false;
  return deps_.me().contains(j.created_by);
}

bool RequestsPanel::canApprove() const { return deps_.can && deps_.can(kApprovePerm); }

void RequestsPanel::rebuild() {
  if (!loaded_) return;  // 서버 준비 중 · 권한 없음 · 첫 오류 상태를 거름 단추가 덮지 않게
  while (list_box_->count() > 1) {
    QLayoutItem* it = list_box_->takeAt(0);
    delete it->widget();
    delete it;
  }
  int shown = 0;
  for (const ExportJob& j : jobs_) {
    if (!matches(j, filter_)) continue;
    list_box_->insertWidget(shown++, card(j));
  }
  if (jobs_.isEmpty())
    state_->showEmpty(QStringLiteral("반출 · 열람 요청이 없습니다"), QStringLiteral("재생 · 이벤트 검색에서 X 로 내보내기를 시작합니다"));
  else if (!shown)
    state_->showEmpty(QStringLiteral("이 거름에 맞는 요청이 없습니다"), {}, QStringLiteral("전체 보기"));
  else
    state_->showReady();
}

QWidget* RequestsPanel::card(const ExportJob& j) {
  const QString id = QStringLiteral("S5-08-card-%1").arg(j.id);
  auto* c = new QFrame;
  c->setObjectName(id);
  c->setProperty("card", true);
  auto* col = new QVBoxLayout(c);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  col->setSpacing(m::kSpaceXs);

  auto* head = new QHBoxLayout;
  auto* kind = new QLabel(kindText(j), c);
  kind->setProperty("tone", j.kind == QLatin1String("subject_request") ? QStringLiteral("warn") : QString());
  head->addWidget(kind);
  QStringList names;
  for (const QString& cam : j.cameras) names << (deps_.camera_name ? deps_.camera_name(cam) : cam);
  auto* title = new QLabel(names.isEmpty() ? QStringLiteral("(카메라 정보 없음)") : names.join(QStringLiteral(", ")), c);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title, 1);
  auto* num = muted(j.id, c);
  num->setFont(ui::uiFont(m::kTextSm));
  head->addWidget(num);
  auto* st = new QLabel(stateLabel(j.state, j.progress), c);
  st->setObjectName(id + QStringLiteral("-state"));
  st->setProperty("tone", j.state == QLatin1String("awaiting_approval") ? QStringLiteral("warn")
                          : j.state == QLatin1String("rejected") || j.state == QLatin1String("failed") ? QStringLiteral("bad")
                          : j.state == QLatin1String("ready") ? QStringLiteral("ok")
                                                              : QString());
  head->addWidget(st);
  col->addLayout(head);

  QStringList meta{j.created_by.isEmpty() ? QStringLiteral("요청자 —") : j.created_by,
                   QStringLiteral("카메라 %1대").arg(j.cameras.size()), rangeLabel(j.from_us, j.to_us, deps_.zone),
                   j.format == QLatin1String("nvb_player") ? QStringLiteral("원본 + 재생기") : QStringLiteral("MP4")};
  const QString due = dueLabel(j.due_us, now());
  if (!due.isEmpty()) meta << QStringLiteral("기한 %1").arg(due);
  if (j.ledger_state == QLatin1String("closed")) meta << QStringLiteral("✓ 종결");
  col->addWidget(muted(meta.join(QStringLiteral(" · ")), c));
  if (!j.reason.isEmpty()) {
    auto* reason = new QLabel(QStringLiteral("사유: %1").arg(j.reason), c);
    reason->setWordWrap(true);
    col->addWidget(reason);
  }

  const bool waiting = j.state == QLatin1String("awaiting_approval");
  const bool closable = j.ledger_state == QLatin1String("open") && (j.state == QLatin1String("ready") || j.state == QLatin1String("partial"));
  if (waiting || closable) {
    auto* acts = new QHBoxLayout;
    acts->setSpacing(m::kSpaceSm);
    const bool own = mine(j), can = canApprove();
    auto gate = [&](QPushButton* b) {
      if (!can) {
        b->setEnabled(false);
        b->setToolTip(ui::kit::permissionTooltip(kApprovePerm));
      } else if (own) {
        b->setEnabled(false);
        b->setToolTip(QStringLiteral("본인 요청은 결재할 수 없습니다"));
      }
    };
    const QString jid = j.id;
    if (waiting) {
      QPushButton* ok = ui::kit::primaryButton(QStringLiteral("승인"), c);
      ok->setObjectName(id + QStringLiteral("-approve"));
      connect(ok, &QPushButton::clicked, this, [this, jid] { askApprove(jid); });
      QPushButton* no = ui::kit::secondaryButton(QStringLiteral("반려"), c);
      no->setObjectName(id + QStringLiteral("-reject"));
      connect(no, &QPushButton::clicked, this, [this, jid] { askReject(jid); });
      gate(ok);
      gate(no);
      acts->addWidget(ok);
      acts->addWidget(no);
    }
    if (closable) {
      QPushButton* close = ui::kit::secondaryButton(QStringLiteral("제공 · 종결"), c);
      close->setObjectName(id + QStringLiteral("-close"));
      connect(close, &QPushButton::clicked, this, [this, jid] { askClose(jid); });
      // 종결은 결재와 달리 요청자 본인도 할 수 있다(받아서 제공한 사람이 닫는다) — 권한만 본다
      if (!can) {
        close->setEnabled(false);
        close->setToolTip(ui::kit::permissionTooltip(kApprovePerm));
      }
      acts->addWidget(close);
    }
    acts->addStretch();
    if (own && waiting) {
      auto* note = muted(QStringLiteral("본인 요청 — 다른 결재자가 처리합니다"), c);
      note->setObjectName(id + QStringLiteral("-own"));
      acts->addWidget(note);
    }
    col->addLayout(acts);
  }
  return c;
}

ui::kit::DangerConfirm* RequestsPanel::confirm(const QString& id, const QString& title, const QString& impact,
                                               const QString& action, const QString& suffix) {
  auto* dlg = new ui::kit::DangerConfirm(title, impact, id, action, this);
  dlg->setObjectName(QStringLiteral("S5-08-confirm"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  QPointer<RequestsPanel> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg, id, suffix, action] {
    if (!self) return;
    json body = {{"reason", ss(dlg->reason())}};
    if (suffix == QLatin1String("close"))
      body = {{"method", "download"}, {"delivered_us", self->now()}, {"note", ss(dlg->reason())}};
    self->post(QStringLiteral("%1/%2/%3").arg(kExports, id, suffix), body, QStringLiteral("%1 — %2").arg(action, id));
  });
  dlg->open();
  return dlg;
}

ui::kit::DangerConfirm* RequestsPanel::askApprove(const QString& id) {
  const ExportJob* j = find(id);
  if (!j || j->state != QLatin1String("awaiting_approval") || !canApprove() || mine(*j)) return nullptr;
  return confirm(id, QStringLiteral("반출 요청을 승인할까요?"),
                 QStringLiteral("승인하면 서버가 파일을 만들고 요청자가 받을 수 있습니다 · 카메라 %1대 · %2 · 반출 대장에 승인자와 "
                                "사유가 남습니다.")
                     .arg(j->cameras.size())
                     .arg(rangeLabel(j->from_us, j->to_us, deps_.zone)),
                 QStringLiteral("승인"), QStringLiteral("approve"));
}

ui::kit::DangerConfirm* RequestsPanel::askReject(const QString& id) {
  const ExportJob* j = find(id);
  if (!j || j->state != QLatin1String("awaiting_approval") || !canApprove() || mine(*j)) return nullptr;
  return confirm(id, QStringLiteral("반출 요청을 반려할까요?"),
                 QStringLiteral("반려하면 이 요청으로는 파일을 만들 수 없습니다. 요청자는 사유를 보고 새로 요청합니다."),
                 QStringLiteral("반려"), QStringLiteral("reject"));
}

ui::kit::DangerConfirm* RequestsPanel::askClose(const QString& id) {
  const ExportJob* j = find(id);
  if (!j || j->ledger_state != QLatin1String("open") || !canApprove()) return nullptr;
  return confirm(id, QStringLiteral("제공하고 종결할까요?"),
                 QStringLiteral("▲ 종결하면 더 받을 수 없고 대장이 닫힙니다."), QStringLiteral("종결"), QStringLiteral("close"));
}

void RequestsPanel::post(const QString& path, const json& body, const QString& done_text) {
  if (!deps_.rest) return;
  QPointer<RequestsPanel> self(this);
  deps_.rest->post(path, body, [self, path, done_text](net::ApiResult r) {
    if (!self) return;
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available:
        emit self->notice(done_text);
        return self->reload();
      case Probe::ServerPending: return emit self->notice(QStringLiteral("서버 준비 중 — POST %1").arg(path));
      case Probe::NoPermission:
        emit self->notice(r.error.code == QLatin1String("self_approval") || r.error.message.contains(QStringLiteral("본인"))
                              ? QStringLiteral("본인 요청은 결재할 수 없습니다")
                              : ui::kit::permissionTooltip(kApprovePerm));
        return self->reload();
      case Probe::Error: return emit self->notice(QStringLiteral("처리하지 못했습니다 — %1").arg(r.error.message));
    }
  });
}

qint64 RequestsPanel::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

}  // namespace nvr::client::screens::exporting
