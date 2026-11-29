#include "screens/live/live_status.h"

#include <algorithm>

#include <QHBoxLayout>
#include <QLabel>

#include "common/json_util.h"
#include "ui/icons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

using nlohmann::json;
namespace m = ui::metrics;

namespace {

QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return j.is_object() && it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

double jnum(const json& j, const char* key) {
  auto it = j.find(key);
  return j.is_object() && it != j.end() && it->is_number() ? it->get<double>() : -1;
}

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

// 고정폭 값(캔버스 .mono · 글자색 tx) — 표시줄 글자 하나 안에서 값만 다르게
QString mono(const QString& text) {
  return QStringLiteral("<span style=\"font-family:'IBM Plex Mono','Consolas'; color:%1\">%2</span>")
      .arg(token("tx").name(), text.toHtmlEscaped());
}

}  // namespace

LiveStatusBar::LiveStatusBar(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S1-16"));
  auto* box = new QHBoxLayout(this);
  box->setContentsMargins(m::kSpaceLg, 0, m::kSpaceMd, 0);
  box->setSpacing(m::kSpaceXl);
  node_item_ = addItem("node");
  peer_item_ = addItem("peer");
  connected_ = addItem("connected");
  recording_ = addItem("recording");
  storage_ = addItem("storage");
  decoder_ = addItem("decoder");
  crypto_ = addItem("crypto");
  recording_.text->setToolTip(QStringLiteral("최근 세그먼트를 실제로 닫은(녹화 중) 카메라 수 / 전체 카메라 수"));
  ui::kit::setThemedStyle(this, QStringLiteral("#S1-16 QLabel { color: {{tx3}}; padding: 0; font-size: {{t-xs}}; }"));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &LiveStatusBar::refreshTexts);
  refreshTexts();
}

LiveStatusBar::Item LiveStatusBar::addItem(const char* id) {
  auto* w = new QWidget(this);
  auto* h = new QHBoxLayout(w);
  h->setContentsMargins(0, 0, 0, 0);
  h->setSpacing(m::kSpaceXs);
  auto* icon = new QLabel(w);
  icon->setObjectName(QStringLiteral("S1-16-%1-icon").arg(QLatin1StringView(id)));
  icon->setFixedSize(m::kIconXs, m::kIconXs);
  auto* text = new QLabel(w);
  text->setObjectName(QStringLiteral("S1-16-") + QLatin1StringView(id));
  text->setTextFormat(Qt::RichText);
  text->setFont(ui::uiFont(m::kTextXs));
  h->addWidget(icon);
  h->addWidget(text);
  static_cast<QHBoxLayout*>(layout())->addWidget(w);
  return {w, icon, text};
}

void LiveStatusBar::setItem(const Item& item, const QString& icon, const char* icon_token, const QString& rich,
                            const char* text_token) {
  item.icon->setVisible(!icon.isEmpty());
  if (!icon.isEmpty()) item.icon->setPixmap(ui::iconPixmap(icon, m::kIconXs, token(icon_token), devicePixelRatioF()));
  item.text->setText(text_token ? QStringLiteral("<span style=\"color:%1\">%2</span>").arg(token(text_token).name(), rich) : rich);
  item.box->setVisible(!rich.isEmpty());
}

void LiveStatusBar::setNode(const QString& node) {
  if (node_ == node) return;
  node_ = node;
  refreshTexts();
}

void LiveStatusBar::setPeer(const QString& node, const QString& role) {
  if (peer_ == node && peer_role_ == role) return;
  peer_ = node;
  peer_role_ = role;
  refreshTexts();
}

void LiveStatusBar::setHealth(const json& health) {
  health_ = health;
  refreshTexts();
}

void LiveStatusBar::setTiles(int placed, int live, int hw, int sw) {
  if (placed == placed_ && live == live_ && hw == hw_ && sw == sw_) return;
  placed_ = placed;
  live_ = live;
  hw_ = hw;
  sw_ = sw;
  refreshTexts();
}

void LiveStatusBar::setFailover(const QString& state, const QString& target) {
  if (state == QLatin1String("switching") && failover_ != state) {
    from_ = node_;  // 전환이 시작될 때 붙어 있던 노드
    target_.clear();
  }
  failover_ = state;
  if (!target.isEmpty()) target_ = target;
  refreshTexts();
}

void LiveStatusBar::refreshTexts() {
  const QString role = jstr(health_, "role");
  const auto esc = [](const QString& s) { return s.toHtmlEscaped(); };
  const QString name = esc(node_.isEmpty() ? QStringLiteral("노드") : node_);
  const QString from = esc(from_.isEmpty() ? QStringLiteral("이전 노드") : from_);
  const QString to = esc(!target_.isEmpty() ? target_ : !peer_.isEmpty() ? peer_ : QStringLiteral("다른 노드"));

  // 노드 — 평상 · 전환 중 · 전환됨(캔버스 nodeTx)
  if (failover_ == QLatin1String("switching")) {
    setItem(node_item_, QStringLiteral("x-circle-fill"), "rect", from + QStringLiteral(" 응답 없음"), "rect");
    setItem(peer_item_, QStringLiteral("arrows-clockwise"), "evt", to + QStringLiteral(" 승격 중"), "evt");
  } else if (failover_ == QLatin1String("done") && from != to) {
    setItem(node_item_, QStringLiteral("x-circle-fill"), "rect", from + QStringLiteral(" 끊김"), "rect");
    setItem(peer_item_, QStringLiteral("record-fill"), "okt", to + QStringLiteral(" Active"), "okt");
  } else {
    if (role.isEmpty())
      setItem(node_item_, QStringLiteral("record-fill"), "tx4", name, nullptr);
    else if (role == QLatin1String("active"))
      setItem(node_item_, QStringLiteral("record-fill"), "okt", name + QStringLiteral(" Active"), "okt");
    else
      setItem(node_item_, QStringLiteral("record-fill"), "tx3", name + QStringLiteral(" Standby"), "tx3");
    // 복제 지연(설계 S1-16 "노드(Active/Standby · 복제 지연)") — health.replication.lag_ms 가 있으면 Standby 뒤에
    QString lag;
    if (auto it = health_.find("replication"); health_.is_object() && it != health_.end() && it->is_object())
      if (const double ms = jnum(*it, "lag_ms"); ms >= 0)
        lag = QStringLiteral(" · 지연 %1초").arg(QString::number(ms / 1000.0, 'f', ms < 10000 ? 1 : 0));
    if (peer_.isEmpty())
      setItem(peer_item_, {}, "tx3", {}, nullptr);
    else if (peer_role_ == QLatin1String("active"))
      setItem(peer_item_, QStringLiteral("record-fill"), "okt", esc(peer_) + QStringLiteral(" Active"), "okt");
    else
      setItem(peer_item_, QStringLiteral("record-fill"), "tx3", esc(peer_) + QStringLiteral(" Standby") + lag, "tx3");
  }

  // 연결 n/N — 서버가 셈(health.camera_states.online / cameras, 캔버스 46/48)을 주면 그것, 없으면 이 화면 타일(영상이 들어오는 칸 / 놓인 칸).
  // connected 는 옛 이름(서버는 camera_states 를 낸다 — routes_system.cpp)
  double connected = jnum(health_, "connected");
  if (auto it = health_.find("camera_states"); health_.is_object() && it != health_.end() && it->is_object())
    if (const double online = jnum(*it, "online"); online >= 0) connected = online;
  const double total = jnum(health_, "cameras");
  const bool server_count = connected >= 0 && total >= 0;
  setItem(connected_, {}, "tx3",
          QStringLiteral("연결 ") + mono(server_count ? QStringLiteral("%1/%2").arg(static_cast<int>(connected)).arg(static_cast<int>(total))
                                                     : QStringLiteral("%1/%2").arg(live_).arg(placed_)),
          nullptr);
  connected_.text->setToolTip(server_count ? QStringLiteral("영상이 들어오는 카메라 수 / 전체 카메라 수(서버)")
                                           : QStringLiteral("이 화면 타일 중 영상이 들어오는 수 / 카메라가 놓인 칸 수"));
  const double cams = jnum(health_, "cameras"), rec = jnum(health_, "recording");
  setItem(recording_, {}, "tx3",
          QStringLiteral("녹화 ") + mono(cams < 0 || rec < 0 ? QStringLiteral("—") : QStringLiteral("%1/%2").arg(static_cast<int>(rec)).arg(static_cast<int>(cams))),
          nullptr);

  // 저장 — 가장 찬 볼륨이 70% 이상이면 ▲ 주의, 90% 이상이면 ◆ 위험(디자인 시스템 3절). 그 아래면 숨긴다.
  double worst = -1, retention = jnum(health_, "retention_days");
  QString vol;
  if (auto it = health_.find("volumes"); health_.is_object() && it != health_.end() && it->is_array())
    for (const json& v : *it) {
      double pct = jnum(v, "used_pct");
      // 서버 health 는 total_bytes · free_bytes(못 읽으면 null)를 준다 — used_bytes 가 없으면 total − free
      if (const double total = jnum(v, "total_bytes"); pct < 0 && total > 0) {
        const double used = jnum(v, "used_bytes"), free = jnum(v, "free_bytes");
        if (used >= 0) pct = 100.0 * used / total;
        else if (free >= 0) pct = 100.0 * (total - free) / total;
      }
      if (pct <= worst) continue;
      worst = pct;
      vol = jstr(v, "path").isEmpty() ? jstr(v, "id") : jstr(v, "path");
      if (jnum(v, "retention_days") >= 0) retention = jnum(v, "retention_days");
    }
  if (worst >= 70) {
    const bool danger = worst >= 90;
    if (!vol.isEmpty() && !vol.endsWith(QLatin1Char(':'))) vol += QLatin1Char(':');
    QString t = QStringLiteral("저장 ") + (vol.isEmpty() ? QString() : esc(vol) + QLatin1Char(' ')) +
                QStringLiteral("%1%").arg(static_cast<int>(worst));
    if (retention >= 0) t += QStringLiteral(" · 보존 약 %1일").arg(static_cast<int>(retention));
    setItem(storage_, danger ? QStringLiteral("diamond-fill") : QStringLiteral("triangle-fill"), danger ? "rect" : "evt",
            t, danger ? "rect" : "evt");
  } else {
    setItem(storage_, {}, "tx3", {}, nullptr);
  }

  setItem(decoder_, {}, "tx3",
          QStringLiteral("디코더 ") + (hw_ + sw_ == 0       ? QStringLiteral("—")
                                       : hw_ > 0 && sw_ > 0 ? QStringLiteral("HW+SW")
                                       : hw_ > 0            ? QStringLiteral("HW")
                                                            : QStringLiteral("SW")),
          nullptr);
  const QString kc = jstr(health_, "kcrypto_state");
  if (kc.isEmpty())
    setItem(crypto_, QStringLiteral("record-fill"), "tx4", QStringLiteral("암호 모듈 —"), nullptr);
  else if (kc == QLatin1String("APPROVED"))
    setItem(crypto_, QStringLiteral("record-fill"), "okt", QStringLiteral("암호 모듈 정상"), nullptr);
  else
    setItem(crypto_, QStringLiteral("diamond-fill"), "rect", QStringLiteral("암호 모듈 %1").arg(esc(kc)), "rect");
}

}  // namespace nvr::client::screens::live
