#include "screens/live/alarm_memo.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

using nlohmann::json;
namespace m = ui::metrics;

namespace {

const char* const kResults[][2] = {{"done", "조치 완료"}, {"false", "오경보"}, {"handover", "인계"}};

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

}  // namespace

AlarmMemoDialog::AlarmMemoDialog(net::RestClient* rest, const LiveEvent& ev, const QString& camera_name, QWidget* parent)
    : QDialog(parent), rest_(rest), ev_(ev), results_(new QButtonGroup(this)), memo_(new QPlainTextEdit(this)),
      error_(new QLabel(this)), error_icon_(new QLabel(this)), error_row_(new QWidget(this)),
      done_(ui::kit::primaryButton(QStringLiteral("확인 기록"), this)) {
  setObjectName(QStringLiteral("S1-19"));
  setWindowTitle(QStringLiteral("알람 조치"));
  setAccessibleName(QStringLiteral("알람 조치"));
  setModal(true);
  setAttribute(Qt::WA_StyledBackground);
  setFixedWidth(m::kDialogSmall + m::kSpaceLg * 2);  // 캔버스 420 — 대화 상자 작은 폭(400) + 안쪽 여백
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceXl);
  box->setSpacing(m::kSpaceLg);

  // 머리: ◆ 알람 조치 ? … ✕
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* sym = new QLabel(this);
  sym->setObjectName(QStringLiteral("S1-19-symbol"));
  sym->setPixmap(ui::iconPixmap(QStringLiteral("diamond-fill"), m::kIcon, token("rect"), devicePixelRatioF()));
  auto* title = new QLabel(QStringLiteral("알람 조치"), this);
  title->setFont(ui::uiFont(m::kTextMd - 1, QFont::DemiBold));
  head->addWidget(sym);
  head->addWidget(title);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S1-19 알람 조치 메모"),
      QStringLiteral("알람에 연결된 이벤트는 메모 없이 확인할 수 없습니다. 메모와 결과는 알람 콘솔(S16) 처리 기록과 같은 곳에 "
                     "남습니다."),
      QStringLiteral("정보 이벤트(모션 · 라인 통과 등)는 [확인] 한 번으로 끝납니다. 조치 완료 · 오경보는 POST "
                     "/api/v1/alarms/{id}/resolve, 인계는 POST /api/v1/handovers 로 남깁니다. 알람 API 가 아직 없는 서버에서는 "
                     "이벤트 확인(메모 포함)으로 남깁니다. 처리 뒤 원래 화면으로 돌아갑니다."),
      this));
  head->addStretch(1);
  QToolButton* close = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("닫기"), this, ui::kit::IconSize::Small);
  close->setObjectName(QStringLiteral("S1-19-close"));
  connect(close, &QToolButton::clicked, this, &QDialog::reject);
  head->addWidget(close);
  box->addLayout(head);

  // 시각 · 유형 · 카메라
  auto* info = new QHBoxLayout;
  info->setSpacing(m::kSpaceMd);
  auto* time = new QLabel(ui::kit::formatTime(ev.at_us, ui::kit::TimeFormat::Time), this);
  time->setObjectName(QStringLiteral("S1-19-time"));
  time->setFont(ui::monoFont(m::kTextSm));
  auto* type = new QLabel(eventTypeName(ev.type), this);
  type->setObjectName(QStringLiteral("S1-19-type"));
  type->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  auto* cam = new QLabel(camera_name, this);
  cam->setObjectName(QStringLiteral("S1-19-camera"));
  cam->setFont(ui::uiFont(m::kTextSm));
  info->addWidget(time);
  info->addWidget(type);
  info->addWidget(cam, 1);
  box->addLayout(info);

  // 결과 — 세그먼트(하나만 고름)
  auto* rlabel = new QLabel(QStringLiteral("결과"), this);
  rlabel->setProperty("role", "label");
  rlabel->setFont(ui::uiFont(m::kTextSm));
  box->addWidget(rlabel);
  auto* seg = new QWidget(this);
  seg->setObjectName(QStringLiteral("S1-19-results"));
  seg->setAttribute(Qt::WA_StyledBackground);
  auto* sbox = new QHBoxLayout(seg);
  sbox->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  sbox->setSpacing(m::kSpace2xs);
  for (const auto& [id, label] : kResults) {
    auto* b = new QPushButton(QString::fromUtf8(label), seg);
    b->setObjectName(QStringLiteral("S1-19-result-") + QLatin1StringView(id));
    b->setProperty("segment", true);
    b->setProperty("result", QString::fromLatin1(id));
    b->setCheckable(true);
    results_->addButton(b);
    sbox->addWidget(b, 1);
  }
  rlabel->setBuddy(seg);
  results_->buttons().first()->setChecked(true);
  box->addWidget(seg);

  // 조치 메모(필수)
  auto* mlabel = new QLabel(QStringLiteral("조치 메모 (필수)"), this);
  mlabel->setProperty("role", "label");
  mlabel->setFont(ui::uiFont(m::kTextSm));
  mlabel->setBuddy(memo_);
  box->addWidget(mlabel);
  memo_->setObjectName(QStringLiteral("S1-19-memo"));
  memo_->setAccessibleName(QStringLiteral("조치 메모, 필수"));
  memo_->setPlaceholderText(QStringLiteral("예: 현장 확인 — 스위치 포트 불량, 시설팀 접수"));
  memo_->setTabChangesFocus(true);
  memo_->setFixedHeight(m::kRow * 3);
  box->addWidget(memo_);
  auto* ebox = new QHBoxLayout(error_row_);
  ebox->setContentsMargins(0, 0, 0, 0);
  ebox->setSpacing(m::kSpaceXs);
  error_icon_->setPixmap(ui::iconPixmap(QStringLiteral("x-circle-fill"), m::kIconXs, token("rect"), devicePixelRatioF()));
  error_->setObjectName(QStringLiteral("S1-19-error"));
  error_->setFont(ui::uiFont(m::kTextSm));
  error_->setWordWrap(true);
  ebox->addWidget(error_icon_, 0, Qt::AlignTop);
  ebox->addWidget(error_, 1);
  error_row_->hide();
  box->addWidget(error_row_);
  connect(memo_, &QPlainTextEdit::textChanged, this, [this] {
    if (!memo_->toPlainText().trimmed().isEmpty() && error_->property("kind").toString() == QLatin1String("memo"))
      error_row_->hide();
  });

  // 아래 줄: [알람 콘솔에서 열기] … [취소] [확인 기록]
  auto* foot = new QHBoxLayout;
  foot->setSpacing(m::kSpaceSm);
  QPushButton* console = ui::kit::ghostButton(QStringLiteral("알람 콘솔에서 열기"), this);
  console->setObjectName(QStringLiteral("S1-19-console"));
  connect(console, &QPushButton::clicked, this, [this] {
    emit consoleRequested(ev_);
    reject();
  });
  QPushButton* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), this);
  cancel->setObjectName(QStringLiteral("S1-19-cancel"));
  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  done_->setObjectName(QStringLiteral("S1-19-done"));
  done_->setDefault(true);
  connect(done_, &QPushButton::clicked, this, &AlarmMemoDialog::submit);
  foot->addWidget(console);
  foot->addStretch(1);
  foot->addWidget(cancel);
  foot->addWidget(done_);
  box->addLayout(foot);

  ui::kit::setThemedStyle(this, QStringLiteral("#S1-19 { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: {{r-xl}}; }"
                                               " #S1-19-type, #S1-19-error { color: {{rect}}; }"
                                               " #S1-19 QLabel[role=\"label\"] { color: {{tx2}}; }"
                                               " #S1-19-results { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: {{r-md}}; }"
                                               " #S1-19-results QPushButton { border: 0; border-radius: {{r-sm}}; padding: 0 {{p-btn}}; min-height: {{h-ctl-sm}};"
                                               "   background: transparent; color: {{tx3}}; }"
                                               " #S1-19-results QPushButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"));
  memo_->setFocus();
  refreshButtons();
}

QString AlarmMemoDialog::result() const {
  QAbstractButton* b = results_->checkedButton();
  return b ? b->property("result").toString() : QString();
}

void AlarmMemoDialog::setResult(const QString& result) {
  for (QAbstractButton* b : results_->buttons())
    if (b->property("result").toString() == result) b->setChecked(true);
}

void AlarmMemoDialog::setMemo(const QString& memo) { memo_->setPlainText(memo); }

void AlarmMemoDialog::setSwitching(bool switching) {
  switching_ = switching;
  refreshButtons();
}

QString AlarmMemoDialog::errorText() const { return error_row_->isHidden() ? QString() : error_->text(); }

void AlarmMemoDialog::refreshButtons() {
  done_->setEnabled(!busy_ && !switching_);
  done_->setToolTip(switching_ ? QStringLiteral("서버 전환 중 — 전환 뒤 기록") : QStringLiteral("조치 메모와 결과를 기록"));
  if (switching_) {
    error_->setProperty("kind", QStringLiteral("switching"));
    error_->setText(QStringLiteral("서버 전환 중 — 전환이 끝나면 기록할 수 있습니다"));
    error_row_->show();
  } else if (error_->property("kind").toString() == QLatin1String("switching")) {
    error_row_->hide();
  }
}

void AlarmMemoDialog::fail(const QString& text) {
  busy_ = false;
  error_->setProperty("kind", QStringLiteral("send"));
  error_->setText(text);
  error_row_->show();
  refreshButtons();
}

void AlarmMemoDialog::submit() {
  if (busy_ || switching_) return;
  const QString memo = memo_->toPlainText().trimmed();
  if (memo.isEmpty()) {
    error_->setProperty("kind", QStringLiteral("memo"));
    error_->setText(QStringLiteral("조치 메모를 입력해야 기록할 수 있습니다"));
    error_row_->show();
    memo_->setFocus();
    return;
  }
  if (!rest_) return fail(QStringLiteral("서버에 연결되어 있지 않습니다 — 다시 시도"));
  busy_ = true;
  refreshButtons();
  error_row_->hide();
  const QString r = result();
  if (r == QLatin1String("handover")) {
    send(QStringLiteral("/api/v1/handovers"), {{"memo", ss(memo)}, {"alarm_ids", json::array({ss(ev_.alarm)})}}, false);
    return;
  }
  json body = {{"memo", ss(memo)}};
  if (r == QLatin1String("false")) body["result"] = "false_alarm";
  send(QStringLiteral("/api/v1/alarms/%1/resolve").arg(ev_.alarm), body, true);
}

void AlarmMemoDialog::send(const QString& path, const json& body, bool fallback) {
  QPointer<AlarmMemoDialog> self(this);
  rest_->post(path, body, [self, path, body, fallback](net::ApiResult r) {
    if (!self) return;
    if (r.ok) return self->finish();
    switch (ui::kit::classifyProbe(r)) {
      case ui::kit::Probe::ServerPending:
        if (fallback)  // 알람 API 가 아직 없다 — 이벤트 확인(메모)으로 같은 기록을 남긴다
          return self->send(QStringLiteral("/api/v1/events/%1/ack").arg(self->ev_.id), {{"memo", body.value("memo", "")}}, false);
        return self->fail(QStringLiteral("서버 준비 중 — %1 이 아직 없습니다").arg(path));
      case ui::kit::Probe::NoPermission: return self->fail(QStringLiteral("권한: EVENT 필요"));
      default:
        return self->fail(QStringLiteral("기록하지 못했습니다(%1) — 메모는 그대로 두었습니다. 다시 시도하세요")
                              .arg(r.error.message.isEmpty() ? QString::number(r.error.http_status) : r.error.message));
    }
  });
}

void AlarmMemoDialog::finish() {
  busy_ = false;
  emit recorded(ev_.id, result());
  accept();
}

}  // namespace nvr::client::screens::live
