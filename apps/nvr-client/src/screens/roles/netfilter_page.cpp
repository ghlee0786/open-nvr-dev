#include "screens/roles/netfilter_page.h"

#include <utility>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "ui/kit/buttons.h"

namespace nvr::client::screens::roles {

namespace {

using nlohmann::json;

const QString kNetfilter = QStringLiteral("/api/v1/system/netfilter");
const char* const kModes[] = {"off", "allow", "deny"};

QString qs(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j[key].is_string() ? QString::fromStdString(j[key].get<std::string>()) : QString();
}

bool allDigits(const QString& s) {
  if (s.isEmpty()) return false;
  for (QChar c : s)
    if (!c.isDigit()) return false;
  return true;
}

}  // namespace

std::optional<QString> normalizeCidr(const QString& text) {
  const QString t = text.trimmed();
  const qsizetype slash = t.indexOf(QLatin1Char('/'));
  const QString host = slash < 0 ? t : t.left(slash);
  // IPv4 는 점 3개 · 각 0-255 십진만 — 줄여 쓴 꼴(10.0 · 127.1) · 정수(167772161) · 8진처럼 보이는 앞자리 0(010.1.1.1)을
  // QHostAddress(inet_aton 꼴을 받을 수 있다)에 맡기지 않고 먼저 거절한다(리뷰2 a0fc M1)
  if (!host.contains(QLatin1Char(':'))) {
    const QStringList parts = host.split(QLatin1Char('.'));
    if (parts.size() != 4) return std::nullopt;
    for (const QString& p : parts)
      if (!allDigits(p) || p.size() > 3 || (p.size() > 1 && p.startsWith(QLatin1Char('0'))) || p.toInt() > 255) return std::nullopt;
  }
  QHostAddress addr;
  if (host.isEmpty() || !addr.setAddress(host)) return std::nullopt;
  const int max = addr.protocol() == QAbstractSocket::IPv6Protocol ? 128 : 32;
  int len = max;
  if (slash >= 0) {
    const QString bits = t.mid(slash + 1);
    if (!allDigits(bits) || bits.size() > 3) return std::nullopt;
    len = bits.toInt();
    if (len > max) return std::nullopt;
  }
  // 망 주소(호스트 비트 0) — 서버의 정규형과 같다
  const auto net = QHostAddress::parseSubnet(addr.toString() + QLatin1Char('/') + QString::number(len));
  if (net.second < 0) return std::nullopt;
  return net.first.toString() + QLatin1Char('/') + QString::number(net.second);
}

bool netfilterBlocks(const QString& mode, const QList<NetfilterEntry>& entries, const QHostAddress& addr) {
  if (mode != QLatin1String("allow") && mode != QLatin1String("deny")) return false;
  bool listed = false;
  for (const NetfilterEntry& e : entries)
    listed = listed || addr.isInSubnet(QHostAddress::parseSubnet(e.cidr));
  return mode == QLatin1String("allow") ? !listed : listed;
}

NetfilterPage::NetfilterPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("NF"));
  auto* col = new QVBoxLayout(this);
  auto* head = new QLabel(QStringLiteral("접속 허용 · 차단"), this);
  QFont f = head->font();
  f.setBold(true);
  head->setFont(f);
  col->addWidget(head);
  auto* help = new QLabel(QStringLiteral("서버(REST · 영상)에 붙을 수 있는 출발지 IP 를 정합니다. 허용은 목록의 주소만, 차단은 목록의 주소를 막습니다. "
                                         "관리 단말 · 업무 단말 제한과 함께 걸립니다. 막혀 버렸으면 서버 PC 에서 "
                                         "「nvr-server admin netfilter off」 로 끕니다."),
                          this);
  help->setWordWrap(true);
  col->addWidget(help);

  auto* modes = new QHBoxLayout;
  mode_ = new QButtonGroup(this);
  const QString names[] = {QStringLiteral("끔"), QStringLiteral("허용 목록만"), QStringLiteral("차단 목록 막기")};
  for (int i = 0; i < 3; ++i) {
    auto* b = new QRadioButton(names[i], this);
    b->setObjectName(QStringLiteral("NF-mode-") + QLatin1String(kModes[i]));
    mode_->addButton(b, i);
    modes->addWidget(b);
  }
  mode_->button(0)->setChecked(true);
  modes->addStretch(1);
  col->addLayout(modes);

  table_ = new QTableWidget(0, 2, this);
  table_->setObjectName(QStringLiteral("NF-table"));
  table_->setHorizontalHeaderLabels({QStringLiteral("주소 · 대역(CIDR)"), QStringLiteral("설명")});
  table_->horizontalHeader()->setStretchLastSection(true);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  col->addWidget(table_, 1);

  auto* row = new QHBoxLayout;
  cidr_ = new QLineEdit(this);
  cidr_->setObjectName(QStringLiteral("NF-cidr"));
  cidr_->setPlaceholderText(QStringLiteral("예: 10.0.0.0/24 · 192.168.1.9 · 2001:db8::/32"));
  label_ = new QLineEdit(this);
  label_->setObjectName(QStringLiteral("NF-label"));
  label_->setPlaceholderText(QStringLiteral("설명(선택)"));
  add_ = ui::kit::secondaryButton(QStringLiteral("더하기"), this);
  add_->setObjectName(QStringLiteral("NF-add"));
  remove_ = ui::kit::secondaryButton(QStringLiteral("고른 줄 지우기"), this);
  remove_->setObjectName(QStringLiteral("NF-remove"));
  row->addWidget(cidr_, 2);
  row->addWidget(label_, 2);
  row->addWidget(add_);
  row->addWidget(remove_);
  col->addLayout(row);
  error_ = new QLabel(this);
  error_->setObjectName(QStringLiteral("NF-error"));
  error_->setTextFormat(Qt::PlainText);
  error_->hide();
  col->addWidget(error_);

  auto* bottom = new QHBoxLayout;
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("NF-status"));
  status_->setTextFormat(Qt::PlainText);  // 서버 글을 서식으로 해석하지 않는다
  status_->setWordWrap(true);
  bottom->addWidget(status_, 1);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), this);
  save_->setObjectName(QStringLiteral("NF-save"));  // …-save — 설정 범위 Ctrl+S(S15)가 누른다
  bottom->addWidget(save_);
  col->addLayout(bottom);

  connect(cidr_, &QLineEdit::textChanged, this, &NetfilterPage::refreshAdd);
  connect(cidr_, &QLineEdit::returnPressed, this, &NetfilterPage::addEntry);
  connect(add_, &QPushButton::clicked, this, &NetfilterPage::addEntry);
  connect(remove_, &QPushButton::clicked, this, [this] {
    const int r = table_->currentRow();
    if (r >= 0) table_->removeRow(r);
  });
  connect(save_, &QPushButton::clicked, this, &NetfilterPage::save);
  refreshAdd();
}

void NetfilterPage::reload() {
  if (!deps_.rest) return;
  status_->setText(QStringLiteral("불러오는 중…"));
  QPointer<NetfilterPage> self(this);
  deps_.rest->get(kNetfilter, [self](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) {
      self->status_->setText(r.error.http_status == 404 ? QStringLiteral("이 구성에서는 접속 목록을 쓸 수 없습니다")
                                                        : QStringLiteral("불러오지 못했습니다 · %1").arg(r.error.message));
      return;
    }
    const QString mode = qs(r.body, "mode");
    for (int i = 0; i < 3; ++i)
      if (mode == QLatin1String(kModes[i])) self->mode_->button(i)->setChecked(true);
    QList<NetfilterEntry> list;
    if (r.body.is_object() && r.body.contains("entries") && r.body["entries"].is_array())
      for (const json& e : r.body["entries"]) list.push_back({qs(e, "cidr"), qs(e, "label")});
    self->setEntries(list);
    self->status_->clear();
  });
}

QString NetfilterPage::mode() const {
  const int id = mode_->checkedId();
  return QLatin1String(kModes[id < 0 ? 0 : id]);
}

QList<NetfilterEntry> NetfilterPage::entries() const {
  QList<NetfilterEntry> out;
  for (int r = 0; r < table_->rowCount(); ++r) out.push_back({table_->item(r, 0)->text(), table_->item(r, 1)->text()});
  return out;
}

void NetfilterPage::setEntries(const QList<NetfilterEntry>& entries) {
  table_->setRowCount(0);
  for (const NetfilterEntry& e : entries) {
    const int r = table_->rowCount();
    table_->insertRow(r);
    table_->setItem(r, 0, new QTableWidgetItem(e.cidr));
    table_->setItem(r, 1, new QTableWidgetItem(e.label));
  }
}

void NetfilterPage::refreshAdd() {
  const bool empty = cidr_->text().trimmed().isEmpty();
  const bool ok = !empty && normalizeCidr(cidr_->text()).has_value();
  add_->setEnabled(ok);
  error_->setText(QStringLiteral("주소 형식이 맞지 않습니다 — IPv4 · IPv6 주소, 또는 주소/길이(예: 10.0.0.0/24)"));
  error_->setVisible(!empty && !ok);
}

void NetfilterPage::addEntry() {
  const auto cidr = normalizeCidr(cidr_->text());
  if (!cidr) return;
  QList<NetfilterEntry> list = entries();
  list.push_back({*cidr, label_->text().trimmed()});
  setEntries(list);
  cidr_->clear();
  label_->clear();
}

void NetfilterPage::save() {
  if (!deps_.rest) return;
  const QString m = mode();
  const QList<NetfilterEntry> list = entries();
  // 이 PC 를 막는 목록이면 먼저 묻는다(스스로 잠그지 않게). 서버가 보는 출발지는 다를 수 있어 서버의 409 도 받는다.
  QList<QHostAddress> local = deps_.local_addresses ? deps_.local_addresses() : QList<QHostAddress>{};
  if (!deps_.local_addresses)
    for (const QHostAddress& a : QNetworkInterface::allAddresses())
      if (!a.isLoopback() && !a.isLinkLocal()) local.push_back(a);
  QStringList blocked;
  for (const QHostAddress& a : local)
    if (netfilterBlocks(m, list, a)) blocked << a.toString();
  if (!blocked.isEmpty()) {
    const QString text = QStringLiteral("이 목록은 이 PC 의 주소(%1)를 막습니다. 저장하면 이 PC 에서 서버에 다시 접속하지 못할 수 있습니다. 그래도 저장할까요?")
                             .arg(blocked.join(QStringLiteral(", ")));
    const bool go = deps_.confirm ? deps_.confirm(text)
                                  : QMessageBox::warning(this, QStringLiteral("접속 허용 · 차단"), text, QMessageBox::Save | QMessageBox::Cancel,
                                                         QMessageBox::Cancel) == QMessageBox::Save;
    if (!go) return;
  }
  json body = {{"mode", m.toStdString()}, {"entries", json::array()}};
  for (const NetfilterEntry& e : list) body["entries"].push_back({{"cidr", e.cidr.toStdString()}, {"label", e.label.toStdString()}});
  save_->setEnabled(false);
  status_->setText(QStringLiteral("저장하는 중…"));
  QPointer<NetfilterPage> self(this);
  deps_.rest->put(kNetfilter, body, [self](net::ApiResult r) {
    if (!self) return;
    self->save_->setEnabled(true);
    if (r.ok) {
      self->status_->setText(QStringLiteral("저장했습니다 — 감사 기록에 남습니다"));
      emit self->notice(QStringLiteral("접속 허용 · 차단 목록을 저장했습니다"));
      return;
    }
    self->status_->setText(r.error.code == QLatin1String("self_lockout")
                               ? QStringLiteral("저장하지 않았습니다 — 이 단말 자신을 막는 목록입니다(서버 판정)")
                               : QStringLiteral("저장하지 못했습니다 · %1").arg(r.error.message));
  });
}

}  // namespace nvr::client::screens::roles
