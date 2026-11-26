// V7a 시험 먼저 — 컴파일 자리. 고침에서 채운다.
#include "screens/storage_cluster/config_backup_page.h"

namespace nvr::client::screens::storage_cluster {

ConfigBackupPage::ConfigBackupPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {}
void ConfigBackupPage::refreshButton() {}
void ConfigBackupPage::backup() {}

}  // namespace nvr::client::screens::storage_cluster
