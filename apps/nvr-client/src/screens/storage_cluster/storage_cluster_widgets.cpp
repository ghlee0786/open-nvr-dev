#include "screens/storage_cluster/storage_cluster_widgets.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>

#include "net/rest_client.h"
#include "screens/camera_settings/settings_widgets.h"
#include "ui/help_button.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::storage_cluster {

using nlohmann::json;

QString failReason(const net::ApiResult& r, const QString& perm) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · %1 필요").arg(perm);
  if (r.error.http_status == 401) return QStringLiteral("비밀번호가 맞지 않습니다");
  if (r.error.http_status == 404 || r.error.http_status == 405 || r.error.http_status == 501)
    return QStringLiteral("서버 준비 중 · 이 동작을 아직 받지 않습니다");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

// "이름 · 값" 한 줄
QHBoxLayout* kv(const QString& key, QWidget* value, QWidget* parent) {
  auto* row = new QHBoxLayout;
  row->setSpacing(ui::metrics::kSpaceMd);
  auto* k = camera_settings::fieldLabel(key, parent);
  k->setFixedWidth(64);
  row->addWidget(k);
  row->addWidget(value, 1);
  return row;
}


QFont monoFont(int px) {
  QFont f = ui::uiFont(px);
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
  return f;
}

QLabel* monoLabel(const QString& text, const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName(object_name);
  l->setFont(monoFont(ui::metrics::kTextSm));
  return l;
}

QLabel* valueLabel(const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(object_name);
  l->setWordWrap(true);
  return l;
}

QWidget* pendingMark(const QString& object_name, const QString& body, const QString& detail, QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(object_name);
  w->setProperty("screenState", QStringLiteral("server_pending"));
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(ui::metrics::kSpaceXs);
  auto* l = new QLabel(QStringLiteral("▲ 서버 준비 중"), w);
  l->setFont(ui::uiFont(ui::metrics::kTextSm, QFont::Medium));
  health::setTone(l, health::Tone::Warn);
  row->addWidget(l);
  row->addWidget(new ui::HelpButton(QStringLiteral("서버 준비 중"), body, detail, w));
  row->addStretch(1);
  return w;
}

void clearLayout(QLayout* layout) {
  while (QLayoutItem* it = layout->takeAt(0)) {
    delete it->widget();
    if (QLayout* sub = it->layout()) clearLayout(sub);
    delete it;
  }
}

}  // namespace nvr::client::screens::storage_cluster
