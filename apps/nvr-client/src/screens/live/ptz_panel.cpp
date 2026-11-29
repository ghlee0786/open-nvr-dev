#include "screens/live/ptz_panel.h"

#include <tuple>

#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

using nlohmann::json;
namespace m = ui::metrics;

PtzPanel::PtzPanel(net::RestClient* rest, QWidget* parent)
    : QWidget(parent), rest_(rest), name_(new QLabel(this)), controller_(new QLabel), limits_(new QLabel), state_(new ui::kit::ScreenState),
      presets_(new QComboBox), repeat_(new QTimer(this)) {
  repeat_->setInterval(800);  // 서버 이동은 1초 — 끊기지 않게 그 전에 다시
  setObjectName(QStringLiteral("S1-15"));
  setAttribute(Qt::WA_StyledBackground);
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);

  auto* head = new QHBoxLayout;
  head->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceMd, m::kSpaceSm);
  head->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("PTZ"), this);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  name_->setObjectName(QStringLiteral("S1-15-camera"));
  name_->setFont(ui::uiFont(m::kTextSm));
  head->addWidget(title);
  head->addWidget(name_, 1);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("PTZ 제어"),
      QStringLiteral("방향 버튼으로 움직이고, 줌 · 프리셋으로 위치를 바꿉니다. 다른 사용자가 더 높은 우선순위로 제어 중이면 "
                     "잠깁니다."),
      QStringLiteral("숫자패드 8 · 2 · 4 · 6 = 팬/틸트, + − = 줌, P 다음 숫자 = 프리셋. 조작은 모두 감사 로그에 남고, 허용 범위 "
                     "밖으로는 움직이지 않습니다."),
      this));
  box->addLayout(head);

  auto* body = new QWidget;
  auto* bbox = new QVBoxLayout(body);
  bbox->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, m::kSpaceLg);
  bbox->setSpacing(m::kSpaceSm);
  auto* controls = new QWidget(body);
  controls->setObjectName(QStringLiteral("S1-15-controls"));
  auto* cbox = new QHBoxLayout(controls);
  cbox->setContentsMargins(0, 0, 0, 0);
  cbox->setSpacing(14);
  auto* pad = new QGridLayout;
  pad->setSpacing(3);
  // 캔버스 pad: 30×30 보조 버튼(b i) 3×3, 가운데 홈
  const auto arrow = [&](const char* id, const QString& text, const QString& name, int r, int c, auto fn) {
    auto* b = new QToolButton(controls);
    b->setObjectName(QStringLiteral("S1-15-") + QLatin1StringView(id));
    b->setProperty("ptzPad", true);
    b->setText(text);
    b->setAccessibleName(name);
    b->setToolTip(name);
    b->setFixedSize(30, 30);
    fn(b);
    pad->addWidget(b, r, c);
  };
  for (int i = 0; i < 3; ++i) {
    pad->setRowMinimumHeight(i, 30);
    pad->setColumnMinimumWidth(i, 30);
  }
  arrow("up", QStringLiteral("▲"), QStringLiteral("위"), 0, 1, [this](QToolButton* b) { holdWhilePressed(b, "move", 0, 1, 0); });
  arrow("left", QStringLiteral("◀"), QStringLiteral("왼쪽"), 1, 0, [this](QToolButton* b) { holdWhilePressed(b, "move", -1, 0, 0); });
  arrow("home", QStringLiteral("홈"), QStringLiteral("홈"), 1, 1,
        [this](QToolButton* b) { connect(b, &QToolButton::clicked, this, [this] { send("home", 0, 0, 0); }); });
  arrow("right", QStringLiteral("▶"), QStringLiteral("오른쪽"), 1, 2, [this](QToolButton* b) { holdWhilePressed(b, "move", 1, 0, 0); });
  arrow("down", QStringLiteral("▼"), QStringLiteral("아래"), 2, 1, [this](QToolButton* b) { holdWhilePressed(b, "move", 0, -1, 0); });
  cbox->addLayout(pad);
  auto* right = new QVBoxLayout;
  right->setSpacing(m::kSpaceSm);
  auto* zoom = new QHBoxLayout;
  zoom->setSpacing(m::kSpaceXs);
  for (auto [id, text, z] : {std::tuple{"zoom-in", "줌 +", 1.0}, std::tuple{"zoom-out", "줌 −", -1.0}}) {
    QPushButton* b = ui::kit::secondaryButton(QString::fromUtf8(text), controls);
    b->setObjectName(QStringLiteral("S1-15-") + QLatin1StringView(id));
    holdWhilePressed(b, "zoom", 0, 0, z);
    zoom->addWidget(b, 1);
  }
  right->addLayout(zoom);
  presets_->setParent(controls);
  presets_->setObjectName(QStringLiteral("S1-15-preset"));
  presets_->setAccessibleName(QStringLiteral("프리셋"));
  connect(presets_, &QComboBox::activated, this, [this](int i) {
    if (i >= 0) send("preset", 0, 0, 0, presets_->itemData(i).toString());
  });
  right->addWidget(presets_);
  cbox->addLayout(right, 1);
  bbox->addWidget(controls);
  // "제어 중: 누구"(S1-15) — 서버가 알려 준 지금 제어자. 더 높은 우선순위가 쥐고 있으면 잠김.
  controller_->setParent(body);
  controller_->setObjectName(QStringLiteral("S1-15-controller"));
  controller_->setFont(ui::uiFont(m::kTextXs));
  bbox->addWidget(controller_);
  limits_->setParent(body);
  limits_->setObjectName(QStringLiteral("S1-15-limits"));
  limits_->setFont(ui::uiFont(m::kTextXs));
  limits_->setWordWrap(true);
  bbox->addWidget(limits_);

  state_->setObjectName(QStringLiteral("S1-15-state"));
  state_->setContent(body);
  box->addWidget(state_);
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &PtzPanel::probe);
  ui::kit::setThemedStyle(this, QStringLiteral("#S1-15 { background: {{pn}}; border-top: 1px solid {{ln}}; }"
                                               " #S1-15-camera, #S1-15-controller, #S1-15-limits { color: {{tx3}}; }"
                                               " #S1-15-controller[locked=\"true\"] { color: {{evt}}; }"
                                               " QToolButton[ptzPad=\"true\"] { background: {{pn}}; color: {{tx}};"
                                               "   border: 1px solid {{ln2}}; border-radius: {{r-md}}; padding: 0; }"
                                               " QToolButton[ptzPad=\"true\"]:hover { background: {{rs}}; }"
                                               " QToolButton[ptzPad=\"true\"]:disabled { color: {{tx4}}; }"
                                               " QToolButton#S1-15-home { font-size: 10px; }"));
  setController({}, false);
  setCamera({}, {});
}

void PtzPanel::setController(const QString& user, bool locked) {
  // 전환 중에는 보류 글을 둔다(다른 칸을 골라 probe 가 성공해도 — t183 c788 리뷰 MINOR 1)
  if (switching_) controller_->setText(QStringLiteral("전환 중 · 조작 보류"));
  else controller_->setText(QStringLiteral("제어 중: ") + (user.isEmpty() ? QStringLiteral("없음") : user) +
                       (locked ? QStringLiteral(" · 잠김") : QString()));
  controller_->setProperty("locked", locked);
  ui::kit::repolish(controller_);
  if (QWidget* c = findChild<QWidget*>(QStringLiteral("S1-15-controls"))) c->setEnabled(!locked && !switching_);
}

void PtzPanel::setSwitching(bool on) {
  if (on == switching_) return;
  switching_ = on;
  if (on) {
    // 끊긴 노드에 쌓지 않는다 — stop 도 보내지 않는다(서버 이동은 1초 Timeout 으로 저절로 멈춘다)
    repeat_->stop();
    controller_->setText(QStringLiteral("전환 중 · 조작 보류"));
    if (QWidget* c = findChild<QWidget*>(QStringLiteral("S1-15-controls"))) c->setEnabled(false);
    return;
  }
  if (camera_.isEmpty()) return setController({}, false);
  probe();  // 새 노드의 제어자 · 제한
}

void PtzPanel::setCamera(const QString& camera, const QString& name) {
  if (camera == camera_ && !camera.isEmpty()) return;
  repeat_->stop();  // 다른 카메라 — 앞 카메라 이동 다시 보내기를 멈춘다(앞 카메라는 1초 안에 스스로 멈춘다)
  camera_ = camera;
  name_->setText(name);
  if (camera.isEmpty()) {
    state_->showEmpty(QStringLiteral("고른 카메라가 없다"), QStringLiteral("PTZ 카메라 칸을 누르면 여기서 움직인다"));
    return;
  }
  probe();
}

void PtzPanel::probe() {
  if (!rest_ || camera_.isEmpty()) return;
  state_->showLoading();
  QPointer<PtzPanel> self(this);
  const QString camera = camera_;
  ui::kit::featureProbe(rest_, path(camera), this, [self, camera](ui::kit::Probe p, const net::ApiResult& r) {
    if (!self || self->camera_ != camera) return;  // 그사이 다른 칸을 골랐다
    if (!ui::kit::applyProbe(self->state_, p, r, {QStringLiteral("GET ") + path(QStringLiteral("{id}")),
                                                  QStringLiteral("POST ") + path(QStringLiteral("{id}"))},
                             QStringLiteral("PTZ")))
      return;
    // 서버 판정(onvif/ptz.cpp supported — PTZ 서비스 · 노드)이 false 면 조작부 대신 알린다 — 보내 봐야 400 unsupported
    if (r.body.is_object() && r.body.contains("supported") && r.body["supported"].is_boolean() && !r.body["supported"].get<bool>()) {
      self->unsupported_ = true;
      self->state_->showEmpty(QStringLiteral("PTZ 를 지원하지 않는 카메라다"),
                              QStringLiteral("카메라 조사에서 PTZ 서비스 · 노드를 찾지 못했다"));
      return;
    }
    self->unsupported_ = false;
    self->presets_->clear();
    if (auto it = r.body.find("presets"); r.body.is_object() && it != r.body.end() && it->is_array())
      for (const json& item : *it) {
        if (!item.is_object()) continue;
        const QString token = item.contains("token") && item["token"].is_string() ? qs(item["token"].get<std::string>()) : QString();
        const QString name = item.contains("name") && item["name"].is_string() ? qs(item["name"].get<std::string>()) : token;
        if (!token.isEmpty()) self->presets_->addItem(name, token);
      }
    self->presets_->setEnabled(self->presets_->count() > 0);
    // controller: {user, priority} | null · locked: 다른 사용자가 더 높은 우선순위로 제어 중
    QString user;
    if (auto it = r.body.find("controller"); r.body.is_object() && it != r.body.end() && it->is_object())
      if (auto u = it->find("user"); u != it->end() && u->is_string()) user = qs(u->get<std::string>());
    const bool locked = r.body.is_object() && r.body.value("locked", false);
    self->setController(user, locked);
    self->showLimits(r.body.is_object() ? r.body.value("limits", json()) : json());
    self->state_->showReady();
  });
}

void PtzPanel::showLimits(const json& lim) {
  QStringList parts;
  bool narrowed = false;  // 범위나 허용 프리셋을 좁혔다(서버 home_not_allowed 규칙)
  if (lim.is_object()) {
    // 서버는 저장할 때 늘 pan · tilt 를 채운다(normalizePtzLimits) — 기본 범위(끝까지)와 다를 때만 좁힌 것(서버 rangeLimited 와 같게)
    for (auto [key, label, full] : {std::tuple{"pan", "팬", 180}, std::tuple{"tilt", "틸트", 90}}) {
      const json& r = lim.value(key, json());
      if (!r.is_array() || r.size() != 2 || !r[0].is_number() || !r[1].is_number()) continue;
      if (r[0].get<int>() <= -full && r[1].get<int>() >= full) continue;
      parts << QStringLiteral("%1 %2~%3°").arg(QString::fromUtf8(label)).arg(r[0].get<int>()).arg(r[1].get<int>());
      narrowed = true;
    }
    if (const json& p = lim.value("presets", json()); p.is_array()) {
      parts << (p.empty() ? QStringLiteral("프리셋 이동 금지") : QStringLiteral("허용 프리셋 %1개").arg(static_cast<int>(p.size())));
      narrowed = true;
    }
  }
  const json home = lim.is_object() ? lim.value("home_preset", json()) : json();
  QToolButton* homeBtn = findChild<QToolButton*>(QStringLiteral("S1-15-home"));
  if (home.is_string() && !home.get<std::string>().empty()) {
    const QString token = qs(home.get<std::string>());
    const int i = presets_->findData(token);
    parts << QStringLiteral("홈 = ") + (i >= 0 ? presets_->itemText(i) : token);
    narrowed = false;
  } else if (narrowed) {
    parts << QStringLiteral("홈 막힘");
  }
  if (homeBtn) homeBtn->setEnabled(!narrowed);
  limits_->setText(QStringLiteral("제한: ") + parts.join(QStringLiteral(" · ")));
  limits_->setVisible(!parts.isEmpty());
}

void PtzPanel::holdWhilePressed(QAbstractButton* b, const char* action, double pan, double tilt, double zoom) {
  connect(b, &QAbstractButton::pressed, this, [this, action, pan, tilt, zoom] {
    send(action, pan, tilt, zoom);
    repeat_->disconnect();
    connect(repeat_, &QTimer::timeout, this, [this, action, pan, tilt, zoom] { send(action, pan, tilt, zoom); });
    repeat_->start();
  });
  connect(b, &QAbstractButton::released, this, &PtzPanel::release);
}

void PtzPanel::release() {
  if (!repeat_->isActive()) return;
  repeat_->stop();
  send("stop", 0, 0, 0);
}

void PtzPanel::send(const char* action, double pan, double tilt, double zoom, const QString& preset) {
  if (!rest_ || camera_.isEmpty() || unsupported_) return;
  json body = {{"action", action}};
  if (pan != 0 || tilt != 0) body.update({{"pan", pan}, {"tilt", tilt}});
  if (zoom != 0) body["zoom"] = zoom;
  if (!preset.isEmpty()) body["preset"] = ss(preset);
  QPointer<PtzPanel> self(this);
  rest_->post(path(camera_), body, [self](net::ApiResult r) {
    if (!self || r.ok) return;
    const ui::kit::Probe p = ui::kit::classifyProbe(r);
    // 제한 위반(403 + details.reason — preset_not_allowed · home_not_allowed · move_not_allowed)은 권한 문제가 아니다 — 서버 사유 글
    const nlohmann::json& err = r.body.is_object() ? r.body.value("error", nlohmann::json::object()) : nlohmann::json::object();
    const nlohmann::json details = err.is_object() ? err.value("details", nlohmann::json::object()) : nlohmann::json::object();
    if (r.status == 403 && details.is_object() && details.contains("reason"))
      return emit self->notice(QStringLiteral("PTZ — ") + r.error.message);
    // [홈] 을 카메라가 거절 — 홈 위치가 없다(ONVIF ter:NoHomePosition, 서버 502 camera_failed · reason no_home_position)
    if (details.is_object() && details.value("reason", std::string()) == "no_home_position")
      return emit self->notice(
          QStringLiteral("이 카메라에 홈 위치가 없습니다 — 관리자가 카메라 설정 「PTZ · 마스킹」 의 「홈 복귀」 프리셋을 정하면 그 프리셋으로 갑니다"));
    // 다른 사람이 쥐고 있다(409 conflict{controller}) — 제어 중 · 잠김
    if (r.status == 409 && details.is_object() && details.value("controller", json()).is_object()) {
      const json& c = details["controller"];
      self->repeat_->stop();  // 다시 보내지 않는다(stop 도 같은 409)
      self->setController(c.contains("user") && c["user"].is_string() ? qs(c["user"].get<std::string>()) : QString(), true);
      return emit self->notice(QStringLiteral("PTZ — ") + r.error.message);
    }
    emit self->notice(p == ui::kit::Probe::NoPermission ? QStringLiteral("권한: PTZ 필요")
                      : p == ui::kit::Probe::ServerPending ? QStringLiteral("서버 준비 중 — PTZ 조작")
                                                          : QStringLiteral("PTZ 조작 실패 — ") + r.error.message);
  });
}

}  // namespace nvr::client::screens::live
