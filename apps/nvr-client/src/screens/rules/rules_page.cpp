#include "screens/rules/rules_page.h"

#include <algorithm>
#include <memory>
#include <string_view>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTimeEdit>
#include <QTimeZone>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/session_manager.h"
#include "screens/rules/rule_delete_dialog.h"
#include "screens/rules/symbol_label.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::rules {

namespace m = ui::metrics;
using nlohmann::json;

namespace {

const QString kRules = QStringLiteral("/api/v1/event-rules");
const QString kManage = QStringLiteral("event.rule.manage");
const QStringList kEndpoints = {QStringLiteral("GET /api/v1/event-rules"), QStringLiteral("POST /api/v1/event-rules"),
                                QStringLiteral("PUT /api/v1/event-rules/{id}"), QStringLiteral("DELETE /api/v1/event-rules/{id}")};
// 실제 출력 포함 시험 — PRD 표에 아직 없는 서버 API(계약 제안: 본문 {rule, event, real:true} → {actions:[{ok}]}).
// 404 · 405 · 501 이면 "서버 준비 중 · 보내지 않음" 으로 보인다.
const QString kTestEndpoint = QStringLiteral("/api/v1/event-rules/test");
// 캔버스 목록 칸 flex: 1 1 260px(편집 칸 999) — 남는 폭은 거의 편집 칸으로 가서 목록은 260 언저리(1440 캔버스에서 262)
constexpr int kListWidth = 262;
constexpr int kTestEvents = 200;                       // 시험 실행이 훑는 최근 이벤트 수
constexpr qint64 kStatsWindowUs = 7LL * 24 * 3600 * 1'000'000;  // 최근 7일
constexpr int kCondKeyWidth = 44;                      // 조건 칸 이름 열(캔버스 44)

QLabel* label(const QString& text, QWidget* parent, int px = m::kTextBody, QFont::Weight w = QFont::Normal) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(px, w));
  return l;
}

QLabel* muted(const QString& text, QWidget* parent, int px = m::kTextSm) {
  auto* l = label(text, parent, px);
  l->setProperty("role", QStringLiteral("muted"));
  return l;
}

SymbolLabel* symbol(const QString& name, QWidget* parent, int px = m::kTextSm, QFont::Weight w = QFont::Normal) {
  auto* s = new SymbolLabel(parent);
  s->setObjectName(name);
  s->setTextFont(ui::uiFont(px, w));
  return s;
}

void setTone(QWidget* w, const QString& tone) {
  w->setProperty("tone", tone);
  ui::kit::repolish(w);
}

// 아이콘만 있는 작은 고스트 버튼(✕ 빼기 · 닫기) — 접근 이름 + 툴팁
QPushButton* smallGhost(const QString& icon, const QString& name, const QString& accessible, QWidget* parent) {
  auto* b = ui::kit::ghostButton(QString(), parent);
  b->setObjectName(name);
  b->setIcon(ui::themedIcon(icon));
  b->setIconSize(QSize(m::kIconXs, m::kIconXs));
  b->setAccessibleName(accessible);
  b->setToolTip(accessible);
  ui::kit::setButtonSmall(b);  // 버튼 기본 QSS 의 최소 높이(28) 대신 작은 버튼(24) — 캔버스 ✕ 24×24
  b->setFixedSize(m::kControlSmall, m::kControlSmall);
  return b;
}

QPushButton* addButton(const QString& text, const QString& name, QWidget* parent) {
  auto* b = ui::kit::ghostButton(text, parent);
  b->setObjectName(name);
  b->setProperty("addLink", true);
  ui::kit::setButtonSmall(b);
  return b;
}

QComboBox* compactCombo(const QString& name, const QString& accessible, QWidget* parent) {
  auto* c = new QComboBox(parent);
  c->setObjectName(name);
  c->setAccessibleName(accessible);
  c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  c->setMinimumContentsLength(4);
  return c;
}

// 지운 행은 바로 부모에서 떼어(findChild 에 걸리지 않게) 나중에 지운다 — 그 행의 단추 신호 안에서 다시 그릴 수 있게
void clearBox(QVBoxLayout* box) {
  while (QLayoutItem* it = box->takeAt(0)) {
    if (QWidget* w = it->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    } else if (QLayout* l = it->layout()) {
      while (QLayoutItem* c = l->takeAt(0)) {
        if (QWidget* w = c->widget()) {
          w->hide();
          w->setParent(nullptr);
          w->deleteLater();
        }
        delete c;
      }
    }
    delete it;
  }
}

QFrame* card(const QString& name, const QString& title, const QString& chip, const QString& help_title, const QString& help_body,
             const QString& help_detail, QWidget* parent, QVBoxLayout** body) {
  auto* f = new QFrame(parent);
  f->setObjectName(name);
  f->setProperty("card", true);
  auto* col = new QVBoxLayout(f);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* head = new QFrame(f);
  head->setProperty("cardHead", true);
  auto* row = new QHBoxLayout(head);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  row->setSpacing(m::kSpaceMd);
  row->addWidget(label(title, head, m::kTextBody, QFont::DemiBold));
  auto* c = label(chip, head, m::kTextXs);
  c->setProperty("role", QStringLiteral("chip"));
  row->addWidget(c);
  row->addStretch(1);
  row->addWidget(new ui::HelpButton(help_title, help_body, help_detail, head));
  col->addWidget(head);
  auto* inner = new QWidget(f);
  *body = new QVBoxLayout(inner);
  (*body)->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceLg);
  (*body)->setSpacing(m::kSpaceSm);
  col->addWidget(inner, 1);
  return f;
}

// 좁아지면 말줄임(…)으로 그리는 한 줄 글자 — 카드가 줄어도 가로로 넘치지 않게. text() 는 전체 글자다.
class ElideLabel : public QLabel {
 public:
  using QLabel::QLabel;
  QSize minimumSizeHint() const override { return {0, QLabel::minimumSizeHint().height()}; }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    const QRect r = contentsRect();
    const QString shown = fontMetrics().elidedText(text(), Qt::ElideRight, r.width());
    style()->drawItemText(&p, r, int(alignment()) | Qt::TextSingleLine, palette(), isEnabled(), shown, foregroundRole());
  }
};

ElideLabel* elided(const QString& text, QWidget* parent, int px, bool mute = false) {
  auto* l = new ElideLabel(text, parent);
  l->setFont(ui::uiFont(px));
  l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  l->setToolTip(text);
  if (mute) l->setProperty("role", QStringLiteral("muted"));
  return l;
}

// 제목 · 설명 한 줄(동작 줄 · 시험 결과 줄). 제목을 먼저 다 보이고 설명은 남는 폭에 오른쪽 정렬로 둔다 —
// 카드가 좁으면 설명부터 줄고(말줄임, 그래도 최소 kMinDetail 는 남김) 그다음 제목이 준다.
class PairLine : public QWidget {
 public:
  static constexpr int kGap = 8, kMinDetail = 44;
  PairLine(QWidget* title, QWidget* detail, QWidget* parent) : QWidget(parent), title_(title), detail_(detail) {
    title_->setParent(this);
    detail_->setParent(this);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  }
  QSize sizeHint() const override {
    const QSize a = title_->sizeHint(), b = detail_->sizeHint();
    return {a.width() + kGap + b.width(), std::max(a.height(), b.height())};
  }
  QSize minimumSizeHint() const override { return {0, sizeHint().height()}; }
  // 글자가 바뀐 뒤 다시 나눈다
  void relayout() {
    updateGeometry();
    place();
  }

 protected:
  void resizeEvent(QResizeEvent*) override { place(); }

 private:
  void place() {
    const int w = width(), h = height();
    const int tw = title_->sizeHint().width(), dw = detail_->sizeHint().width();
    const int keep = std::min(dw, kMinDetail);
    const int t = std::max(0, std::min(tw, w - kGap - keep));
    const int d = std::max(0, std::min(dw, w - kGap - t));
    title_->setGeometry(0, 0, t, h);
    detail_->setGeometry(w - d, 0, d, h);
  }

  QWidget* title_;
  QWidget* detail_;
};

// 줄 전체를 누르면 activated(알람 콘솔 행과 같은 방식)
class ClickRow : public QFrame {
 public:
  using QFrame::QFrame;
  std::function<void()> activated;

 protected:
  void mousePressEvent(QMouseEvent* e) override { e->accept(); }
  void mouseReleaseEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && activated) activated();
    QFrame::mouseReleaseEvent(e);
  }
};

QString failText(const net::ApiResult& r, const QString& endpoint) {
  if (ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending) return QStringLiteral("서버 준비 중 · %1").arg(endpoint);
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · event.rule.manage 필요");
  if (r.error.http_status == 409) return QStringLiteral("다른 관리자와 충돌 · 다시 불러온 뒤 저장");
  if (r.error.http_status == 400)
    if (QString t = ruleRejectionText(r.error.message); !t.isEmpty()) return t;
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

// 우선순위 → 아이콘 · 토큰(디자인 시스템 3절: ◆ diamond-fill rect · ▲ triangle-fill evt · ● record-fill ac)
QString priorityIcon(int p) {
  return p >= kPriorityCritical ? QStringLiteral("diamond-fill") : p == kPriorityHigh ? QStringLiteral("triangle-fill") : QStringLiteral("record-fill");
}
QString priorityTone(int p) { return p >= kPriorityCritical ? QStringLiteral("rect") : p == kPriorityHigh ? QStringLiteral("evt") : QStringLiteral("ac"); }
QString priorityWord(int p) { return p >= kPriorityCritical ? QStringLiteral("심각") : p == kPriorityHigh ? QStringLiteral("높음") : QStringLiteral("보통"); }

// 서버가 아직 실행하지 않는 항목 — 고르기에서 흐리게(고를 수 없음) · 까닭은 풍선말. 처음 보이는 항목은 고를 수 있는 것으로
void dimUnsupported(QComboBox* pick, const std::function<bool(const QString&)>& supported) {
  auto* model = qobject_cast<QStandardItemModel*>(pick->model());
  int first = -1;
  for (int i = 0; i < pick->count(); ++i) {
    if (supported(pick->itemData(i).toString())) {
      if (first < 0) first = i;
      continue;
    }
    if (model)
      if (QStandardItem* it = model->item(i)) it->setEnabled(false);
    pick->setItemData(i, QStringLiteral("서버가 아직 실행하지 않습니다 — 지원 목록(R12.2)에 들면 고를 수 있습니다"), Qt::ToolTipRole);
  }
  if (first >= 0) pick->setCurrentIndex(first);
}

bool actionHasParams(const QString& type) {
  return type != QLatin1String("alarm") && type != QLatin1String("layout") && type != QLatin1String("audit");
}

// 글자 사이 어디서든 줄을 바꿀 수 있게(캔버스 word-break: break-all) — 글자마다 폭 없는 공백(U+200B)을 끼운다
QString breakAnywhere(const QString& s) {
  QString out;
  out.reserve(s.size() * 2);
  for (const QChar c : s) {
    out += c;
    out += QChar(0x200B);
  }
  return out;
}

// 동작 제목 칸 — 알람은 "알람 콘솔" + 우선순위 아이콘 · 글자(캔버스 "알람 콘솔 ◆ 심각"), 그 밖은 actionTitle 한 줄(말줄임)
QWidget* actionTitleWidget(const Action& a, int priority, const Directory& dir, QWidget* parent, int px, const QString& name) {
  auto* title = elided(actionTitle(a, dir), parent, px);
  title->setObjectName(name);
  if (a.type != QLatin1String("alarm")) return title;
  auto* box = new QWidget(parent);
  box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  auto* h = new QHBoxLayout(box);
  h->setContentsMargins(0, 0, 0, 0);
  h->setSpacing(m::kSpaceXs);
  title->setParent(box);
  title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  h->addWidget(title);
  auto* sym = symbol(name + QStringLiteral("-prio"), box, px);
  sym->set(priorityIcon(priority), priorityWord(priority), priorityTone(priority));
  sym->setTextTone(QStringLiteral("tx"));
  sym->setIconSize(px - 2);
  h->addWidget(sym);
  h->addStretch(1);
  return box;
}

}  // namespace

// ---------------------------------------------------------------- 만들기

RulesPage::RulesPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S19"));
  setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildBands());
  auto* body = new QWidget;
  auto* split = new QHBoxLayout(body);
  split->setContentsMargins(0, 0, 0, 0);
  split->setSpacing(0);
  split->addWidget(buildList(body));
  split->addWidget(buildEditor(body), 1);
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S19-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &RulesPage::reload);
  col->addWidget(state_, 1);

  ui::kit::setThemedStyle(
      this, QStringLiteral(
                "#S19 { background: {{bg}}; }"
                " #S19-01 { background: {{pn}}; border-right: 1px solid {{ln}}; }"
                " #S19-01-head { border-bottom: 1px solid {{ln}}; }"
                " #S19-01-rows, #S19-editor-body { background: transparent; }"
                " QFrame[card=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                " QFrame[card=\"true\"][error=\"true\"] { border-color: {{rec}}; }"
                " QFrame[cardHead=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; border-radius: 0; background: transparent; }"
                " QFrame[item=\"true\"] { border: 1px solid {{ln3}}; border-radius: %2px; background: transparent; }"
                " QFrame[actionRow=\"true\"] { border: 1px solid {{ln}}; border-radius: %2px; background: transparent; }"
                " QFrame[actionRow=\"true\"][expanded=\"true\"] { border-color: {{ln3}}; }"
                " QFrame[item=\"true\"][error=\"true\"], QFrame[actionRow=\"true\"][error=\"true\"] { border-color: {{rec}}; }"
                " QFrame[ruleRow=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; background: transparent; }"
                " QFrame[ruleRow=\"true\"]:hover { background: {{rs}}; }"
                " QFrame[ruleRow=\"true\"][selected=\"true\"] { background: {{sel}}; border-left: 3px solid {{ac}}; }"
                " QLabel[role=\"chip\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 9px; padding: 1px 8px; }"
                " QLabel[role=\"muted\"] { color: {{tx3}}; }"
                " QLabel[role=\"mono\"] { color: {{tx3}}; font-family: 'IBM Plex Mono', Consolas, monospace; }"
                " QLabel[role=\"num\"] { font-family: 'IBM Plex Mono', Consolas, monospace; font-weight: 600; }"
                " QLabel[ruleName=\"off\"] { color: {{tx3}}; }"
                " QLabel[tone=\"warn\"] { color: {{evt}}; }"
                " QLabel[tag] { border-radius: 8px; padding: 0 7px; border: 1px solid {{ln2}}; color: {{tx3}}; }"
                " QLabel[tag=\"sent\"] { border-color: {{wl}}; color: {{evt}}; }"
                " QLabel[tag=\"failed\"] { border-color: {{bl}}; color: {{rect}}; }"
                " #S19-prio, #S19-05-mode { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: 7px; }"
                " #S19-prio QPushButton, #S19-05-mode QPushButton { border: none; background: transparent; color: {{tx3}}; padding: 0 10px; }"
                " #S19-prio QPushButton:checked, #S19-05-mode QPushButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
                " QPushButton[seg=\"true\"]:checked { background: {{acb}}; color: {{act}}; border: 1px solid {{ac}}; font-weight: 600; }"
                " QPushButton[day=\"true\"] { padding: 0; min-width: 0; }"  // 요일 한 글자가 버튼 기본 안쪽 여백에 잘리지 않게
                " QPushButton[addLink=\"true\"] { color: {{ac}}; }"
                " QLineEdit[error=\"true\"] { border: 1px solid {{rec}}; }"
                " #S19-failed { background: {{bb}}; border-bottom: 1px solid {{bl}}; }"
                " #S19-errors { background: {{wb}}; border-bottom: 1px solid {{wl}}; }"
                " #S19-toast { background: {{okb}}; border-bottom: 1px solid {{ln}}; }"
                " #S19-05 { background: {{pn}}; border: 1px solid {{ac}}; border-radius: %1px; }"
                " #S19-05-realAsk { background: {{wb}}; border: 1px solid {{wl}}; border-radius: %2px; }"
                " #S19-06 { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
                " #S19-06-delete { color: {{rect}}; }"
                " #S19-06-compare { color: {{ac}}; border: none; background: transparent; text-decoration: underline; padding: 0; }")
                .arg(m::kRadiusLg)
                .arg(m::kRadiusMd));

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, &RulesPage::save);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { paintIcons(); });

  if (deps_.session) {
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
      switching_ = s == net::SessionManager::State::Reconnecting;
      refreshState();
    });
    // 전환 뒤 — 미뤄 둔 저장이 있으면 다시 보낸다(공통 규칙 '전환 뒤 다시 보냄'). 편집 중이 아니면 새 Active 의 목록으로 다시 받는다.
    connect(deps_.session, &net::SessionManager::sessionRestored, this, [this] {
      switching_ = false;
      if (resend_) {
        resend_ = false;
        return save();
      }
      if (loaded_ && !dirty() && stash_.isEmpty() && !saving_) reload();
    });
    switching_ = deps_.session->state() == net::SessionManager::State::Reconnecting;
  }
  paintIcons();
  refreshState();
  refreshTest();
}

QWidget* RulesPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S19-head"));
  auto* title = label(QStringLiteral("이벤트 규칙"), bar, m::kTextMd, QFont::DemiBold);
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S19 이벤트 규칙"),
      QStringLiteral("언제(트리거) → 어떤 조건이면 → 무엇을 할지(동작)를 정합니다. 규칙은 서버에서 실행되어 클라이언트가 꺼져 있어도 동작합니다."),
      QStringLiteral("권한 event.rule.manage 가 있어야 편집할 수 있고, 없으면 같은 화면이 읽기 전용(입력 잠김 · 저장 숨김)으로 열립니다. "
                     "저장에 실패하면 '저장 실패 · 다시 시도' 가 이 줄에 뜨고 편집 내용은 그대로 남습니다. 저장 Ctrl+S. 모든 변경은 감사 "
                     "로그에 남습니다. 서버: GET · POST · PUT · DELETE /api/v1/event-rules."),
      bar));
  status_ = symbol(QStringLiteral("S19-status"), bar);
  bar->addWidget(status_);
  switching_label_ = symbol(QStringLiteral("S19-switching"), bar, m::kTextSm, QFont::DemiBold);
  switching_label_->set(QStringLiteral("arrows-clockwise"), QStringLiteral("서버 전환 중 · 저장 잠김"), QStringLiteral("evt"));
  bar->addWidget(switching_label_);
  bar->addStretch();
  revert_ = ui::kit::ghostButton(QStringLiteral("되돌리기"), bar);
  revert_->setObjectName(QStringLiteral("S19-revert"));
  connect(revert_, &QPushButton::clicked, this, &RulesPage::revert);
  bar->addWidget(revert_);
  test_ = ui::kit::secondaryButton(QStringLiteral("시험 실행"), bar);
  test_->setObjectName(QStringLiteral("S19-05-run"));
  connect(test_, &QPushButton::clicked, this, &RulesPage::runTest);
  bar->addWidget(test_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), bar);
  save_->setObjectName(QStringLiteral("S19-save"));
  connect(save_, &QPushButton::clicked, this, &RulesPage::save);
  bar->addWidget(save_);
  return bar;
}

QWidget* RulesPage::buildBands() {
  auto* w = new QWidget(this);
  auto* col = new QVBoxLayout(w);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto band = [w](const QString& name) {
    auto* f = new QFrame(w);
    f->setObjectName(name);
    f->setAttribute(Qt::WA_StyledBackground);
    auto* row = new QHBoxLayout(f);
    row->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
    row->setSpacing(m::kSpaceMd);
    f->hide();
    return std::pair{f, row};
  };

  auto [fail, frow] = band(QStringLiteral("S19-failed"));
  fail_band_ = fail;
  fail_head_ = symbol(QStringLiteral("S19-failed-head"), fail, m::kTextBody, QFont::DemiBold);
  fail_head_->set(QStringLiteral("x-circle-fill"), QStringLiteral("저장 실패"), QStringLiteral("rect"));
  frow->addWidget(fail_head_);
  fail_text_ = label(QString(), fail, m::kTextSm);
  fail_text_->setObjectName(QStringLiteral("S19-failed-text"));
  frow->addWidget(fail_text_, 1);
  retry_ = ui::kit::primaryButton(QStringLiteral("다시 저장"), fail);
  retry_->setObjectName(QStringLiteral("S19-retry"));
  connect(retry_, &QPushButton::clicked, this, &RulesPage::save);
  frow->addWidget(retry_);
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail);
  discard->setObjectName(QStringLiteral("S19-discard"));
  connect(discard, &QPushButton::clicked, this, [this] {
    if (fail_save_) return revert();
    fail_reason_.clear();
    refreshState();
  });
  frow->addWidget(discard);
  col->addWidget(fail);

  auto [errs, erow] = band(QStringLiteral("S19-errors"));
  error_band_ = errs;
  auto* ehead = symbol(QStringLiteral("S19-errors-head"), errs, m::kTextBody, QFont::DemiBold);
  ehead->set(QStringLiteral("triangle-fill"), QStringLiteral("저장할 수 없습니다"), QStringLiteral("evt"));
  erow->addWidget(ehead, 0, Qt::AlignTop);
  error_text_ = label(QString(), errs, m::kTextSm);
  error_text_->setObjectName(QStringLiteral("S19-errors-text"));
  error_text_->setWordWrap(true);
  error_text_->setTextFormat(Qt::PlainText);  // 서버 400 글이 든다
  erow->addWidget(error_text_, 1);
  col->addWidget(errs);

  auto [toast, trow] = band(QStringLiteral("S19-toast"));
  toast_ = toast;
  toast->setAccessibleName(QStringLiteral("알림"));
  toast_text_ = symbol(QStringLiteral("S19-toast-text"), toast, m::kTextSm);
  trow->addWidget(toast_text_, 1);
  auto* close = smallGhost(QStringLiteral("x"), QStringLiteral("S19-toast-close"), QStringLiteral("알림 닫기"), toast);
  connect(close, &QPushButton::clicked, this, &RulesPage::closeToast);
  trow->addWidget(close);
  col->addWidget(toast);
  return w;
}

QWidget* RulesPage::buildList(QWidget* parent) {
  auto* panel = new QWidget(parent);
  panel->setObjectName(QStringLiteral("S19-01"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kListWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  auto* head = new QFrame(panel);
  head->setObjectName(QStringLiteral("S19-01-head"));
  auto* hcol = new QVBoxLayout(head);
  hcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  hcol->setSpacing(m::kSpaceSm);
  auto* hrow = new QHBoxLayout;
  hrow->setSpacing(m::kSpaceMd);
  hrow->addWidget(label(QStringLiteral("규칙"), head, m::kTextBody, QFont::DemiBold));
  count_ = muted(QString(), head);
  count_->setObjectName(QStringLiteral("S19-01-count"));
  hrow->addWidget(count_);
  hrow->addStretch(1);
  add_ = ui::kit::secondaryButton(QStringLiteral("+ 규칙"), head);
  add_->setObjectName(QStringLiteral("S19-01-add"));
  ui::kit::setButtonSmall(add_);
  connect(add_, &QPushButton::clicked, this, &RulesPage::addRule);
  hrow->addWidget(add_);
  hcol->addLayout(hrow);
  camera_chip_ = ui::kit::ghostButton(QString(), head);
  camera_chip_->setObjectName(QStringLiteral("S19-01-camera"));
  camera_chip_->setToolTip(QStringLiteral("카메라 거르기 풀기"));
  ui::kit::setButtonSmall(camera_chip_);
  camera_chip_->hide();
  connect(camera_chip_, &QPushButton::clicked, this, [this] { setCameraFilter({}); });
  hcol->addWidget(camera_chip_, 0, Qt::AlignLeft);
  col->addWidget(head);

  auto* scroll = new QScrollArea(panel);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  rows_ = new QWidget;
  rows_->setObjectName(QStringLiteral("S19-01-rows"));
  rows_box_ = new QVBoxLayout(rows_);
  rows_box_->setContentsMargins(0, 0, 0, 0);
  rows_box_->setSpacing(0);
  auto* rows_outer = new QWidget;
  auto* ocol = new QVBoxLayout(rows_outer);
  ocol->setContentsMargins(0, 0, 0, 0);
  ocol->setSpacing(0);
  ocol->addWidget(rows_);
  ocol->addStretch(1);
  scroll->setWidget(rows_outer);
  list_state_ = new ui::kit::ScreenState(scroll, panel);
  list_state_->setObjectName(QStringLiteral("S19-01-state"));
  connect(list_state_, &ui::kit::ScreenState::retryRequested, this, &RulesPage::reload);
  connect(list_state_, &ui::kit::ScreenState::actionRequested, this, &RulesPage::addRule);
  col->addWidget(list_state_, 1);
  return panel;
}

QWidget* RulesPage::buildEditor(QWidget* parent) {
  auto* outer = new QWidget(parent);
  auto* ocol = new QVBoxLayout(outer);
  ocol->setContentsMargins(0, 0, 0, 0);
  ocol->setSpacing(0);
  none_ = muted(QStringLiteral("왼쪽에서 규칙을 고르거나 [+ 규칙] 으로 새로 만듭니다."), outer, m::kTextBody);
  none_->setObjectName(QStringLiteral("S19-none"));
  none_->setAlignment(Qt::AlignCenter);
  ocol->addWidget(none_, 1);

  auto* scroll = new QScrollArea(outer);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  editor_ = scroll;
  editor_->setObjectName(QStringLiteral("S19-editor"));
  auto* body = new QWidget;
  body->setObjectName(QStringLiteral("S19-editor-body"));
  auto* col = new QVBoxLayout(body);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceLg + 2);

  auto* top = new QHBoxLayout;
  top->setSpacing(m::kSpaceMd + 2);
  name_ = new QLineEdit(body);
  name_->setObjectName(QStringLiteral("S19-name"));
  name_->setAccessibleName(QStringLiteral("규칙 이름"));
  name_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  name_->setFixedWidth(280);
  name_->setMaxLength(80);
  connect(name_, &QLineEdit::textEdited, this, [this](const QString& t) {
    draft_.name = t;
    edited();
  });
  top->addWidget(name_);
  on_ = ui::kit::secondaryButton(QString(), body);
  on_->setObjectName(QStringLiteral("S19-on"));
  on_->setCheckable(true);
  on_->setProperty("seg", true);
  on_->setAccessibleName(QStringLiteral("사용"));
  connect(on_, &QPushButton::clicked, this, [this](bool checked) {
    draft_.enabled = checked;
    on_->setText(checked ? QStringLiteral("사용") : QStringLiteral("꺼짐"));
    paintIcons();
    edited();
  });
  top->addWidget(on_);
  top->addWidget(muted(QStringLiteral("우선순위"), body));
  auto* seg = new QFrame(body);
  seg->setObjectName(QStringLiteral("S19-prio"));
  seg->setAccessibleName(QStringLiteral("우선순위"));
  auto* srow = new QHBoxLayout(seg);
  srow->setContentsMargins(2, 2, 2, 2);
  srow->setSpacing(2);
  for (int p : {kPriorityCritical, kPriorityHigh, kPriorityNormal}) {
    auto* b = new QPushButton(priorityWord(p), seg);
    b->setObjectName(QStringLiteral("S19-prio-%1").arg(priorityId(p)));
    b->setAccessibleName(priorityLabel(p).mid(2));
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    b->setIconSize(QSize(m::kIconXs - 2, m::kIconXs - 2));
    b->setProperty("priority", p);
    connect(b, &QPushButton::clicked, this, [this, p] {
      draft_.priority = p;
      for (QPushButton* x : prio_) x->setChecked(x->property("priority").toInt() == p);
      fillActions();  // 알람 동작 제목의 심각도
      edited();
    });
    prio_ << b;
    srow->addWidget(b);
  }
  top->addWidget(seg);
  top->addWidget(new ui::HelpButton(
      QStringLiteral("우선순위"), QStringLiteral("알람으로 올릴 때의 심각도입니다. 알람 콘솔의 정렬과 화면 전환 · 소리를 정합니다."),
      QStringLiteral("◆ 심각 = 알람 모니터 전환(없으면 주 창 팝업) · 소리 반복, ▲ 높음 = 타일 테두리 · 상단 배너, ● 보통 = 이벤트 "
                     "패널에만. 꺼진 규칙은 저장되어 있지만 실행되지 않습니다."),
      body));
  top->addStretch(1);
  col->addLayout(top);

  auto* flow = new QHBoxLayout;
  flow->setSpacing(m::kSpaceMd);
  auto arrow = [body] {
    auto* a = muted(QStringLiteral("→"), body, m::kTextBody);
    a->setFixedWidth(18);
    a->setAlignment(Qt::AlignCenter);
    return a;
  };
  // 캔버스 flex-basis 240 · 240 · 290 — 카드의 최소 폭은 0(글자는 말줄임)이라 늘림 비율이 곧 폭 비율이다
  QWidget* cards[] = {buildTriggerCard(body), buildConditionCard(body), buildActionCard(body)};
  const int stretch[] = {24, 24, 29};
  for (int i = 0; i < 3; ++i) {
    cards[i]->setMinimumWidth(0);
    cards[i]->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    if (i > 0) flow->addWidget(arrow());
    flow->addWidget(cards[i], stretch[i]);
  }
  col->addLayout(flow);
  col->addWidget(buildTestPanel(body));
  col->addWidget(buildStats(body));
  col->addStretch(1);
  scroll->setWidget(body);
  ocol->addWidget(scroll, 1);

  inputs_ = {name_, on_};
  for (QPushButton* b : prio_) inputs_ << b;
  inputs_ << scope_pick_ << scope_add_ << always_ << holidays_ << from_ << to_;
  for (const Picker* p : {&trigger_picker_, &extra_picker_, &action_picker_}) inputs_ << p->add << p->pick << p->ok;
  for (QPushButton* b : days_) inputs_ << b;
  return outer;
}

RulesPage::Picker RulesPage::makePicker(const QString& prefix, const QString& text, const QString& accessible, QWidget* parent,
                                        std::function<void(const QString&)> chosen) {
  Picker p;
  p.add = addButton(text, prefix + QStringLiteral("-add"), parent);
  p.add->setToolTip(accessible);
  p.box = new QWidget(parent);
  p.box->setObjectName(prefix + QStringLiteral("-picker"));
  auto* row = new QHBoxLayout(p.box);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceXs);
  p.pick = compactCombo(prefix + QStringLiteral("-pick"), accessible, p.box);
  row->addWidget(p.pick, 1);
  p.ok = addButton(QStringLiteral("더하기"), prefix + QStringLiteral("-confirm"), p.box);
  row->addWidget(p.ok);
  p.cancel = smallGhost(QStringLiteral("x"), prefix + QStringLiteral("-cancel"), QStringLiteral("고르기 닫기"), p.box);
  row->addWidget(p.cancel);
  p.box->hide();
  QPushButton* add = p.add;
  QWidget* box = p.box;
  QComboBox* pick = p.pick;
  connect(add, &QPushButton::clicked, this, [add, box, pick] {
    add->hide();
    box->show();
    pick->setFocus();
  });
  auto close = [add, box] {
    box->hide();
    add->show();
  };
  connect(p.cancel, &QPushButton::clicked, this, close);
  connect(p.ok, &QPushButton::clicked, this, [pick, close, chosen] {
    const QString key = pick->currentData().toString();
    close();
    if (!key.isEmpty()) chosen(key);
  });
  return p;
}

void RulesPage::closePicker(Picker& p) {
  p.box->hide();
  p.add->setVisible(p.pick->count() > 0);  // 더할 것이 없으면 [+ …] 도 숨긴다
}

QWidget* RulesPage::buildTriggerCard(QWidget* parent) {
  QVBoxLayout* body = nullptr;
  QFrame* f = card(QStringLiteral("S19-02"), QStringLiteral("트리거"), QStringLiteral("하나라도"), QStringLiteral("S19-02 트리거"),
                   QStringLiteral("이 중 하나라도 일어나면 규칙이 검사를 시작합니다."),
                   QStringLiteral("카메라 트리거는 ONVIF 이벤트 토픽으로 받고, 서버 트리거(카메라 끊김 · 녹화 실패 · 디스크 · 로그인 실패 · "
                                  "웹훅 수신 · 사용자 버튼)는 서버가 직접 만듭니다. 라인 통과 · IO 입력 줄을 누르면 방향 · 입력 번호를 고칩니다."),
                   parent, &body);
  auto* list = new QWidget(f);
  triggers_box_ = new QVBoxLayout(list);
  triggers_box_->setContentsMargins(0, 0, 0, 0);
  triggers_box_->setSpacing(m::kSpaceSm);
  body->addWidget(list);
  trigger_picker_ = makePicker(QStringLiteral("S19-02"), QStringLiteral("+ 트리거"), QStringLiteral("더할 트리거"), f, [this](const QString& type) {
    if (draft_.triggers.contains(type)) return;
    draft_.triggers << type;
    fillTriggers();
    edited();
  });
  body->addWidget(trigger_picker_.add, 0, Qt::AlignLeft);
  body->addWidget(trigger_picker_.box);
  body->addStretch(1);
  return f;
}

QWidget* RulesPage::buildConditionCard(QWidget* parent) {
  QVBoxLayout* body = nullptr;
  QFrame* f = card(QStringLiteral("S19-03"), QStringLiteral("조건"), QStringLiteral("모두"), QStringLiteral("S19-03 조건"),
                   QStringLiteral("트리거가 일어났을 때 이 조건을 모두 만족해야 동작합니다."),
                   QStringLiteral("카메라 범위는 지역 트리 단위(하위 포함) · 그룹 · 카메라로 고릅니다. 시간은 요일과 시각 구간이며, 22:00 ~ 06:00 "
                                  "처럼 자정을 넘으면 시작한 요일 기준입니다. 객체 분류는 카메라 분석(Profile M)이 보낸 값입니다. 억제 = 같은 "
                                  "카메라에서 정한 시간 안에 반복되면 알람 하나로 묶음(×N). 무장 상태는 관제석에서 켜는 모드(예: 야간 경계)입니다."),
                   parent, &body);
  body->setSpacing(m::kSpaceSm + 1);
  // 캔버스와 같은 두 열: 이름(44) · 값. 줄을 누르면 값 아래에 고치는 입력이 펼쳐진다(edit 칸).
  auto row = [this, f, body](const QString& key, const QString& name, QWidget** edit) {
    auto* r = new ClickRow(f);
    r->setObjectName(QStringLiteral("S19-03-row-%1").arg(key));
    r->setProperty("condRow", key);
    r->setCursor(Qt::PointingHandCursor);
    r->setToolTip(QStringLiteral("눌러서 %1 고치기").arg(name));
    r->activated = [this, key] {
      if (cond_open_.contains(key)) cond_open_.remove(key);
      else cond_open_.insert(key);
      applyCondOpen();
    };
    auto* line = new QHBoxLayout(r);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(m::kSpaceLg);
    auto* k = muted(name, r, m::kTextSm);
    k->setObjectName(QStringLiteral("S19-03-k-%1").arg(key));
    k->setFixedWidth(kCondKeyWidth);
    line->addWidget(k, 0, Qt::AlignTop);
    auto* v = new QVBoxLayout;
    v->setSpacing(m::kSpaceXs);
    line->addLayout(v, 1);
    *edit = new QWidget(r);
    (*edit)->setObjectName(QStringLiteral("S19-03-edit-%1").arg(key));
    auto* ev = new QVBoxLayout(*edit);
    ev->setContentsMargins(0, m::kSpace2xs, 0, m::kSpaceXs);
    ev->setSpacing(m::kSpaceXs);
    (*edit)->hide();
    body->addWidget(r);
    return v;
  };

  QWidget* cam_edit = nullptr;
  QVBoxLayout* cam = row(QStringLiteral("camera"), QStringLiteral("카메라"), &cam_edit);
  scope_text_ = label(QString(), f, m::kTextSm);
  scope_text_->setObjectName(QStringLiteral("S19-03-scope-text"));
  scope_text_->setWordWrap(true);
  cam->addWidget(scope_text_);
  cam->addWidget(cam_edit);
  cam = static_cast<QVBoxLayout*>(cam_edit->layout());
  auto* scope_list = new QWidget(f);
  scope_box_ = new QVBoxLayout(scope_list);
  scope_box_->setContentsMargins(0, 0, 0, 0);
  scope_box_->setSpacing(m::kSpace2xs);
  cam->addWidget(scope_list);
  auto* add = new QHBoxLayout;
  add->setSpacing(m::kSpaceXs);
  scope_pick_ = compactCombo(QStringLiteral("S19-03-scope-pick"), QStringLiteral("더할 카메라 범위"), f);
  add->addWidget(scope_pick_, 1);
  scope_add_ = addButton(QStringLiteral("+ 범위"), QStringLiteral("S19-03-scope-add"), f);
  connect(scope_add_, &QPushButton::clicked, this, [this] {
    const QString key = scope_pick_->currentData().toString();
    const int colon = key.indexOf(QLatin1Char(':'));
    if (colon < 0) return;
    const QString kind = key.left(colon), id = key.mid(colon + 1);
    Scope& s = draft_.scope;
    if (kind == QLatin1String("all")) {
      s = Scope{};
    } else {
      if (s.all) s = Scope{false, {}, {}, {}};
      QStringList& list = kind == QLatin1String("region") ? s.regions : kind == QLatin1String("group") ? s.groups : s.cameras;
      if (!list.contains(id)) list << id;
    }
    fillScope();
    edited();
  });
  add->addWidget(scope_add_);
  cam->addLayout(add);

  QWidget* when_edit = nullptr;
  QVBoxLayout* when = row(QStringLiteral("schedule"), QStringLiteral("시간"), &when_edit);
  schedule_text_ = label(QString(), f, m::kTextSm);
  schedule_text_->setObjectName(QStringLiteral("S19-03-schedule-text"));
  schedule_text_->setWordWrap(true);
  when->addWidget(schedule_text_);
  when->addWidget(when_edit);
  when = static_cast<QVBoxLayout*>(when_edit->layout());
  auto* trow0 = new QHBoxLayout;
  always_ = new QCheckBox(QStringLiteral("항상"), f);
  always_->setObjectName(QStringLiteral("S19-03-always"));
  connect(always_, &QCheckBox::toggled, this, [this](bool on) {
    if (filling_) return;
    draft_.schedule.always = on;
    fillSchedule();
    edited();
  });
  trow0->addWidget(always_);
  trow0->addStretch(1);
  when->addLayout(trow0);
  schedule_edit_ = new QWidget(f);
  auto* ecol = new QVBoxLayout(schedule_edit_);
  ecol->setContentsMargins(0, 0, 0, 0);
  ecol->setSpacing(m::kSpaceXs);
  auto* drow = new QHBoxLayout;
  drow->setSpacing(m::kSpace2xs);
  static const char* names[] = {"월", "화", "수", "목", "금", "토", "일"};
  for (int d = 1; d <= 7; ++d) {
    auto* b = ui::kit::ghostButton(QString::fromUtf8(names[d - 1]), schedule_edit_);
    b->setObjectName(QStringLiteral("S19-03-day-%1").arg(d));
    b->setCheckable(true);
    b->setProperty("seg", true);
    b->setProperty("day", true);
    b->setFixedSize(m::kControlSmall, m::kControlSmall);
    connect(b, &QPushButton::toggled, this, [this, d](bool on) {
      if (filling_) return;
      if (on) draft_.schedule.days.insert(d);
      else draft_.schedule.days.remove(d);
      schedule_text_->setText(scheduleText(draft_.schedule));
      edited();
    });
    days_ << b;
    drow->addWidget(b);
  }
  drow->addStretch(1);
  ecol->addLayout(drow);
  auto* trow = new QHBoxLayout;
  trow->setSpacing(m::kSpaceXs);
  from_ = new QTimeEdit(schedule_edit_);
  from_->setObjectName(QStringLiteral("S19-03-from"));
  from_->setAccessibleName(QStringLiteral("시작 시각"));
  from_->setDisplayFormat(QStringLiteral("HH:mm"));
  to_ = new QTimeEdit(schedule_edit_);
  to_->setObjectName(QStringLiteral("S19-03-to"));
  to_->setAccessibleName(QStringLiteral("끝 시각"));
  to_->setDisplayFormat(QStringLiteral("HH:mm"));
  for (QTimeEdit* t : {from_, to_})
    connect(t, &QTimeEdit::timeChanged, this, [this] {
      if (filling_) return;
      draft_.schedule.from_min = from_->time().hour() * 60 + from_->time().minute();
      draft_.schedule.to_min = to_->time().hour() * 60 + to_->time().minute();
      schedule_text_->setText(scheduleText(draft_.schedule));
      edited();
    });
  trow->addWidget(from_);
  trow->addWidget(muted(QStringLiteral("~"), schedule_edit_));
  trow->addWidget(to_);
  trow->addStretch(1);
  ecol->addLayout(trow);
  holidays_ = new QCheckBox(QStringLiteral("공휴일 종일"), schedule_edit_);
  holidays_->setObjectName(QStringLiteral("S19-03-holidays"));
  holidays_->setToolTip(QStringLiteral("공휴일에는 시각과 관계없이 종일 검사합니다(공휴일 달력은 서버 설정)"));
  connect(holidays_, &QCheckBox::toggled, this, [this](bool on) {
    if (filling_) return;
    draft_.schedule.holidays = on;
    schedule_text_->setText(scheduleText(draft_.schedule));
    edited();
  });
  ecol->addWidget(holidays_);
  when->addWidget(schedule_edit_);

  // 객체 · 지속 · 억제 · 무장 — 있는 것만 줄로 보이고 [+ 조건] 으로 더한다
  auto* extras = new QWidget(f);
  extras_box_ = new QVBoxLayout(extras);
  extras_box_->setContentsMargins(0, 0, 0, 0);
  extras_box_->setSpacing(m::kSpaceSm + 1);
  body->addWidget(extras);
  // 객체 · 지속 · 억제 · 무장을 모두 쓰면 [+ 조건] 은 숨는다(캔버스 조건 칸에는 더하기가 없다)
  extra_picker_ = makePicker(QStringLiteral("S19-03-extra"), QStringLiteral("+ 조건"), QStringLiteral("더할 조건"), f, [this](const QString& key) {
    addExtra(draft_, key);
    cond_open_.insert(key);  // 새로 더한 조건은 값 입력을 펼쳐 둔다
    fillExtras();
    edited();
  });
  body->addWidget(extra_picker_.add, 0, Qt::AlignLeft);
  body->addWidget(extra_picker_.box);
  body->addStretch(1);
  return f;
}

QWidget* RulesPage::buildActionCard(QWidget* parent) {
  QVBoxLayout* body = nullptr;
  QFrame* f = card(QStringLiteral("S19-04"), QStringLiteral("동작"), QStringLiteral("순서대로"), QStringLiteral("S19-04 동작"),
                   QStringLiteral("조건을 만족하면 위에서부터 차례로 실행합니다."),
                   QStringLiteral("알람 콘솔(S16) · 이벤트 녹화 · PTZ 프리셋 · 릴레이 출력 · 화면 레이아웃 · 웹훅 · 메일/SMS. 화면 전환은 관제석의 "
                                  "알람 모니터로, 없으면 주 창 팝업으로 갑니다. 하나가 실패해도 나머지는 계속 실행하고, 실패는 상태 화면(S18)과 "
                                  "감사 로그에 남습니다. 줄을 누르면 값(카메라 · 프리셋 · 주소 …)을 고칩니다."),
                   parent, &body);
  auto* list = new QWidget(f);
  actions_box_ = new QVBoxLayout(list);
  actions_box_->setContentsMargins(0, 0, 0, 0);
  actions_box_->setSpacing(m::kSpaceXs + 1);
  body->addWidget(list);
  action_picker_ = makePicker(QStringLiteral("S19-04"), QStringLiteral("+ 동작"), QStringLiteral("더할 동작"), f, [this](const QString& type) {
    draft_.actions << defaultAction(type);
    if (actionHasParams(type)) expanded_.insert(static_cast<int>(draft_.actions.size()) - 1);  // 새 동작은 값 입력을 펼쳐 둔다
    fillActions();
    edited();
  });
  for (const QString& t : actionTypes()) action_picker_.pick->addItem(actionLabel(t), t);
  dimUnsupported(action_picker_.pick, ruleActionSupported);
  body->addWidget(action_picker_.add, 0, Qt::AlignLeft);
  body->addWidget(action_picker_.box);
  body->addStretch(1);
  return f;
}

QWidget* RulesPage::buildTestPanel(QWidget* parent) {
  test_panel_ = new QFrame(parent);
  test_panel_->setObjectName(QStringLiteral("S19-05"));
  auto* col = new QVBoxLayout(test_panel_);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* head = new QFrame(test_panel_);
  head->setProperty("cardHead", true);
  auto* hrow = new QHBoxLayout(head);
  hrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  hrow->setSpacing(m::kSpaceMd);
  hrow->addWidget(label(QStringLiteral("시험 실행"), head, m::kTextBody, QFont::DemiBold));
  auto* seg = new QFrame(head);
  seg->setObjectName(QStringLiteral("S19-05-mode"));
  seg->setAccessibleName(QStringLiteral("시험 방식"));
  auto* srow = new QHBoxLayout(seg);
  srow->setContentsMargins(2, 2, 2, 2);
  srow->setSpacing(2);
  mode_mock_ = new QPushButton(QStringLiteral("모의"), seg);
  mode_mock_->setObjectName(QStringLiteral("S19-05-mock"));
  mode_real_ = new QPushButton(QStringLiteral("실제 출력 포함"), seg);
  mode_real_->setObjectName(QStringLiteral("S19-05-real"));
  for (QPushButton* b : {mode_mock_, mode_real_}) {
    b->setCheckable(true);
    b->setFixedHeight(m::kControlSmall);
    srow->addWidget(b);
  }
  connect(mode_mock_, &QPushButton::clicked, this, &RulesPage::modeMock);
  connect(mode_real_, &QPushButton::clicked, this, &RulesPage::modeReal);
  hrow->addWidget(seg);
  hrow->addStretch(1);
  hrow->addWidget(new ui::HelpButton(
      QStringLiteral("S19-05 시험 실행"),
      QStringLiteral("가상 이벤트를 넣어 조건을 하나씩 검사하고, 동작은 보내지 않고 결과만 보여 줍니다."),
      QStringLiteral("모의 = 알람 · 릴레이 · 웹훅 · 메일을 실제로 보내지 않음. 실제 출력 포함 = 경광등 · 웹훅 · 메일이 실제로 나가므로 실행할 "
                     "때마다 한 번 더 확인합니다. 서버의 최근 이벤트 중 이 규칙의 트리거 · 카메라 범위에 맞는 가장 최근 것을 쓰고, 없으면 "
                     "가상 이벤트를 만듭니다. 무장 상태처럼 지금 값을 모르는 조건은 시험에서만 통과로 보고 ▲ 로 표시합니다. 저장하지 "
                     "않은 편집본으로도 시험합니다. 시험 결과는 감사 로그에 '시험' 으로 남습니다."),
      head));
  auto* close = smallGhost(QStringLiteral("x"), QStringLiteral("S19-05-close"), QStringLiteral("시험 결과 닫기"), head);
  connect(close, &QPushButton::clicked, this, &RulesPage::closeTest);
  hrow->addWidget(close);
  col->addWidget(head);

  // 실제 출력 확인 줄(위험 동작 2차 확인)
  auto* ask_wrap = new QWidget(test_panel_);
  auto* awrap = new QVBoxLayout(ask_wrap);
  awrap->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, 0);
  real_band_ = new QFrame(ask_wrap);
  real_band_->setObjectName(QStringLiteral("S19-05-realAsk"));
  auto* arow = new QHBoxLayout(real_band_);
  arow->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
  arow->setSpacing(m::kSpaceMd);
  auto* warn = symbol(QStringLiteral("S19-05-realAsk-text"), real_band_, m::kTextBody, QFont::DemiBold);
  warn->set(QStringLiteral("triangle-fill"), QStringLiteral("경광등 · 웹훅 · 메일이 실제로 나갑니다"), QStringLiteral("evt"));
  arow->addWidget(warn);
  arow->addStretch(1);
  real_go_ = ui::kit::primaryButton(QStringLiteral("실제로 실행"), real_band_);
  real_go_->setObjectName(QStringLiteral("S19-05-realGo"));
  connect(real_go_, &QPushButton::clicked, this, &RulesPage::realGo);
  arow->addWidget(real_go_);
  auto* cancel = ui::kit::ghostButton(QStringLiteral("취소"), real_band_);
  cancel->setObjectName(QStringLiteral("S19-05-realCancel"));
  connect(cancel, &QPushButton::clicked, this, &RulesPage::modeMock);
  arow->addWidget(cancel);
  awrap->addWidget(real_band_);
  col->addWidget(ask_wrap);
  real_band_->setProperty("wrap", QVariant::fromValue<QObject*>(ask_wrap));  // 바깥 여백 칸도 함께 보이고 숨는다

  test_running_ = symbol(QStringLiteral("S19-05-running"), test_panel_, m::kTextBody);
  test_running_->set(QStringLiteral("circle-notch"), QStringLiteral("실행 중…"), QStringLiteral("ac"));
  test_running_->setTextTone(QStringLiteral("tx"));
  test_running_->setContentsMargins(m::kSpaceLg, m::kSpaceLg + 2, m::kSpaceLg, m::kSpaceLg + 2);
  col->addWidget(test_running_);
  test_result_ = new QWidget(test_panel_);
  auto* rcol = new QVBoxLayout(test_result_);
  rcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceLg);
  rcol->setSpacing(m::kSpaceMd);
  auto* erow = new QHBoxLayout;
  erow->setSpacing(m::kSpaceMd);
  test_source_ = muted(QStringLiteral("가상 이벤트"), test_result_);
  test_source_->setObjectName(QStringLiteral("S19-05-source"));
  erow->addWidget(test_source_);
  test_event_ = label(QString(), test_result_, m::kTextSm);
  test_event_->setObjectName(QStringLiteral("S19-05-event"));
  test_event_->setProperty("role", QStringLiteral("mono"));
  erow->addWidget(test_event_);
  test_verdict_ = symbol(QStringLiteral("S19-05-verdict"), test_result_, m::kTextSm, QFont::DemiBold);
  erow->addWidget(test_verdict_);
  erow->addStretch(1);
  rcol->addLayout(erow);
  test_note_ = muted(QString(), test_result_);
  test_note_->setObjectName(QStringLiteral("S19-05-note"));
  test_note_->setWordWrap(true);
  test_note_->hide();
  rcol->addWidget(test_note_);
  auto* lists = new QHBoxLayout;
  lists->setSpacing(m::kSpaceLg);
  auto* steps = new QWidget(test_result_);
  test_steps_ = new QVBoxLayout(steps);
  test_steps_->setContentsMargins(0, 0, 0, 0);
  test_steps_->setSpacing(m::kSpaceXs - 1);
  auto* acts = new QWidget(test_result_);
  test_acts_ = new QVBoxLayout(acts);
  test_acts_->setContentsMargins(0, 0, 0, 0);
  test_acts_->setSpacing(m::kSpaceXs - 1);
  lists->addWidget(steps, 1, Qt::AlignTop);
  lists->addWidget(acts, 1, Qt::AlignTop);
  rcol->addLayout(lists);
  col->addWidget(test_result_);
  test_panel_->hide();
  return test_panel_;
}

QWidget* RulesPage::buildStats(QWidget* parent) {
  auto* foot = new QFrame(parent);
  foot->setObjectName(QStringLiteral("S19-06"));
  auto* frow = new QHBoxLayout(foot);
  frow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  frow->setSpacing(m::kSpaceMd + 2);
  frow->addWidget(label(QStringLiteral("최근 7일"), foot, m::kTextSm, QFont::DemiBold));
  stat_values_ = new QWidget(foot);
  auto* vrow = new QHBoxLayout(stat_values_);
  vrow->setContentsMargins(0, 0, 0, 0);
  vrow->setSpacing(m::kSpaceMd + 2);
  auto num = [this](const QString& name, const QString& title, QHBoxLayout* row) {
    auto* pair = new QHBoxLayout;
    pair->setSpacing(m::kSpaceXs);
    pair->addWidget(label(title, stat_values_, m::kTextSm));
    auto* n = label(QString(), stat_values_, m::kTextSm, QFont::DemiBold);
    n->setObjectName(name);
    n->setProperty("role", QStringLiteral("num"));
    pair->addWidget(n);
    row->addLayout(pair);
    return n;
  };
  stat_fired_ = num(QStringLiteral("S19-06-fired"), QStringLiteral("발동"), vrow);
  stat_alarms_ = num(QStringLiteral("S19-06-alarms"), QStringLiteral("알람"), vrow);
  stat_false_ = symbol(QStringLiteral("S19-06-false"), stat_values_, m::kTextSm);
  vrow->addWidget(stat_false_);
  frow->addWidget(stat_values_);
  stats_note_ = muted(QString(), foot);
  stats_note_->setObjectName(QStringLiteral("S19-06-note"));
  frow->addWidget(stats_note_);
  compare_ = new QPushButton(QStringLiteral("전후 비교"), foot);
  compare_->setObjectName(QStringLiteral("S19-06-compare"));
  compare_->setCursor(Qt::PointingHandCursor);
  compare_->setFont(ui::uiFont(m::kTextSm));
  compare_->setToolTip(QStringLiteral("조건을 바꾸기 전후 같은 기간의 이벤트를 이벤트 검색(S6)으로 엽니다"));
  connect(compare_, &QPushButton::clicked, this, [this] {
    if (!has_draft_) return;
    const qint64 t = now();
    QStringList cams = QStringList(camerasIn(draft_.scope, dir_).values());
    cams.sort();
    emit intentRequested(QStringLiteral("events.search"),
                         {{QStringLiteral("cameras"), cams},
                          {QStringLiteral("from_us"), t - 2 * kStatsWindowUs},
                          {QStringLiteral("to_us"), t},
                          {QStringLiteral("type"), draft_.triggers.isEmpty() ? QString() : draft_.triggers.front()}});
  });
  frow->addWidget(compare_);
  frow->addWidget(new ui::HelpButton(
      QStringLiteral("S19-06 실행 통계 · 삭제"),
      QStringLiteral("발동 = 트리거가 조건까지 통과한 횟수, 알람 = 억제로 묶은 뒤 콘솔에 올라간 건수입니다."),
      QStringLiteral("오경보율 = 알람 콘솔에서 오경보로 닫은 비율. 30% 를 넘으면 ▲ 로 표시합니다. [전후 비교]는 조건을 바꾸기 전후 같은 "
                     "기간의 이벤트를 이벤트 검색(S6)으로 엽니다. 삭제하면 지난 이벤트 · 알람 기록은 남고 규칙만 사라집니다 — 잠시 "
                     "멈추려면 삭제 대신 끄기를 쓰세요."),
      foot));
  frow->addStretch(1);
  delete_ = ui::kit::ghostButton(QStringLiteral("규칙 삭제"), foot);
  delete_->setObjectName(QStringLiteral("S19-06-delete"));
  connect(delete_, &QPushButton::clicked, this, [this] { askDelete(); });
  frow->addWidget(delete_);
  return foot;
}

// ---------------------------------------------------------------- 불러오기

qint64 RulesPage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

void RulesPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!loaded_) reload();
}

void RulesPage::reload() {
  if (!deps_.rest || saving_) return;
  loaded_ = true;
  const int gen = ++generation_;
  state_->showLoading();
  list_state_->showLoading();
  outstanding_ = 5;
  QPointer<RulesPage> self(this);
  auto done = [self, gen] {
    if (self && gen == self->generation_ && --self->outstanding_ == 0) self->applyLoaded();
  };
  deps_.rest->get(kRules, [self, gen, done](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->list_result_ = std::move(r);
    done();
  });
  // 카메라 범위 · 동작의 카메라 이름 — 못 받으면 그 부분만 비고(id 로 보임) 화면은 연다
  const std::pair<const char*, json RulesPage::*> parts[] = {
      {"/api/v1/regions", &RulesPage::regions_}, {"/api/v1/groups", &RulesPage::groups_}, {"/api/v1/cameras", &RulesPage::cameras_}};
  for (const auto& [path, member] : parts) {
    deps_.rest->get(QString::fromLatin1(path), [self, gen, done, member](net::ApiResult r) {
      if (!self || gen != self->generation_) return;
      (*self).*member = r.ok && r.body.is_array() ? r.body : json::array();
      done();
    });
  }
  // 최근 7일 통계 — 알람 행(rule_id · count · state)에서 센다. 못 받으면 통계 줄만 '통계 없음'
  const qint64 to = now(), from = to - kStatsWindowUs;
  deps_.rest->get(QStringLiteral("/api/v1/alarms?from=%1&to=%2").arg(from).arg(to), [self, gen, done, from](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->stats_ok_ = r.ok;
    self->stats_ = r.ok ? statsFromAlarms(r.body, from) : QHash<QString, RuleStats>();
    self->stats_reason_ = r.ok ? QString()
                          : ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending ? QStringLiteral("통계 서버 준비 중 · GET /api/v1/alarms")
                          : r.error.http_status == 403                                   ? QStringLiteral("통계 권한 없음 · EVENT 필요")
                                                                                         : QStringLiteral("통계를 받지 못함");
    done();
  });
}

void RulesPage::applyLoaded() {
  dir_ = Directory::fromJson(regions_, groups_, cameras_);
  const ui::kit::Probe probe = ui::kit::classifyProbe(list_result_);
  if (probe == ui::kit::Probe::NoPermission || probe == ui::kit::Probe::Error) {
    ui::kit::applyProbe(state_, probe, list_result_, kEndpoints, kManage);
    return refreshState();
  }
  state_->showReady();
  server_pending_ = probe == ui::kit::Probe::ServerPending;
  rules_ = server_pending_ ? QList<Rule>() : rulesFromJson(list_result_.body);

  // 다른 곳에서 지워진 규칙의 편집본은 버린다(새 규칙 초안은 남김)
  for (const QString& id : stash_.keys())
    if (!id.isEmpty() && std::none_of(rules_.begin(), rules_.end(), [&id](const Rule& r) { return r.id == id; })) stash_.remove(id);
  // 편집 중인 초안은 그대로 둔다(서버 전환 뒤 다시 받아도 변경을 잃지 않게)
  if (has_draft_ && dirty()) {
    rebuildList();
    fillEditor();
    return refreshState();
  }
  auto exists = [this](const QString& id) {
    return std::any_of(rules_.begin(), rules_.end(), [&id](const Rule& r) { return r.id == id; });
  };
  QString pick = !want_.isEmpty() && exists(want_) ? want_ : has_draft_ && exists(draft_.id) ? draft_.id : QString();
  want_.clear();
  if (pick.isEmpty()) {
    const QList<Rule> visible = visibleRules();
    if (!visible.isEmpty()) pick = visible.front().id;
  }
  has_draft_ = false;
  if (!pick.isEmpty()) return selectRule(pick);
  rebuildList();
  fillEditor();
  refreshState();
}

QList<Rule> RulesPage::visibleRules() const {
  QList<Rule> out;
  for (const Rule& r : rules_)
    if (camera_.isEmpty() || scopeIncludes(r.scope, dir_, camera_)) out << r;
  return out;
}

bool RulesPage::dirty() const { return has_draft_ && (draft_.id.isEmpty() || !(draft_ == base_)); }

bool RulesPage::readOnly() const { return deps_.session && !deps_.session->hasGlobalPermission(kManage); }

void RulesPage::openRule(const QString& id) {
  want_ = id;
  if (state_->state() != ui::kit::ScreenState::State::Ready) return;
  if (std::any_of(rules_.begin(), rules_.end(), [&id](const Rule& r) { return r.id == id; })) {
    want_.clear();
    selectRule(id);
  }
}

void RulesPage::setCameraFilter(const QString& camera) {
  camera_ = camera;
  camera_chip_->setText(QStringLiteral("카메라: %1 ✕").arg(dir_.cameraName(camera)));
  camera_chip_->setVisible(!camera.isEmpty());
  rebuildList();
  // 고른 규칙이 걸러졌으면 보이는 첫 규칙으로(편집본은 그 규칙에 남는다)
  if (has_draft_ && !draft_.id.isEmpty() && !camera.isEmpty() && !scopeIncludes(draft_.scope, dir_, camera)) {
    const QList<Rule> visible = visibleRules();
    if (!visible.isEmpty()) selectRule(visible.front().id);
  }
}

// 지금 편집본을 그 규칙 몫으로 넣어 둔다(바뀐 것이 없으면 뺀다)
void RulesPage::stashCurrent() {
  if (!has_draft_) return;
  if (dirty()) stash_.insert(draft_.id, draft_);
  else stash_.remove(draft_.id);
}

// 캔버스 r.pick — 언제나 그 규칙으로 바뀌고 시험 결과 · 실제 출력 확인 줄을 닫는다.
// 저장하지 않은 편집본은 규칙마다 남아(목록 ●) 다시 고르면 이어서 고친다. 빈 id = 저장 안 한 새 규칙.
void RulesPage::selectRule(const QString& id) {
  if (saving_) return;
  if (has_draft_ && id == draft_.id) return setDraft(base_, draft_, true);
  stashCurrent();
  if (id.isEmpty()) {
    if (!stash_.contains(QString())) return;
    const Rule r = stash_.take(QString());
    return setDraft(r, r, true);
  }
  for (const Rule& r : rules_)
    if (r.id == id) {
      const Rule d = stash_.contains(id) ? stash_.take(id) : r;
      return setDraft(r, d, true);
    }
}

void RulesPage::addRule() {
  if (readOnly() || saving_) return;
  if (has_draft_ && draft_.id.isEmpty()) return;          // 이미 새 규칙을 고치는 중
  if (stash_.contains(QString())) return selectRule({});  // 넣어 둔 새 규칙 초안으로
  stashCurrent();
  Rule r = newRule();
  // 거르는 카메라가 있으면 그 카메라로 시작한다(rules.open {camera} 로 연 경우)
  if (!camera_.isEmpty()) r.scope = Scope{false, {}, {}, {camera_}};
  setDraft(r, true);
  name_->setFocus();
  name_->selectAll();
}

void RulesPage::setDraft(const Rule& base, const Rule& draft, bool fresh) {
  const bool same = has_draft_ && !draft.id.isEmpty() && draft.id == draft_.id;
  base_ = base;
  draft_ = draft;
  has_draft_ = true;
  if (fresh) {
    issues_.clear();
    fail_reason_.clear();
    if (!same) {
      expanded_.clear();
      cond_open_.clear();
      trig_open_.clear();
      if (draft.id.isEmpty()) cond_open_ = {QStringLiteral("camera"), QStringLiteral("schedule")};  // 새 규칙은 범위 · 시간을 펼쳐 둔다
      just_saved_ = false;
    }
    test_panel_->hide();
    real_ask_ = false;
    ++test_gen_;
    refreshTest();
  }
  fillEditor();
  rebuildList();
  refreshState();
}

void RulesPage::revert() {
  if (saving_ || !has_draft_) return;
  issues_.clear();
  fail_reason_.clear();
  if (draft_.id.isEmpty()) {
    has_draft_ = false;
    test_panel_->hide();
    const QList<Rule> visible = visibleRules();
    if (!visible.isEmpty()) return selectRule(visible.front().id);
    rebuildList();
    fillEditor();
    return refreshState();
  }
  draft_ = base_;
  fillEditor();
  rebuildList();
  refreshState();
}

// ---------------------------------------------------------------- 그리기

void RulesPage::paintIcons() {
  const auto& t = ui::ThemeManager::instance();
  if (on_) on_->setIcon(ui::colorIcon(draft_.enabled ? QStringLiteral("record-fill") : QStringLiteral("circle"),
                                      t.color(draft_.enabled ? u"okt" : u"tx4")));
  for (QPushButton* b : prio_) {
    const int p = b->property("priority").toInt();
    b->setIcon(ui::colorIcon(priorityIcon(p), t.color(priorityTone(p))));
  }
}

void RulesPage::rebuildList() {
  clearBox(rows_box_);
  const QList<Rule> visible = visibleRules();
  QList<Rule> shown;
  // 저장 안 한 새 규칙은 맨 위에(고르는 중이거나 넣어 둔 것)
  if (has_draft_ && draft_.id.isEmpty()) shown << draft_;
  else if (stash_.contains(QString())) shown << stash_.value(QString());
  // 목록의 이름 · 사용 · 요약은 편집본을 따른다(넣어 둔 편집본 포함) — 캔버스 patchRule 이 목록 행을 바로 바꾸듯
  for (const Rule& r : visible) shown << (has_draft_ && r.id == draft_.id ? draft_ : stash_.value(r.id, r));
  int index = 0;  // 저장된 규칙 행의 번호(새 규칙 행은 "new")
  for (const Rule& r : shown) {
    const bool fresh = r.id.isEmpty();
    const bool current = has_draft_ && r.id == draft_.id;
    const bool unsaved = fresh || (current ? dirty() : stash_.contains(r.id));
    const QString tag = fresh ? QStringLiteral("new") : QString::number(index++);
    auto* row = new ClickRow(rows_);
    row->setObjectName(QStringLiteral("S19-01-row-%1").arg(tag));
    row->setProperty("ruleRow", true);
    row->setProperty("ruleId", r.id);
    row->setProperty("ruleEnabled", r.enabled);
    row->setProperty("priority", priorityId(r.priority));
    row->setProperty("selected", current);
    row->setProperty("unsaved", unsaved);
    row->setAccessibleName(r.name);
    row->setCursor(Qt::PointingHandCursor);
    const QString id = r.id;
    row->activated = [this, id] { selectRule(id); };
    auto* rcol = new QVBoxLayout(row);
    rcol->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 1, m::kSpaceLg, m::kSpaceMd + 1);
    rcol->setSpacing(m::kSpaceXs - 1);
    auto* top = new QHBoxLayout;
    top->setSpacing(m::kSpaceSm);
    auto* sym = symbol(QStringLiteral("S19-01-prio-%1").arg(tag), row, m::kTextXs);
    sym->set(priorityIcon(r.priority), QString(), priorityTone(r.priority));
    sym->setIconSize(m::kIconXs - 1);
    sym->setToolTip(priorityLabel(r.priority));
    sym->setAccessibleName(priorityLabel(r.priority).mid(2));
    top->addWidget(sym);
    auto* name = label(r.name, row, m::kTextSm + 1, QFont::DemiBold);
    name->setObjectName(QStringLiteral("S19-01-name-%1").arg(tag));
    name->setProperty("ruleName", r.enabled ? QStringLiteral("on") : QStringLiteral("off"));
    top->addWidget(name, 1);
    if (unsaved) {
      // 저장 안 한 편집본이 있는 규칙 — ● 아이콘(evt) · 툴팁
      auto* mark = symbol(QStringLiteral("S19-01-unsaved-%1").arg(tag), row, m::kTextXs);
      mark->set(QStringLiteral("record-fill"), QString(), QStringLiteral("evt"));
      mark->setIconSize(m::kIconXs - 4);
      mark->setToolTip(QStringLiteral("저장 안 됨"));
      mark->setAccessibleName(QStringLiteral("저장 안 됨"));
      top->addWidget(mark);
    }
    auto* on = symbol(QStringLiteral("S19-01-on-%1").arg(tag), row, m::kTextXs);
    on->set(r.enabled ? QStringLiteral("record-fill") : QStringLiteral("circle"), r.enabled ? QStringLiteral("사용") : QStringLiteral("꺼짐"),
            r.enabled ? QStringLiteral("okt") : QStringLiteral("tx4"));
    on->setIconSize(m::kIconXs - 4);
    on->setProperty("ruleOn", r.enabled);
    top->addWidget(on);
    rcol->addLayout(top);
    // 요약은 한 줄 — 넘치면 말줄임 + 툴팁(캔버스 text-overflow: ellipsis)
    const QString full = summary(r);
    auto* desc = muted(QString(), row, m::kTextXs + 1);
    desc->setObjectName(QStringLiteral("S19-01-desc-%1").arg(tag));
    desc->setProperty("fullText", full);
    const int room = kListWidth - 2 * m::kSpaceLg - 4;
    desc->setText(QFontMetrics(desc->font()).elidedText(full, Qt::ElideRight, room));
    desc->setToolTip(full);
    rcol->addWidget(desc);
    rows_box_->addWidget(row);
  }

  count_->setText(visible.size() == rules_.size() ? QString::number(rules_.size())
                                                  : QStringLiteral("%1 / %2").arg(visible.size()).arg(rules_.size()));
  if (state_->state() != ui::kit::ScreenState::State::Ready) return;
  if (server_pending_) {
    // 목록만 서버 준비 중 — 새 규칙 초안 · 시험 실행은 된다(저장은 실패로 남는다)
    if (has_draft_) list_state_->showReady();
    else list_state_->showServerPending(kEndpoints);
  } else if (rules_.isEmpty() && !has_draft_) {
    list_state_->showEmpty(QStringLiteral("규칙 없음"), QStringLiteral("카메라 이벤트는 기록만 되고 알람은 울리지 않습니다."),
                           readOnly() ? QString() : QStringLiteral("+ 규칙"));
  } else if (shown.isEmpty()) {
    list_state_->showEmpty(QStringLiteral("조건에 맞는 규칙이 없습니다"), QStringLiteral("검색어나 카메라 거르기를 풀어 보세요"));
  } else {
    list_state_->showReady();
  }
}

void RulesPage::fillEditor() {
  editor_->setVisible(has_draft_);
  none_->setVisible(!has_draft_);
  if (!has_draft_) return;
  filling_ = true;
  name_->setText(draft_.name);
  on_->setChecked(draft_.enabled);
  on_->setText(draft_.enabled ? QStringLiteral("사용") : QStringLiteral("꺼짐"));
  for (QPushButton* b : prio_) b->setChecked(b->property("priority").toInt() == draft_.priority);
  filling_ = false;
  paintIcons();
  fillTriggers();
  fillScope();
  fillSchedule();
  fillExtras();
  fillActions();
  fillStats();
}

void RulesPage::fillTriggers() {
  clearBox(triggers_box_);
  for (int i = 0; i < draft_.triggers.size(); ++i) {
    const TriggerKind k = triggerKind(draft_.triggers[i]);
    const bool line_kind = k.type == QLatin1String("camera.line"), io_kind = k.type == QLatin1String("camera.io");
    auto* row = new ClickRow;
    row->setObjectName(QStringLiteral("S19-02-row-%1").arg(i));
    row->setProperty("item", true);
    row->setProperty("trigger", k.type);
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(m::kSpaceMd, m::kSpaceSm + 1, m::kSpaceSm, m::kSpaceSm + 1);
    h->setSpacing(m::kSpaceSm);
    auto* text = new QVBoxLayout;
    text->setSpacing(2);
    auto* name = label(triggerLabel(draft_, k.type), row, m::kTextSm + 1);
    name->setObjectName(QStringLiteral("S19-02-label-%1").arg(i));
    name->setWordWrap(true);
    text->addWidget(name);
    // 토픽은 글자 어디서든 줄을 바꾼다(캔버스 word-break: break-all)
    auto* topic = label(breakAnywhere(k.camera() ? k.topic : QStringLiteral("서버 이벤트")), row, m::kTextXs);
    topic->setObjectName(QStringLiteral("S19-02-topic-%1").arg(i));
    topic->setProperty("role", QStringLiteral("mono"));
    topic->setWordWrap(true);
    topic->setToolTip(k.camera() ? k.topic : k.type);
    text->addWidget(topic);
    // 라인 통과 방향 · IO 입력 번호 — 줄을 누르면 펼친다
    if (line_kind || io_kind) {
      row->setCursor(Qt::PointingHandCursor);
      row->setToolTip(line_kind ? QStringLiteral("눌러서 방향 고치기") : QStringLiteral("눌러서 입력 번호 고치기"));
      const QString key = k.type;
      row->activated = [this, key] {
        if (trig_open_.contains(key)) trig_open_.remove(key);
        else trig_open_.insert(key);
        fillTriggers();
      };
      auto* edit = new QWidget(row);
      edit->setObjectName(QStringLiteral("S19-02-edit-%1").arg(i));
      auto* er = new QHBoxLayout(edit);
      er->setContentsMargins(0, m::kSpace2xs, 0, 0);
      er->setSpacing(m::kSpaceXs);
      if (line_kind) {
        auto* c = compactCombo(QStringLiteral("S19-02-direction"), QStringLiteral("라인 통과 방향"), edit);
        for (const QString& d : lineDirections()) c->addItem(lineDirectionLabel(d), d);
        c->setCurrentIndex(std::max(0, c->findData(draft_.line_direction)));
        connect(c, &QComboBox::activated, this, [this, c, name](int) {
          draft_.line_direction = c->currentData().toString();
          name->setText(triggerLabel(draft_, QStringLiteral("camera.line")));
          edited();
        });
        row_inputs_ << c;
        er->addWidget(c, 1);
      } else {
        auto* e = new QLineEdit(draft_.io_input, edit);
        e->setObjectName(QStringLiteral("S19-02-input"));
        e->setAccessibleName(QStringLiteral("IO 입력 번호"));
        e->setPlaceholderText(QStringLiteral("입력 번호"));
        connect(e, &QLineEdit::textEdited, this, [this, name](const QString& t) {
          if (t.trimmed().isEmpty()) return;  // 비우는 동안은 앞 값을 둔다
          draft_.io_input = t.trimmed();
          name->setText(triggerLabel(draft_, QStringLiteral("camera.io")));
          edited();
        });
        row_inputs_ << e;
        er->addWidget(e, 1);
      }
      edit->setVisible(trig_open_.contains(key));
      text->addWidget(edit);
    }
    h->addLayout(text, 1);
    auto* remove = smallGhost(QStringLiteral("x"), QStringLiteral("S19-02-remove-%1").arg(i), QStringLiteral("%1 트리거 빼기").arg(k.label), row);
    connect(remove, &QPushButton::clicked, this, [this, i] {
      if (i < draft_.triggers.size()) draft_.triggers.removeAt(i);
      fillTriggers();
      edited();
    });
    row_inputs_ << remove;
    h->addWidget(remove, 0, Qt::AlignTop);
    triggers_box_->addWidget(row);
  }
  trigger_picker_.pick->clear();
  for (const TriggerKind& k : triggerCatalog())
    if (!draft_.triggers.contains(k.type))
      trigger_picker_.pick->addItem(QStringLiteral("%1 · %2").arg(k.label, k.camera() ? QStringLiteral("카메라") : QStringLiteral("서버")), k.type);
  dimUnsupported(trigger_picker_.pick, ruleTriggerSupported);
  closePicker(trigger_picker_);
  refreshState();
}

void RulesPage::fillScope() {
  clearBox(scope_box_);
  struct Entry {
    QString kind, id, text;
  };
  QList<Entry> chosen;
  for (const QString& r : draft_.scope.regions) chosen << Entry{QStringLiteral("region"), r, QStringLiteral("지역 · %1").arg(dir_.regionName(r))};
  for (const QString& g : draft_.scope.groups) chosen << Entry{QStringLiteral("group"), g, QStringLiteral("그룹 · %1").arg(dir_.groupName(g))};
  for (const QString& c : draft_.scope.cameras) chosen << Entry{QStringLiteral("camera"), c, QStringLiteral("카메라 · %1").arg(dir_.cameraName(c))};
  for (int i = 0; i < chosen.size(); ++i) {
    const Entry e = chosen[i];
    auto* row = new QWidget;
    row->setObjectName(QStringLiteral("S19-03-scope-%1").arg(i));
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(m::kSpaceXs);
    h->addWidget(muted(e.text, row, m::kTextXs + 1), 1);
    auto* remove = smallGhost(QStringLiteral("x"), QStringLiteral("S19-03-scope-remove-%1").arg(i), QStringLiteral("%1 빼기").arg(e.text), row);
    connect(remove, &QPushButton::clicked, this, [this, e] {
      Scope& s = draft_.scope;
      (e.kind == QLatin1String("region") ? s.regions : e.kind == QLatin1String("group") ? s.groups : s.cameras).removeAll(e.id);
      fillScope();
      edited();
    });
    row_inputs_ << remove;
    h->addWidget(remove);
    scope_box_->addWidget(row);
  }
  scope_box_->parentWidget()->setVisible(!chosen.isEmpty());
  scope_pick_->clear();
  scope_pick_->addItem(QStringLiteral("전체 카메라"), QStringLiteral("all:"));
  for (const auto& r : dir_.regions)
    scope_pick_->addItem(QStringLiteral("%1지역 · %2").arg(QString(r.depth * 2, QLatin1Char(' ')), r.name), QStringLiteral("region:") + r.id);
  for (const auto& g : dir_.groups) scope_pick_->addItem(QStringLiteral("그룹 · %1").arg(g.name), QStringLiteral("group:") + g.id);
  for (const auto& c : dir_.cameras) scope_pick_->addItem(QStringLiteral("카메라 · %1").arg(c.name), QStringLiteral("camera:") + c.id);
  scope_text_->setText(scopeText(draft_.scope, dir_));
}

void RulesPage::fillSchedule() {
  filling_ = true;
  const Schedule& s = draft_.schedule;
  always_->setChecked(s.always);
  for (QPushButton* b : days_) b->setChecked(s.days.contains(days_.indexOf(b) + 1));
  from_->setTime(QTime(s.from_min / 60, s.from_min % 60));
  to_->setTime(QTime(s.to_min / 60, s.to_min % 60));
  holidays_->setChecked(s.holidays);
  schedule_text_->setText(scheduleText(s));
  schedule_edit_->setVisible(!s.always);  // 항상이면 요일 · 시각은 쓰지 않는다
  filling_ = false;
  refreshState();
}

void RulesPage::fillExtras() {
  clearBox(extras_box_);
  QWidget* parent = extras_box_->parentWidget();
  for (const QString& key : extraConditions()) {
    if (!hasExtra(draft_, key)) continue;
    auto* row = new ClickRow(parent);
    row->setObjectName(QStringLiteral("S19-03-extra-%1").arg(key));
    row->setProperty("condRow", key);
    row->setCursor(Qt::PointingHandCursor);
    row->setToolTip(QStringLiteral("눌러서 %1 고치기").arg(extraLabel(key)));
    row->activated = [this, key] {
      if (cond_open_.contains(key)) cond_open_.remove(key);
      else cond_open_.insert(key);
      applyCondOpen();
    };
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(m::kSpaceLg);
    auto* k = muted(extraLabel(key), row, m::kTextSm);
    k->setFixedWidth(kCondKeyWidth);
    line->addWidget(k, 0, Qt::AlignTop);
    auto* v = new QVBoxLayout;
    v->setSpacing(m::kSpaceXs);
    auto* top = new QHBoxLayout;
    top->setSpacing(m::kSpaceXs);
    auto* text = label(extraText(draft_, key), row, m::kTextSm);
    text->setObjectName(QStringLiteral("S19-03-%1-text").arg(key));
    text->setWordWrap(true);
    top->addWidget(text, 1);
    auto* remove = smallGhost(QStringLiteral("x"), QStringLiteral("S19-03-%1-remove").arg(key), QStringLiteral("%1 조건 빼기").arg(extraLabel(key)), row);
    connect(remove, &QPushButton::clicked, this, [this, key] {
      clearExtra(draft_, key);
      fillExtras();
      edited();
    });
    row_inputs_ << remove;
    v->addLayout(top);
    auto* edit = new QWidget(row);
    edit->setObjectName(QStringLiteral("S19-03-edit-%1").arg(key));
    auto* ev = new QHBoxLayout(edit);  // 값 입력 · [✕ 조건 빼기]
    ev->setContentsMargins(0, m::kSpace2xs, 0, m::kSpaceXs);
    ev->setSpacing(m::kSpaceXs);
    v->addWidget(edit);
    auto refresh = [this, key, text] {
      text->setText(extraText(draft_, key));
      edited();
    };
    if (key == QLatin1String("object")) {
      auto* c = compactCombo(QStringLiteral("S19-03-object"), QStringLiteral("객체 분류"), row);
      for (const QString& o : objectKinds()) c->addItem(objectLabel(o), o);
      if (c->findData(draft_.object) < 0) c->addItem(draft_.object, draft_.object);
      c->setCurrentIndex(c->findData(draft_.object));
      connect(c, &QComboBox::activated, this, [this, c, refresh](int) {
        draft_.object = c->currentData().toString();
        refresh();
      });
      row_inputs_ << c;
      ev->addWidget(c, 1);
    } else if (key == QLatin1String("armed")) {
      auto* e = new QLineEdit(draft_.armed, row);
      e->setObjectName(QStringLiteral("S19-03-armed"));
      e->setPlaceholderText(QStringLiteral("무장 모드 이름"));
      e->setAccessibleName(QStringLiteral("무장 모드 이름"));
      connect(e, &QLineEdit::textEdited, this, [this, refresh](const QString& t) {
        // 비우면 조건이 사라지므로 이름이 빈 동안은 앞 값을 둔다(다시 쓰면 바뀐다)
        if (t.trimmed().isEmpty()) return;
        draft_.armed = t.trimmed();
        refresh();
      });
      row_inputs_ << e;
      ev->addWidget(e, 1);
    } else {
      const bool duration = key == QLatin1String("duration");
      auto* s = new QSpinBox(row);
      s->setObjectName(QStringLiteral("S19-03-%1").arg(key));
      s->setAccessibleName(duration ? QStringLiteral("지속 초") : QStringLiteral("억제 초"));
      s->setRange(1, duration ? 3600 : 86400);
      s->setSuffix(QStringLiteral("초"));
      s->setValue(duration ? draft_.min_duration_s : draft_.suppress_s);
      connect(s, &QSpinBox::valueChanged, this, [this, duration, refresh](int x) {
        if (filling_) return;
        (duration ? draft_.min_duration_s : draft_.suppress_s) = x;
        refresh();
      });
      row_inputs_ << s;
      ev->addWidget(s, 1);
    }
    ev->addWidget(remove);
    line->addLayout(v, 1);
    extras_box_->addWidget(row);
  }
  extras_box_->parentWidget()->setVisible(extras_box_->count() > 0);
  extra_picker_.pick->clear();
  for (const QString& key : extraConditions())
    if (!hasExtra(draft_, key)) extra_picker_.pick->addItem(extraLabel(key), key);
  closePicker(extra_picker_);
  applyCondOpen();
  refreshState();
}

// 조건 줄의 펼침(cond_open_)을 그 줄의 edit 칸에 반영한다
void RulesPage::applyCondOpen() {
  for (QFrame* row : findChildren<QFrame*>()) {
    const QString key = row->property("condRow").toString();
    if (key.isEmpty()) continue;
    const bool open = cond_open_.contains(key);
    if (auto* edit = row->findChild<QWidget*>(QStringLiteral("S19-03-edit-%1").arg(key))) edit->setVisible(open);
    row->setProperty("expanded", open);
  }
}

void RulesPage::fillActions() {
  clearBox(actions_box_);
  auto cameraCombo = [this](const QString& name, const QString& current, QWidget* parent) {
    auto* c = compactCombo(name, QStringLiteral("카메라"), parent);
    c->addItem(QStringLiteral("카메라 고르기"), QString());
    for (const auto& cam : dir_.cameras) c->addItem(cam.name, cam.id);
    if (!current.isEmpty() && c->findData(current) < 0) c->addItem(current, current);  // 목록에 없는(권한 밖) 카메라도 값은 지킨다
    c->setCurrentIndex(std::max(0, c->findData(current)));
    return c;
  };
  for (int i = 0; i < draft_.actions.size(); ++i) {
    const Action a = draft_.actions[i];
    const bool params_ok = actionHasParams(a.type);
    auto* row = new ClickRow;
    row->setObjectName(QStringLiteral("S19-04-row-%1").arg(i));
    row->setProperty("actionRow", true);
    row->setProperty("action", a.type);
    row->setProperty("expanded", params_ok && expanded_.contains(i));
    if (params_ok) {
      row->setCursor(Qt::PointingHandCursor);
      row->setToolTip(QStringLiteral("눌러서 값 고치기"));
      row->activated = [this, i] {
        if (expanded_.contains(i)) expanded_.remove(i);
        else expanded_.insert(i);
        fillActions();
      };
    }
    auto* v = new QVBoxLayout(row);
    v->setContentsMargins(m::kSpaceMd, m::kSpaceXs + 1, m::kSpaceSm, m::kSpaceXs + 1);
    v->setSpacing(m::kSpaceXs);
    auto* h = new QHBoxLayout;
    h->setSpacing(m::kSpaceMd);
    auto* n = label(QString::number(i + 1), row, m::kTextXs);
    n->setProperty("role", QStringLiteral("mono"));
    h->addWidget(n);
    // 제목 · 설명(오른쪽) 한 줄 — 좁으면 설명부터 말줄임(PairLine)
    QWidget* title_box = actionTitleWidget(a, draft_.priority, dir_, row, m::kTextSm + 1, QStringLiteral("S19-04-title-%1").arg(i));
    auto* title = title_box->objectName().isEmpty() ? title_box->findChild<QLabel*>(QStringLiteral("S19-04-title-%1").arg(i))
                                                     : qobject_cast<QLabel*>(title_box);
    auto* detail = elided(actionDetail(a, dir_), row, m::kTextXs + 1, true);
    detail->setObjectName(QStringLiteral("S19-04-detail-%1").arg(i));
    detail->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    h->addWidget(new PairLine(title_box, detail, row), 1);
    if (a.type == QLatin1String("preset") || a.type == QLatin1String("relay"))
      title_box->setToolTip(QStringLiteral("%1 · %2").arg(actionTitle(a, dir_), a.camera.isEmpty() ? QStringLiteral("장치 없음") : dir_.cameraName(a.camera)));
    auto* remove = smallGhost(QStringLiteral("x"), QStringLiteral("S19-04-remove-%1").arg(i),
                              QStringLiteral("%1 동작 빼기").arg(actionLabel(a.type)), row);
    connect(remove, &QPushButton::clicked, this, [this, i] {
      if (i < draft_.actions.size()) draft_.actions.removeAt(i);
      QSet<int> shifted;
      for (int x : std::as_const(expanded_))
        if (x != i) shifted.insert(x > i ? x - 1 : x);
      expanded_ = shifted;
      fillActions();
      edited();
    });
    row_inputs_ << remove;
    h->addWidget(remove);
    v->addLayout(h);

    auto* params_box = new QWidget(row);
    params_box->setObjectName(QStringLiteral("S19-04-params-%1").arg(i));
    auto* pcol = new QVBoxLayout(params_box);
    pcol->setContentsMargins(0, 0, 0, 0);
    pcol->setSpacing(m::kSpaceXs);
    auto* params = new QHBoxLayout;
    params->setSpacing(m::kSpaceSm);
    pcol->addLayout(params);
    QHBoxLayout* const first_line = params;
    // 값이 바뀌면 그 동작만 고치고 설명 글자를 다시 쓴다(행을 다시 만들지 않아 입력 포커스가 남는다)
    auto update = [this, i, detail, title](const std::function<void(Action&)>& fn) {
      if (filling_ || i >= draft_.actions.size()) return;
      fn(draft_.actions[i]);
      detail->setText(actionDetail(draft_.actions[i], dir_));
      detail->setToolTip(detail->text());
      if (title) {
        title->setText(actionTitle(draft_.actions[i], dir_));
        title->setToolTip(title->text());
      }
      if (auto* line = dynamic_cast<PairLine*>(detail->parentWidget())) line->relayout();
      edited();
    };
    auto spin = [&](const QString& name, const QString& prefix, int lo, int hi, int value, auto setter) {
      auto* s = new QSpinBox(params_box);
      s->setObjectName(name);
      s->setAccessibleName(prefix);
      s->setRange(lo, hi);
      s->setPrefix(prefix + QLatin1Char(' '));
      s->setSuffix(QStringLiteral("초"));
      s->setValue(value);
      connect(s, &QSpinBox::valueChanged, this, [update, setter](int x) { update([&](Action& act) { setter(act, x); }); });
      row_inputs_ << s;
      params->addWidget(s);
    };
    auto line = [&](const QString& name, const QString& placeholder, const QString& value, auto setter) {
      auto* e = new QLineEdit(value, params_box);
      e->setObjectName(name);
      e->setPlaceholderText(placeholder);
      e->setAccessibleName(placeholder);
      connect(e, &QLineEdit::textEdited, this, [update, setter](const QString& x) { update([&](Action& act) { setter(act, x); }); });
      row_inputs_ << e;
      params->addWidget(e, 1);
    };
    auto camera = [&] {
      auto* c = cameraCombo(QStringLiteral("S19-04-camera-%1").arg(i), a.camera, params_box);
      connect(c, &QComboBox::activated, this, [update, c](int) { update([c](Action& act) { act.camera = c->currentData().toString(); }); });
      row_inputs_ << c;
      params->addWidget(c, 1);
    };
    auto check = [&](const QString& name, const QString& text, bool value, auto setter) {
      auto* c = new QCheckBox(text, params_box);
      c->setObjectName(name);
      c->setChecked(value);
      connect(c, &QCheckBox::toggled, this, [update, setter](bool x) { update([&](Action& act) { setter(act, x); }); });
      row_inputs_ << c;
      params->addWidget(c);
    };
    // 값 입력이 많은 종류는 두 줄로(카드가 좁다)
    auto nextLine = [&] {
      params = new QHBoxLayout;
      params->setSpacing(m::kSpaceSm);
      pcol->addLayout(params);
    };
    if (a.type == QLatin1String("record")) {
      spin(QStringLiteral("S19-04-pre-%1").arg(i), QStringLiteral("사전"), 0, 120, a.pre_s, [](Action& x, int v) { x.pre_s = v; });
      spin(QStringLiteral("S19-04-post-%1").arg(i), QStringLiteral("사후"), 1, 600, a.post_s, [](Action& x, int v) { x.post_s = v; });
      check(QStringLiteral("S19-04-clip-%1").arg(i), QStringLiteral("클립"), a.clip, [](Action& x, bool v) { x.clip = v; });
    } else if (a.type == QLatin1String("preset")) {
      camera();
      line(QStringLiteral("S19-04-preset-%1").arg(i), QStringLiteral("프리셋 번호"), a.preset, [](Action& x, const QString& v) { x.preset = v.trimmed(); });
      nextLine();
      line(QStringLiteral("S19-04-presetName-%1").arg(i), QStringLiteral("프리셋 이름"), a.preset_name, [](Action& x, const QString& v) { x.preset_name = v.trimmed(); });
      spin(QStringLiteral("S19-04-home-%1").arg(i), QStringLiteral("홈 복귀"), 0, 3600, a.home_s, [](Action& x, int v) { x.home_s = v; });
    } else if (a.type == QLatin1String("relay")) {
      camera();
      line(QStringLiteral("S19-04-output-%1").arg(i), QStringLiteral("출력 번호"), a.output, [](Action& x, const QString& v) { x.output = v.trimmed(); });
      nextLine();
      line(QStringLiteral("S19-04-outputName-%1").arg(i), QStringLiteral("출력 이름(예: 경광등)"), a.output_name, [](Action& x, const QString& v) { x.output_name = v.trimmed(); });
      spin(QStringLiteral("S19-04-seconds-%1").arg(i), QStringLiteral("유지"), 1, 3600, a.seconds, [](Action& x, int v) { x.seconds = v; });
    } else if (a.type == QLatin1String("webhook")) {
      line(QStringLiteral("S19-04-target-%1").arg(i), QStringLiteral("받는 곳 이름"), a.target, [](Action& x, const QString& v) { x.target = v.trimmed(); });
      line(QStringLiteral("S19-04-url-%1").arg(i), QStringLiteral("https://…"), a.url, [](Action& x, const QString& v) { x.url = v.trimmed(); });
      nextLine();
      auto* s = new QSpinBox(params_box);
      s->setObjectName(QStringLiteral("S19-04-retries-%1").arg(i));
      s->setAccessibleName(QStringLiteral("재시도"));
      s->setRange(0, 10);
      s->setPrefix(QStringLiteral("재시도 "));
      s->setSuffix(QStringLiteral("회"));
      s->setValue(a.retries);
      connect(s, &QSpinBox::valueChanged, this, [update](int x) { update([x](Action& act) { act.retries = x; }); });
      row_inputs_ << s;
      params->addWidget(s);
      params->addStretch(1);
    } else if (a.type == QLatin1String("notify")) {
      auto* ch = compactCombo(QStringLiteral("S19-04-channel-%1").arg(i), QStringLiteral("보낼 방법"), params_box);
      for (const QString& c : notifyChannels()) ch->addItem(channelLabel(c), c);
      ch->setCurrentIndex(std::max(0, ch->findData(a.channel)));
      connect(ch, &QComboBox::activated, this, [update, ch](int) { update([ch](Action& act) { act.channel = ch->currentData().toString(); }); });
      row_inputs_ << ch;
      params->addWidget(ch);
      line(QStringLiteral("S19-04-to-%1").arg(i), QStringLiteral("받는 사람(예: 당직자)"), a.to, [](Action& x, const QString& v) { x.to = v.trimmed(); });
      nextLine();
      line(QStringLiteral("S19-04-address-%1").arg(i), QStringLiteral("주소(메일 · 전화번호)"), a.address, [](Action& x, const QString& v) { x.address = v.trimmed(); });
      auto* s = new QSpinBox(params_box);
      s->setObjectName(QStringLiteral("S19-04-delay-%1").arg(i));
      s->setAccessibleName(QStringLiteral("미처리 대기"));
      s->setRange(0, 1440);
      s->setSpecialValueText(QStringLiteral("즉시"));
      s->setSuffix(QStringLiteral("분 미처리 시"));
      s->setValue(a.delay_min);
      connect(s, &QSpinBox::valueChanged, this, [update](int x) { update([x](Action& act) { act.delay_min = x; }); });
      row_inputs_ << s;
      params->addWidget(s);
    }
    if (first_line->count() > 0) {
      v->addWidget(params_box);
      params_box->setVisible(expanded_.contains(i));
    } else {
      delete params_box;
    }
    actions_box_->addWidget(row);
  }
  closePicker(action_picker_);
  refreshState();
}

void RulesPage::fillStats() {
  const bool fresh = !has_draft_ || draft_.id.isEmpty();
  const RuleStats s = fresh ? RuleStats{} : stats_.value(draft_.id);
  const bool show = !fresh && stats_ok_;
  stat_values_->setVisible(show);
  stats_note_->setVisible(!show);
  stats_note_->setText(fresh ? QStringLiteral("새 규칙 · 저장한 뒤부터 셉니다") : stats_reason_);
  stat_fired_->setText(QString::number(s.fired));
  stat_alarms_->setText(QString::number(s.alarms));
  const QString text = QStringLiteral("오경보 %1 (%2%)").arg(s.falses).arg(s.falseRate());
  stat_false_->set(s.warn() ? QStringLiteral("triangle-fill") : QString(), text, s.warn() ? QStringLiteral("evt") : QString());
  stat_false_->setTextFont(ui::uiFont(m::kTextSm, s.warn() ? QFont::DemiBold : QFont::Normal));
  stat_false_->setProperty("warn", s.warn());
  compare_->setVisible(show && s.warn());
}

void RulesPage::edited() {
  if (filling_) return;
  just_saved_ = false;
  // 검증 오류를 보이는 중이면 고칠 때마다 다시 판정해 고친 것은 바로 지운다
  if (!issues_.isEmpty()) issues_ = validate(draft_, rules_);
  rebuildList();  // 목록 행의 이름 · 사용 · 요약 · 저장 안 됨 표시(캔버스 patchRule 처럼 바로)
  refreshState();
}

void RulesPage::showToast(const QString& text) {
  toast_text_->set(QStringLiteral("check-circle-fill"), text, QStringLiteral("okt"));
  toast_->show();
  emit notice(text);
}

void RulesPage::closeToast() { toast_->hide(); }

void RulesPage::fail(const QString& head, const QString& reason, bool save) {
  fail_head_->setText(head);
  fail_reason_ = reason;
  fail_save_ = save;
  refreshState();
}

void RulesPage::refreshState() {
  const bool ro = readOnly();
  const bool is_dirty = dirty();
  const bool lock = ro || saving_ || switching_ || !has_draft_;
  const QString perm_tip = ui::kit::permissionTooltip(kManage);
  row_inputs_.removeIf([this](const QPointer<QWidget>& w) { return !w || !isAncestorOf(w); });
  auto apply = [&](QWidget* w) {
    w->setEnabled(!lock);
    w->setToolTip(ro ? perm_tip : w == on_ ? QStringLiteral("사용 · 끄기(저장하면 적용)") : w->accessibleName());
  };
  for (QWidget* w : inputs_) apply(w);
  for (const QPointer<QWidget>& w : row_inputs_) apply(w);

  // 저장 상태 — saveState 는 E2E · 시험이 본다(기호는 아이콘, 글자는 함께)
  QString state;
  if (!has_draft_) {
    state = QStringLiteral("none");
    status_->set({}, {});
  } else if (ro) {
    state = QStringLiteral("readonly");
    status_->set(QStringLiteral("lock-simple"), QStringLiteral("읽기 전용 · event.rule.manage 필요"), QStringLiteral("tx3"));
  } else if (saving_) {
    state = QStringLiteral("saving");
    status_->set(QStringLiteral("circle-notch"), QStringLiteral("저장 중…"), QStringLiteral("tx3"));
  } else if (resend_) {
    state = QStringLiteral("queued");
    status_->set(QStringLiteral("arrows-clockwise"), QStringLiteral("전환 뒤 저장"), QStringLiteral("evt"));
  } else if (!fail_reason_.isEmpty() && fail_save_) {
    state = QStringLiteral("failed");
    status_->set(QStringLiteral("x-circle-fill"), QStringLiteral("저장 실패"), QStringLiteral("rect"));
  } else if (!issues_.isEmpty()) {
    state = QStringLiteral("invalid");
    status_->set(QStringLiteral("triangle-fill"), QStringLiteral("고칠 곳 %1건").arg(issues_.size()), QStringLiteral("evt"));
  } else if (is_dirty) {
    state = QStringLiteral("dirty");
    status_->set(QStringLiteral("record-fill"), draft_.id.isEmpty() ? QStringLiteral("저장 안 됨 · 새 규칙") : QStringLiteral("저장 안 됨"),
                 QStringLiteral("evt"));
  } else {
    // 쉬는 상태 — 마지막 저장 시각(캔버스 "저장됨 14:20"). 서버가 updated_us 를 주지 않으면 글자만.
    state = QStringLiteral("saved");
    const QString at = savedAtText(draft_.updated_us, now(), QTimeZone::systemTimeZone());
    const QString text = at.isEmpty() ? QStringLiteral("저장됨") : QStringLiteral("저장됨 %1").arg(at);
    if (just_saved_) status_->set(QStringLiteral("check-circle-fill"), text, QStringLiteral("okt"));
    else status_->set({}, text, QStringLiteral("tx3"));
  }
  status_->setProperty("saveState", state);
  switching_label_->setVisible(switching_);

  // 읽기 전용이면 [저장] · [되돌리기] 를 숨긴다(설계 S19 상태 줄 '입력 잠김 · 저장 숨김')
  save_->setVisible(!ro);
  revert_->setVisible(!ro);
  // 서버 전환 중에는 입력이 잠기지만 [저장] 은 눌러 둘 수 있다 — 전환이 끝나면 보낸다
  save_->setEnabled(has_draft_ && is_dirty && !ro && !saving_ && !resend_);
  save_->setToolTip(switching_ ? QStringLiteral("서버 전환 중 · 누르면 전환이 끝난 뒤 저장합니다")
                               : ui::kit::tooltipWithKey(QStringLiteral("저장"), QKeySequence::Save));
  revert_->setEnabled(has_draft_ && is_dirty && !ro && !saving_ && !resend_);
  test_->setEnabled(has_draft_);
  test_->setToolTip(test_real_ ? QStringLiteral("실제 출력 포함 — 실행 전에 한 번 더 확인합니다")
                               : QStringLiteral("모의 실행 — 조건만 판정하고 동작은 보내지 않습니다"));
  const bool api = !server_pending_ && state_->state() == ui::kit::ScreenState::State::Ready;
  add_->setEnabled(!ro && !saving_ && !switching_ && state_->state() == ui::kit::ScreenState::State::Ready);
  add_->setToolTip(ro ? perm_tip : QString());
  delete_->setEnabled(has_draft_ && !draft_.id.isEmpty() && api && !ro && !saving_ && !switching_);
  delete_->setToolTip(ro ? perm_tip : draft_.id.isEmpty() ? QStringLiteral("저장한 규칙만 삭제할 수 있습니다 — 새 규칙은 [되돌리기]") : QString());
  // 실제 출력 포함 시험은 규칙 관리 권한이 있어야(모의는 아무것도 보내지 않으므로 된다)
  mode_real_->setEnabled(!ro);
  mode_real_->setToolTip(ro ? perm_tip : QStringLiteral("경광등 · 웹훅 · 메일이 실제로 나갑니다(실행마다 확인)"));

  fail_band_->setVisible(!fail_reason_.isEmpty());
  fail_text_->setText(fail_save_ ? QStringLiteral("%1 · 편집 내용은 그대로 남아 있습니다").arg(fail_reason_) : fail_reason_);
  retry_->setVisible(fail_save_);
  showIssues();
}

void RulesPage::refreshTest() {
  mode_mock_->setChecked(!test_real_);
  mode_real_->setChecked(test_real_);
  real_band_->setVisible(real_ask_);
  if (auto* wrap = qobject_cast<QWidget*>(real_band_->property("wrap").value<QObject*>())) wrap->setVisible(real_ask_);
  real_go_->setEnabled(real_ask_ && !readOnly() && has_draft_);
  const QString st = test_panel_->property("testState").toString();
  if (test_panel_->isHidden()) test_panel_->setProperty("testState", QStringLiteral("idle"));
  else if (real_ask_ && st != QLatin1String("running")) test_panel_->setProperty("testState", QStringLiteral("asking"));
  else if (st == QLatin1String("asking")) test_panel_->setProperty("testState", test_result_->isHidden() ? QStringLiteral("idle") : QStringLiteral("done"));
  test_running_->setVisible(test_panel_->property("testState").toString() == QLatin1String("running"));
  refreshState();
}

void RulesPage::showIssues() {
  QStringList lines;
  for (const Issue& i : issues_) lines << QStringLiteral("· %1").arg(i.message);
  error_text_->setText(lines.join(QLatin1Char('\n')));
  error_band_->setProperty("count", static_cast<int>(issues_.size()));
  error_band_->setVisible(!issues_.isEmpty());
  auto has = [this](const QString& field) {
    return std::any_of(issues_.begin(), issues_.end(), [&field](const Issue& i) { return i.field == field; });
  };
  name_->setProperty("error", has(QStringLiteral("name")));
  ui::kit::repolish(name_);
  // 고칠 곳이 있는 조건 줄은 값 입력을 펼쳐 보인다
  const qsizetype before = cond_open_.size();
  if (has(QStringLiteral("scope"))) cond_open_.insert(QStringLiteral("camera"));
  if (has(QStringLiteral("schedule"))) cond_open_.insert(QStringLiteral("schedule"));
  if (cond_open_.size() != before) applyCondOpen();
  const std::pair<const char*, const char*> cards[] = {{"S19-02", "triggers"}, {"S19-03", "scope"}, {"S19-04", "actions"}};
  for (const auto& [name, field] : cards)
    if (auto* c = findChild<QFrame*>(QString::fromLatin1(name))) {
      c->setProperty("error", has(QString::fromLatin1(field)) || (std::string_view(field) == "scope" && has(QStringLiteral("schedule"))));
      ui::kit::repolish(c);
    }
  for (int i = 0; i < actions_box_->count(); ++i)
    if (QWidget* w = actions_box_->itemAt(i)->widget()) {
      const bool bad = has(QStringLiteral("action-%1").arg(i));
      w->setProperty("error", bad);
      // 고칠 곳이 있는 동작은 값 입력을 펼쳐 보인다
      if (bad)
        if (auto* p = w->findChild<QWidget*>(QStringLiteral("S19-04-params-%1").arg(i))) {
          expanded_.insert(i);
          p->show();
          w->setProperty("expanded", true);
        }
      ui::kit::repolish(w);
    }
}

// ---------------------------------------------------------------- 저장 · 삭제 · 일괄 중지

void RulesPage::save() {
  if (!deps_.rest || !has_draft_ || !dirty() || readOnly() || saving_) return;
  issues_ = validate(draft_, rules_);
  if (!issues_.isEmpty()) return refreshState();
  if (switching_) {
    // 서버 전환 중 — 전환이 끝나면 보낸다(sessionRestored)
    resend_ = true;
    return refreshState();
  }
  saving_ = true;
  fail_reason_.clear();
  refreshState();
  const bool fresh = draft_.id.isEmpty();
  const QString endpoint = fresh ? QStringLiteral("POST /api/v1/event-rules") : QStringLiteral("PUT /api/v1/event-rules/{id}");
  const int gen = generation_;
  QPointer<RulesPage> self(this);
  auto done = [self, gen, endpoint](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->saving_ = false;
    Rule saved = ruleFromJson(r.body);
    // 보내는 사이 서버 전환이 시작돼 연결이 끊겼으면 전환 뒤 다시 보낸다
    if (!r.ok && self->switching_ && (r.error.http_status == 0 || r.error.http_status == 503)) {
      self->resend_ = true;
      return self->refreshState();
    }
    if (!r.ok || saved.id.isEmpty()) {
      // 서버 검증 오류(400 · 422)는 고칠 곳으로 보이고, 그 밖은 저장 실패 띠(편집 유지 · 다시 저장 · 버리기)
      if (r.ok || r.error.http_status == 400 || r.error.http_status == 422) {
        self->issues_ = {Issue{QStringLiteral("server"), r.ok ? QStringLiteral("서버 응답에 규칙 id 가 없습니다") : failText(r, endpoint)}};
        return self->refreshState();
      }
      return self->fail(QStringLiteral("저장 실패"), failText(r, endpoint), true);
    }
    if (saved.updated_us <= 0) saved.updated_us = self->now();  // 서버가 저장 시각을 주지 않으면 받은 때
    bool replaced = false;
    for (Rule& x : self->rules_)
      if (x.id == saved.id) x = saved, replaced = true;
    if (!replaced) self->rules_ << saved;
    self->stash_.remove(saved.id);
    // 캔버스 save → '✓ 저장됨 hh:mm'(알림 띠는 없다)
    self->setDraft(saved, true);
    self->just_saved_ = true;
    self->refreshState();
  };
  const json body = ruleToJson(draft_);
  if (fresh) deps_.rest->post(kRules, body, done);
  else deps_.rest->put(kRules + QLatin1Char('/') + draft_.id, body, done);
}

// 캔버스 askDelete — 확인 창(영향 · [삭제] [끄기만] [취소]). 창은 주 창을 덮는 자식 판이다.
QDialog* RulesPage::askDelete() {
  if (!has_draft_ || draft_.id.isEmpty() || readOnly() || saving_ || switching_ || server_pending_) return nullptr;
  const Rule& r = base_;
  const RuleStats st = stats_.value(r.id);
  const int sops = r.sopCount();
  const QString fired = stats_ok_ ? QStringLiteral("최근 7일 발동 %1회").arg(st.fired) : QStringLiteral("최근 7일 통계 없음");
  const QString sop = sops > 0 ? QStringLiteral("대응 절차 %1개 연결").arg(sops) : QStringLiteral("연결된 대응 절차 없음");
  auto* dlg = new RuleDeleteDialog(window(), r.name, QStringLiteral("%1 · %2").arg(fired, sop), draft_.enabled);
  QPointer<RulesPage> self(this);
  connect(dlg, &RuleDeleteDialog::offRequested, this, [self] {
    if (self) self->turnOff();
  });
  connect(dlg, &QDialog::accepted, this, [self] {
    if (self) self->deleteRule();
  });
  dlg->open();
  dlg->raise();
  return dlg;
}

// 캔버스 offInstead — 규칙을 끄고(저장 안 됨) 알림 "NAME 꺼짐 · 저장하면 적용"
void RulesPage::turnOff() {
  if (!has_draft_ || readOnly()) return;
  draft_.enabled = false;
  fillEditor();
  edited();
  showToast(QStringLiteral("%1 꺼짐 · 저장하면 적용").arg(draft_.name));
}

// 캔버스 doDelete — 지우고 첫 규칙을 고르며 시험 패널을 닫는다. 알림 "NAME 삭제됨 · 감사 로그 기록"
void RulesPage::deleteRule() {
  if (!deps_.rest || saving_ || draft_.id.isEmpty()) return;
  saving_ = true;
  fail_reason_.clear();
  refreshState();
  const QString id = draft_.id, name = base_.name;
  const int gen = generation_;
  QPointer<RulesPage> self(this);
  deps_.rest->request("DELETE", kRules + QLatin1Char('/') + id, std::nullopt, [self, gen, id, name](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->saving_ = false;
    if (!r.ok && r.error.http_status != 404) return self->fail(QStringLiteral("삭제 실패"), failText(r, QStringLiteral("DELETE /api/v1/event-rules/{id}")), false);
    // 404 = 이미 다른 곳에서 지워졌다 — 목록에서도 뺀다
    self->rules_.erase(std::remove_if(self->rules_.begin(), self->rules_.end(), [&id](const Rule& x) { return x.id == id; }), self->rules_.end());
    self->stash_.remove(id);
    self->has_draft_ = false;
    self->issues_.clear();
    self->test_panel_->hide();
    self->real_ask_ = false;
    self->refreshTest();
    const QList<Rule> visible = self->visibleRules();
    if (!visible.isEmpty()) self->selectRule(visible.front().id);
    else {
      self->rebuildList();
      self->fillEditor();
      self->refreshState();
    }
    self->showToast(QStringLiteral("%1 삭제됨 · 감사 로그 기록").arg(name));
  });
}

// ---------------------------------------------------------------- 시험 실행

void RulesPage::runTest() {
  if (!has_draft_) return;
  test_panel_->show();
  if (test_real_) {
    // 실제 출력 포함은 실행마다 확인 줄을 거친다(캔버스 modeReal → realAsk → realGo)
    if (readOnly()) {
      test_real_ = false;
    } else {
      real_ask_ = true;
      return refreshTest();
    }
  }
  startTest(false);
}

void RulesPage::modeMock() {
  test_real_ = false;
  real_ask_ = false;
  refreshTest();
}

void RulesPage::modeReal() {
  if (readOnly() || !has_draft_) return refreshTest();
  test_real_ = true;
  real_ask_ = true;
  test_panel_->show();
  refreshTest();
}

void RulesPage::realGo() {
  if (!real_ask_ || !test_real_ || readOnly() || !has_draft_) return;
  real_ask_ = false;
  startTest(true);
}

void RulesPage::closeTest() {
  ++test_gen_;  // 진행 중인 시험의 결과는 버린다
  real_ask_ = false;
  test_panel_->hide();
  refreshTest();
}

void RulesPage::startTest(bool real) {
  test_panel_->show();
  test_result_->hide();
  test_panel_->setProperty("testState", QStringLiteral("running"));
  test_panel_->setProperty("testReal", real);
  refreshTest();
  const int gen = ++test_gen_;
  const Rule rule = draft_;
  QPointer<RulesPage> self(this);
  // 판정 결과를 그린다. sent = 동작마다 결과 태그(mock · sent · notSent · skipped · failed), note = 아래 한 줄
  auto show = [self, gen, rule](const TestEvent& ev, const TestResult& res, const QStringList& tags, const QString& note) {
    if (!self || gen != self->test_gen_) return;
    clearBox(self->test_steps_);
    clearBox(self->test_acts_);
    self->test_source_->setText(ev.real ? QStringLiteral("최근 이벤트") : QStringLiteral("가상 이벤트"));
    self->test_event_->setText(testEventText(ev, self->dir_, QTimeZone::systemTimeZone()));
    self->test_event_->setToolTip(QDateTime::fromMSecsSinceEpoch(ev.at_us / 1000).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    self->test_event_->setProperty("real", ev.real);
    QString first_fail;
    for (int i = 0; i < res.steps.size(); ++i) {
      const TestStep& s = res.steps[i];
      if (!s.ok && first_fail.isEmpty()) first_fail = s.label;
      auto* row = new QWidget;
      row->setObjectName(QStringLiteral("S19-05-step-%1").arg(i));
      row->setProperty("ok", s.ok);
      row->setProperty("warn", s.warn);
      auto* h = new QHBoxLayout(row);
      h->setContentsMargins(0, 0, 0, 0);
      h->setSpacing(m::kSpaceMd);
      auto* sym = new SymbolLabel(row);
      sym->setTextFont(ui::uiFont(m::kTextSm));
      sym->set(!s.ok ? QStringLiteral("x-circle-fill") : s.warn ? QStringLiteral("triangle-fill") : QStringLiteral("check-circle-fill"), s.label,
               !s.ok ? QStringLiteral("rect") : s.warn ? QStringLiteral("evt") : QStringLiteral("okt"));
      sym->setTextTone(QStringLiteral("tx"));
      h->addWidget(sym);
      auto* note_l = elided(s.note, row, m::kTextXs + 1, true);
      note_l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      note_l->setObjectName(QStringLiteral("S19-05-step-note-%1").arg(i));
      h->addWidget(note_l, 2);
      self->test_steps_->addWidget(row);
    }
    static const QHash<QString, QString> tag_text = {{QStringLiteral("mock"), QStringLiteral("모의")},
                                                      {QStringLiteral("sent"), QStringLiteral("실행함")},
                                                      {QStringLiteral("notSent"), QStringLiteral("보내지 않음")},
                                                      {QStringLiteral("skipped"), QStringLiteral("실행 안 됨")},
                                                      {QStringLiteral("failed"), QStringLiteral("실패")}};
    for (int i = 0; i < rule.actions.size(); ++i) {
      const Action& a = rule.actions[i];
      const QString tag = tags.value(i, QStringLiteral("mock"));
      auto* row = new QWidget;
      row->setObjectName(QStringLiteral("S19-05-act-%1").arg(i));
      row->setProperty("tag", tag);
      auto* h = new QHBoxLayout(row);
      h->setContentsMargins(0, 0, 0, 0);
      h->setSpacing(m::kSpaceMd);
      auto* n = label(QString::number(i + 1), row, m::kTextXs);
      n->setProperty("role", QStringLiteral("mono"));
      h->addWidget(n);
      h->addWidget(actionTitleWidget(a, rule.priority, self->dir_, row, m::kTextSm, QStringLiteral("S19-05-act-title-%1").arg(i)), 1);
      auto* pill = label(tag_text.value(tag), row, m::kTextXs);
      pill->setObjectName(QStringLiteral("S19-05-act-tag-%1").arg(i));
      pill->setProperty("tag", tag);
      h->addWidget(pill);
      self->test_acts_->addWidget(row);
    }
    if (!res.pass) self->test_verdict_->set(QStringLiteral("x-circle-fill"), QStringLiteral("통과 못 함 · %1").arg(first_fail), QStringLiteral("rect"));
    else if (res.warned) self->test_verdict_->set(QStringLiteral("triangle-fill"), QStringLiteral("통과(무장 조건 제외)"), QStringLiteral("evt"));
    else self->test_verdict_->set(QStringLiteral("check-circle-fill"), QStringLiteral("통과"), QStringLiteral("okt"));
    self->test_verdict_->setProperty("pass", res.pass);
    self->test_note_->setText(note);
    self->test_note_->setVisible(!note.isEmpty());
    self->test_result_->show();
    self->test_panel_->setProperty("testState", QStringLiteral("done"));
    self->refreshTest();
  };
  auto finish = [self, gen, rule, real, show](const json& events) {
    if (!self || gen != self->test_gen_) return;
    const TestEvent ev = pickTestEvent(rule, events, self->dir_, self->now());
    const TestResult res = dryRun(rule, ev, self->dir_, QTimeZone::systemTimeZone());
    const qsizetype n = rule.actions.size();
    if (!res.pass) return show(ev, res, QStringList(n, QStringLiteral("skipped")), QString());
    if (!real || !self->deps_.rest) return show(ev, res, QStringList(n, QStringLiteral("mock")), QString());
    // 실제 출력 포함 — 서버가 동작을 실제로 실행한다(감사 '시험'). 서버에 API 가 없으면 보내지 않았다고 보인다.
    json body = {{"rule", ruleToJson(rule)},
                 {"event", {{"type", ss(ev.type)}, {"camera_id", ss(ev.camera)}, {"start_us", ev.at_us}}},
                 {"real", true}};
    // 서버는 객체 조건을 event.data.object 로 본다(routes_event_rules · rule_engine)
    if (!ev.object.isEmpty()) body["event"]["data"] = {{"object", ss(ev.object)}};
    self->deps_.rest->post(kTestEndpoint, body, [self, gen, ev, res, n, show](net::ApiResult r) {
      if (!self || gen != self->test_gen_) return;
      if (!r.ok) {
        const QString why = failText(r, QStringLiteral("POST /api/v1/event-rules/test"));
        return show(ev, res, QStringList(n, QStringLiteral("notSent")), QStringLiteral("%1 — 실제 출력은 보내지 않았습니다").arg(why));
      }
      QStringList tags(n, QStringLiteral("sent"));
      if (auto it = r.body.find("actions"); r.body.is_object() && it != r.body.end() && it->is_array())
        for (qsizetype i = 0; i < n && i < static_cast<qsizetype>(it->size()); ++i) {
          const json& a = (*it)[static_cast<size_t>(i)];
          if (a.is_object() && a.contains("ok") && a["ok"].is_boolean() && !a["ok"].get<bool>()) tags[i] = QStringLiteral("failed");
        }
      show(ev, res, tags, tags.contains(QStringLiteral("failed")) ? QStringLiteral("실패한 동작은 상태 화면(S18)과 감사 로그에 남습니다") : QString());
    });
  };
  if (!deps_.rest) return finish(json());
  // 최근 이벤트가 없거나 못 받으면(권한 · 서버 오류) 가상 이벤트로 시험한다
  deps_.rest->get(QStringLiteral("/api/v1/events?limit=%1").arg(kTestEvents),
                  [finish](net::ApiResult r) { finish(r.ok ? r.body : json()); });
}

}  // namespace nvr::client::screens::rules
