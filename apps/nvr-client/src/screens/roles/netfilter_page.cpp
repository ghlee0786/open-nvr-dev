// V6 시험 먼저 — 컴파일 자리. 고침에서 채운다.
#include "screens/roles/netfilter_page.h"

namespace nvr::client::screens::roles {

std::optional<QString> normalizeCidr(const QString&) { return std::nullopt; }

bool netfilterBlocks(const QString&, const QList<NetfilterEntry>&, const QHostAddress&) { return false; }

NetfilterPage::NetfilterPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {}

void NetfilterPage::reload() {}
QString NetfilterPage::mode() const { return {}; }
QList<NetfilterEntry> NetfilterPage::entries() const { return {}; }
void NetfilterPage::setEntries(const QList<NetfilterEntry>&) {}
void NetfilterPage::refreshAdd() {}
void NetfilterPage::addEntry() {}
void NetfilterPage::save() {}

}  // namespace nvr::client::screens::roles
