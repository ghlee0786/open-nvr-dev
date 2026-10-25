#include "screens/export/requests_panel.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/export/export_widgets.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::exporting {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;

namespace {

const QString kApprovePerm = QStringLiteral("export.approve");
const QString kRequestPerm = QStringLiteral("request.manage");

QPushButton* small(QPushButton* b, const QString& id) {
  ui::kit::setButtonSmall(b);
  b->setObjectName(id);
  return b;
}

}  // namespace

RequestsPanel::RequestsPanel(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S5-08"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(m::kSpaceXl + m::kSpace2xs, m::kSpaceLg + m::kSpace2xs, m::kSpaceXl + m::kSpace2xs, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd + m::kSpace2xs);

  // 머리: 제목 · 거름 알약 · ?(제목 줄 오른쪽 끝 — 공용 규칙)
  QHBoxLayout* head = headRow(
      QStringLiteral("반출 · 열람 요청"), QStringLiteral("S5-08 반출 · 열람 요청"),
      QStringLiteral("결재 권한(export.approve)이 있으면 대기 중인 요청을 승인하거나 반려합니다. 제공을 마치면 종결합니다."),
      QStringLiteral("본인이 올린 요청은 결재할 수 없습니다(직무 분리). 반려에는 사유가 필요합니다. 종결하면 더는 파일을 받을 수 "
                     "없고 대장이 닫힙니다. 모든 처리는 반출 대장에 남고, 감사자는 감사 화면(S20)에서 조회만 합니다. 열람 "
                     "요구는 접수일로부터 10일 안에 처리해야 합니다."),
      this);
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
    b->setProperty("chip", true);
    b->setFixedHeight(m::kBadge);
    filters_->addButton(b, static_cast<int>(items[i].first));
    headAddRight(head, b);
  }
  filters_->button(static_cast<int>(RequestFilter::All))->setChecked(true);
  connect(filters_, &QButtonGroup::idClicked, this, [this](int id) { setFilter(static_cast<RequestFilter>(id)); });
  col->addLayout(head);

  list_ = new QWidget;
  list_box_ = new QVBoxLayout(list_);
  list_box_->setContentsMargins(0, 0, 0, 0);
  list_box_->setSpacing(m::kSpaceMd + m::kSpace2xs);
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
  ui::kit::setThemedStyle(this, exportStyle());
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
  ask_.clear();
  if (QAbstractButton* b = filters_->button(static_cast<int>(f))) b->setChecked(true);
  rebuild();
}

int RequestsPanel::waitingCount() const {
  // 캔버스 waitCount: 내가 결재할 수 있는 대기만 센다(본인 요청 'mine' 은 빼고)
  return static_cast<int>(std::count_if(jobs_.begin(), jobs_.end(),
                                        [this](const ExportJob& j) { return j.state == QLatin1String("awaiting_approval") && !mine(j); }));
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

QString RequestsPanel::myName() const {
  const QStringList me = deps_.me ? deps_.me() : QStringList{};
  return me.size() > 1 && !me[1].isEmpty() ? me[1] : me.value(0);
}

bool RequestsPanel::canApprove() const { return deps_.can && deps_.can(kApprovePerm); }

bool RequestsPanel::closable(const ExportJob& j) const {
  return j.ledger_state == QLatin1String("open") && (j.state == QLatin1String("ready") || j.state == QLatin1String("partial"));
}

bool RequestsPanel::canCloseJob(const ExportJob& j) const {
  if (isSubject(j)) return deps_.can && deps_.can(kRequestPerm);
  return mine(j) || canApprove();
}

void RequestsPanel::rebuild() {
  if (!loaded_) return;  // 서버 준비 중 · 권한 없음 · 첫 오류 상태를 거름 단추가 덮지 않게
  // 누른 단추가 든 카드를 지우는 중일 수 있어 트리에서 떼고 나중에 지운다
  while (list_box_->count() > 1) {
    QLayoutItem* it = list_box_->takeAt(0);
    if (QWidget* w = it->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete it;
  }
  // 캔버스 순서: 내가 결재할 대기 → 그 밖(승인 · 반려 · 종결) → 본인 요청 대기. 같은 무리 안은 서버 순서 그대로
  QList<const ExportJob*> order;
  for (const ExportJob& j : jobs_) order << &j;
  auto rank = [this](const ExportJob* j) {
    if (j->state != QLatin1String("awaiting_approval")) return 1;
    return mine(*j) ? 2 : 0;
  };
  std::stable_sort(order.begin(), order.end(), [&](const ExportJob* a, const ExportJob* b) { return rank(a) < rank(b); });
  int shown = 0;
  for (const ExportJob* jp : order) {
    const ExportJob& j = *jp;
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
  const bool waiting = j.state == QLatin1String("awaiting_approval");
  const bool own = mine(j);
  auto* c = new QFrame;
  c->setObjectName(id);
  c->setProperty("card", waiting ? QStringLiteral("hot") : QStringLiteral("true"));
  auto* col = new QVBoxLayout(c);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceMd + m::kSpace2xs);
  col->setSpacing(m::kSpaceSm);

  // 1줄: 종류 꼬리표 · 제목 · 번호 · (오른쪽) 상태
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* kind = new QLabel(purposeLabel(j), c);
  kind->setObjectName(id + QStringLiteral("-kind"));
  kind->setProperty("kindtag", isSubject(j) ? QStringLiteral("subject") : QStringLiteral("plain"));
  head->addWidget(kind);
  QStringList names;
  for (const QString& cam : j.cameras) names << (deps_.camera_name ? deps_.camera_name(cam) : cam);
  auto* title = new QLabel(jobTitle(j, names.value(0), deps_.zone), c);
  title->setObjectName(id + QStringLiteral("-title"));
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  auto* num = mutedLabel(j.id, c);
  num->setFont(ui::monoFont(m::kTextXs));
  head->addWidget(num);
  head->addStretch(1);
  auto* st = new StatusLabel(c);
  st->setObjectName(id + QStringLiteral("-state"));
  st->setText(requestStateLabel(j, approved_here_.contains(j.id) ? myName() : QString()),
              waiting ? QStringLiteral("warn") : j.ledger_state == QLatin1String("closed") ? QStringLiteral("muted") : QString());
  head->addWidget(st);
  col->addLayout(head);

  // 2줄: 요청자 · 카메라 · 구간 · 형식 · 기한(또는 접수)
  auto* meta = new QHBoxLayout;
  meta->setSpacing(m::kSpaceXl);
  auto add = [&](const QString& text, bool mono = false, const char* tone = nullptr) {
    auto* l = new QLabel(text, c);
    l->setFont(mono ? ui::monoFont(m::kTextSm) : ui::uiFont(m::kTextSm, tone ? QFont::DemiBold : QFont::Normal));
    l->setProperty(tone ? "tone" : "meta", tone ? QVariant(QString::fromLatin1(tone)) : QVariant(true));
    meta->addWidget(l);
    return l;
  };
  add(QStringLiteral("요청 %1%2").arg(j.created_by.isEmpty() ? QStringLiteral("—") : j.created_by, own ? QStringLiteral("(본인)") : QString()));
  add(camerasSummary(names));
  add(shortRange(j.from_us, j.to_us, deps_.zone), true);
  add(jobFormatLabel(j));
  const QString due = dueLabel(j.due_us, now());
  if (!due.isEmpty()) {
    const QDateTime d = QDateTime::fromMSecsSinceEpoch(j.due_us / 1000, deps_.zone);
    const bool soon = j.due_us - now() <= 2 * 86400LL * 1'000'000;
    QLabel* l = add(QStringLiteral("기한 %1 · %2").arg(d.toString(QStringLiteral("MM-dd")), due), false, soon ? "warn" : nullptr);
    l->setObjectName(id + QStringLiteral("-due"));
    if (!soon) l->setProperty("muted", true);
  } else if (j.downloaded_us > 0) {
    // 캔버스 "받기 완료 10-17"
    QLabel* l = add(QStringLiteral("받기 완료 %1").arg(QDateTime::fromMSecsSinceEpoch(j.downloaded_us / 1000, deps_.zone).toString(QStringLiteral("MM-dd"))));
    l->setObjectName(id + QStringLiteral("-when"));
  } else if (j.created_us > 0) {
    const QDateTime t = QDateTime::fromMSecsSinceEpoch(j.created_us / 1000, deps_.zone);
    const bool today = t.date() == QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone).date();
    QLabel* l = add(QStringLiteral("접수 %1").arg(today ? QStringLiteral("오늘 ") + t.toString(QStringLiteral("HH:mm")) : t.toString(QStringLiteral("MM-dd HH:mm"))));
    l->setObjectName(id + QStringLiteral("-when"));
  }
  meta->addStretch(1);
  col->addLayout(meta);
  if (!j.reason.isEmpty()) {
    auto* reason = mutedLabel(j.reason, c, m::kTextSm);
    reason->setObjectName(id + QStringLiteral("-reason"));
    reason->setWordWrap(true);
    col->addWidget(reason);
  }

  const QString jid = j.id;
  // 결재(승인 · 반려) — 본인 요청이 아니고 대기 중일 때
  if (waiting && !own) {
    if (ask_ == QStringLiteral("rj-") + jid) {
      auto* row = new QFrame(c);
      row->setProperty("ask", true);
      auto* r = new QHBoxLayout(row);
      r->setContentsMargins(0, m::kSpaceMd, 0, 0);
      r->setSpacing(m::kSpaceSm);
      auto* lb = new QLabel(QStringLiteral("반려 사유"), row);
      lb->setFont(ui::uiFont(m::kTextSm));
      lb->setProperty("meta", true);
      auto* input = new QLineEdit(row);
      input->setObjectName(id + QStringLiteral("-rj-input"));
      input->setPlaceholderText(QStringLiteral("필수"));
      input->setAccessibleName(QStringLiteral("반려 사유 필수"));
      lb->setBuddy(input);
      QPushButton* ok = small(ui::kit::dangerButton(QStringLiteral("반려 확정"), row), id + QStringLiteral("-rj-ok"));
      QPushButton* no = small(ui::kit::ghostButton(QStringLiteral("그만두기"), row), id + QStringLiteral("-rj-no"));
      ok->setEnabled(false);
      connect(input, &QLineEdit::textChanged, ok, [ok](const QString& t) { ok->setEnabled(!t.trimmed().isEmpty()); });
      connect(ok, &QPushButton::clicked, this, [this, jid, input] { reject(jid, input->text()); });
      connect(no, &QPushButton::clicked, this, &RequestsPanel::clearAsk);
      r->addWidget(lb);
      r->addWidget(input, 1);
      r->addSpacing(m::kSpaceXl - m::kSpaceSm);  // 위험 단추는 다른 단추와 16 이상
      r->addWidget(ok);
      r->addSpacing(m::kSpaceXl - m::kSpaceSm);
      r->addWidget(no);
      col->addWidget(row);
      input->setFocus();
    } else {
      auto* r = new QHBoxLayout;
      r->setSpacing(m::kSpaceSm);
      QPushButton* ok = small(ui::kit::primaryButton(QStringLiteral("승인"), c), id + QStringLiteral("-approve"));
      QPushButton* no = small(ui::kit::secondaryButton(QStringLiteral("반려"), c), id + QStringLiteral("-reject"));
      connect(ok, &QPushButton::clicked, this, [this, jid] { approve(jid); });
      connect(no, &QPushButton::clicked, this, [this, jid] { askReject(jid); });
      for (QPushButton* b : {ok, no})
        if (!canApprove()) {
          b->setEnabled(false);
          b->setToolTip(ui::kit::permissionTooltip(kApprovePerm));
        }
      r->addWidget(ok);
      r->addWidget(no);
      r->addStretch(1);
      col->addLayout(r);
    }
  }
  // 제공 · 종결 — 받을 수 있게 된(승인된) 요청
  if (closable(j)) {
    if (ask_ == QStringLiteral("cl-") + jid) {
      auto* row = new QFrame(c);
      row->setProperty("ask", true);
      auto* r = new QHBoxLayout(row);
      r->setContentsMargins(0, m::kSpaceMd, 0, 0);
      r->setSpacing(m::kSpaceSm);
      auto* warn = new StatusLabel(row);
      warn->setObjectName(id + QStringLiteral("-cl-text"));
      warn->setText(QStringLiteral("▲ 종결하면 더 받을 수 없고 대장이 닫힙니다."));
      QPushButton* ok = small(ui::kit::primaryButton(QStringLiteral("종결"), row), id + QStringLiteral("-cl-ok"));
      QPushButton* no = small(ui::kit::ghostButton(QStringLiteral("그만두기"), row), id + QStringLiteral("-cl-no"));
      connect(ok, &QPushButton::clicked, this, [this, jid] { close(jid); });
      connect(no, &QPushButton::clicked, this, &RequestsPanel::clearAsk);
      r->addWidget(warn);
      r->addWidget(ok);
      r->addWidget(no);
      r->addStretch(1);
      col->addWidget(row);
    } else {
      auto* r = new QHBoxLayout;
      r->setSpacing(m::kSpaceSm);
      QPushButton* cl = small(ui::kit::secondaryButton(QStringLiteral("제공 · 종결"), c), id + QStringLiteral("-close"));
      connect(cl, &QPushButton::clicked, this, [this, jid] { askClose(jid); });
      if (!canCloseJob(j)) {
        cl->setEnabled(false);
        cl->setToolTip(ui::kit::permissionTooltip(isSubject(j) ? kRequestPerm : kApprovePerm));
      }
      QPushButton* ev = small(ui::kit::ghostButton(QStringLiteral("증거 보존 보기"), c), id + QStringLiteral("-evidence"));
      connect(ev, &QPushButton::clicked, this, [this] { emit intentRequested(QStringLiteral("bookmark.list"), {}); });
      r->addWidget(cl);
      r->addWidget(ev);
      r->addStretch(1);
      col->addLayout(r);
    }
  }
  if (own && waiting) {
    auto* note = mutedLabel(QStringLiteral("본인 요청 — 다른 결재자가 처리합니다"), c, m::kTextXs);
    note->setObjectName(id + QStringLiteral("-own"));
    col->addWidget(note);
  }
  return c;
}

bool RequestsPanel::approve(const QString& id) {
  const ExportJob* j = find(id);
  if (!j || j->state != QLatin1String("awaiting_approval") || !canApprove() || mine(*j)) return false;
  ask_.clear();
  QPointer<RequestsPanel> self(this);
  post(QStringLiteral("%1/%2/approve").arg(kExports, id), json::object(), QStringLiteral("승인 — %1").arg(id), [self, id] {
    if (self) self->approved_here_.insert(id);
  });
  return true;
}

bool RequestsPanel::askReject(const QString& id) {
  const ExportJob* j = find(id);
  if (!j || j->state != QLatin1String("awaiting_approval") || !canApprove() || mine(*j)) return false;
  ask_ = QStringLiteral("rj-") + id;
  rebuild();
  return true;
}

bool RequestsPanel::reject(const QString& id, const QString& reason) {
  const ExportJob* j = find(id);
  if (!j || reason.trimmed().isEmpty() || j->state != QLatin1String("awaiting_approval") || !canApprove() || mine(*j)) return false;
  ask_.clear();
  post(QStringLiteral("%1/%2/reject").arg(kExports, id), {{"reason", ss(reason.trimmed())}}, QStringLiteral("반려 — %1").arg(id));
  rebuild();
  return true;
}

bool RequestsPanel::askClose(const QString& id) {
  const ExportJob* j = find(id);
  if (!j || !closable(*j) || !canCloseJob(*j)) return false;
  ask_ = QStringLiteral("cl-") + id;
  rebuild();
  return true;
}

bool RequestsPanel::close(const QString& id) {
  const ExportJob* j = find(id);
  if (!j || !closable(*j) || !canCloseJob(*j)) return false;
  ask_.clear();
  post(QStringLiteral("%1/%2/close").arg(kExports, id), {{"method", "download"}, {"delivered_us", now()}, {"note", ""}},
       QStringLiteral("종결 — %1").arg(id));
  rebuild();
  return true;
}

void RequestsPanel::clearAsk() {
  if (ask_.isEmpty()) return;
  ask_.clear();
  rebuild();
}

void RequestsPanel::post(const QString& path, const json& body, const QString& done_text, std::function<void()> ok) {
  if (!deps_.rest) return;
  QPointer<RequestsPanel> self(this);
  deps_.rest->post(path, body, [self, path, done_text, ok](net::ApiResult r) {
    if (!self) return;
    switch (ui::kit::classifyProbe(r)) {
      case Probe::Available:
        if (ok) ok();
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
