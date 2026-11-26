#include "screens/storage_cluster/config_backup_page.h"

#include <utility>

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "ui/kit/buttons.h"

namespace nvr::client::screens::storage_cluster {

namespace {
const QString kBackup = QStringLiteral("/api/v1/system/config-backup");
}

ConfigBackupPage::ConfigBackupPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("CB"));
  auto* col = new QVBoxLayout(this);
  auto* head = new QLabel(QStringLiteral("설정 백업"), this);
  QFont f = head->font();
  f.setBold(true);
  head->setFont(f);
  col->addWidget(head);
  auto* help = new QLabel(QStringLiteral("사용자 · 프로파일 · 정책 · 관리 단말 · 카메라 · 지역 · 그룹 · 녹화 설정 · 이벤트 규칙 · 레이아웃과 서버 설정 파일을 "
                                         "비밀번호로 암호화한 파일 하나로 받습니다. 녹화 · 감사 · 키는 넣지 않습니다(키는 키 백업). 이 노드(또는 "
                                         "노드 키를 되살린 노드)에서만 복원할 수 있습니다. 백업은 감사 기록에 남습니다."),
                          this);
  help->setWordWrap(true);
  col->addWidget(help);
  password_ = new QLineEdit(this);
  password_->setObjectName(QStringLiteral("CB-password"));
  password_->setEchoMode(QLineEdit::Password);
  password_->setPlaceholderText(QStringLiteral("백업 비밀번호(복원할 때 필요 — 비밀번호 규칙)"));
  confirm_ = new QLineEdit(this);
  confirm_->setObjectName(QStringLiteral("CB-password2"));
  confirm_->setEchoMode(QLineEdit::Password);
  confirm_->setPlaceholderText(QStringLiteral("한 번 더"));
  col->addWidget(password_);
  col->addWidget(confirm_);
  auto* row = new QHBoxLayout;
  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("CB-status"));
  status_->setTextFormat(Qt::PlainText);  // 서버 글을 서식으로 해석하지 않는다
  status_->setWordWrap(true);
  row->addWidget(status_, 1);
  backup_ = ui::kit::primaryButton(QStringLiteral("백업 파일 받기"), this);
  backup_->setObjectName(QStringLiteral("CB-backup"));
  row->addWidget(backup_);
  col->addLayout(row);
  col->addStretch(1);
  connect(password_, &QLineEdit::textChanged, this, &ConfigBackupPage::refreshButton);
  connect(confirm_, &QLineEdit::textChanged, this, &ConfigBackupPage::refreshButton);
  connect(backup_, &QPushButton::clicked, this, &ConfigBackupPage::backup);
  refreshButton();
}

void ConfigBackupPage::refreshButton() {
  backup_->setEnabled(!password_->text().isEmpty() && password_->text() == confirm_->text());
}

void ConfigBackupPage::backup() {
  if (!deps_.rest || !backup_->isEnabled()) return;
  const nlohmann::json body = {{"password", password_->text().toStdString()}};
  password_->clear();  // 보낸 뒤 입력란에 남기지 않는다
  confirm_->clear();
  backup_->setEnabled(false);
  status_->setText(QStringLiteral("백업 파일을 만드는 중…"));
  QPointer<ConfigBackupPage> self(this);
  deps_.rest->post(kBackup, body, [self](net::ApiResult r) {
    if (!self) return;
    self->refreshButton();
    if (!r.ok) {
      self->status_->setText(QStringLiteral("백업하지 못했습니다 · %1")
                                 .arg(r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message));
      return;
    }
    const QString suggested = r.filename.isEmpty() ? QStringLiteral("nvr-config.ncb") : QFileInfo(r.filename).fileName();
    const QString path =
        self->deps_.save_path
            ? self->deps_.save_path(suggested)
            : QFileDialog::getSaveFileName(self, QStringLiteral("설정 백업 저장"),
                                           QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QLatin1Char('/') + suggested,
                                           QStringLiteral("설정 백업 (*.ncb)"));
    // 대화 상자의 중첩 이벤트 고리 안에서 로그아웃(설정 목록에서 빠져 deleteLater)이 처리됐을 수 있다 — 페이지가 없으면 쓰지 않는다
    if (!self) return;
    if (path.isEmpty()) {
      self->status_->setText(QStringLiteral("저장을 취소했습니다 — 파일을 쓰지 않았습니다"));
      return;
    }
    // QSaveFile — 다 쓴 뒤에만 그 이름으로 바꾼다(실패하면 임시 파일을 지운다)
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(r.bytes) != r.bytes.size() || !f.commit()) {
      self->status_->setText(QStringLiteral("파일을 쓰지 못했습니다 · %1").arg(path));
      return;
    }
    self->status_->setText(QStringLiteral("저장했습니다 · %1 · %2 KB").arg(QFileInfo(path).fileName()).arg((r.bytes.size() + 1023) / 1024));
    emit self->notice(QStringLiteral("설정 백업을 저장했습니다"));
  });
}

}  // namespace nvr::client::screens::storage_cluster
