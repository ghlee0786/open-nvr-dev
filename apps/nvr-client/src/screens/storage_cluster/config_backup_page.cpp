#include "screens/storage_cluster/config_backup_page.h"

#include <utility>

#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <QVBoxLayout>
#include <nlohmann/json.hpp>

#include "net/rest_client.h"
#include "ui/kit/buttons.h"

namespace nvr::client::screens::storage_cluster {

namespace {
const QString kBackup = QStringLiteral("/api/v1/system/config-backup");
const QString kRestore = QStringLiteral("/api/v1/system/config-restore");
// 고를 수 있는 백업 파일 크기 상한 — 설정 백업은 수 MB 라 이것을 넘으면 잘못 고른 파일로 보고 읽지 않는다(리뷰2 695d MINOR)
constexpr qint64 kMaxRestoreBytes = 64LL * 1024 * 1024;

QString qs(const nlohmann::json& j, const char* key) {
  return j.is_object() && j.contains(key) && j[key].is_string() ? QString::fromStdString(j[key].get<std::string>()) : QString();
}

QString changeName(const QString& c) {
  return c == QLatin1String("added") ? QStringLiteral("추가") : c == QLatin1String("removed") ? QStringLiteral("삭제") : QStringLiteral("바뀜");
}

// 복원 응답 · 미리 보기 응답(PRD R21.8 — changes{users, roles} · password_reset · config_file_restored)을 사람이 읽는 몇 줄로
QString describe(const nlohmann::json& b, bool dry_run) {
  QStringList lines;
  lines << (dry_run ? QStringLiteral("미리 보기 — 아직 아무것도 바꾸지 않았습니다 · 모드 %1") : QStringLiteral("복원 결과 · 모드 %1"))
               .arg(qs(b, "mode") == QLatin1String("replace") ? QStringLiteral("바꾸기(백업에 없는 행은 지움)") : QStringLiteral("합치기"));
  const nlohmann::json ch = b.is_object() && b.contains("changes") ? b["changes"] : nlohmann::json::object();
  QMap<QString, QString> names;
  for (const char* kind : {"users", "roles"}) {
    QStringList items;
    if (ch.is_object() && ch.contains(kind) && ch[kind].is_array())
      for (const nlohmann::json& c : ch[kind]) {
        const char* key = kind == std::string_view("users") ? "username" : "name";
        // 서버 diff 는 바뀐 값을 [이전, 이후] 로 싣는다(이름 바뀐 계정의 username) — 「옛 → 새」, 다른 줄은 새 이름으로
        const nlohmann::json& v = c.is_object() && c.contains(key) ? c[key] : nlohmann::json();
        const bool renamed = v.is_array() && v.size() == 2 && v[0].is_string() && v[1].is_string();
        const QString name = renamed ? QString::fromStdString(v[1].get<std::string>()) : qs(c, key);
        names[qs(c, "id")] = name;
        items << QStringLiteral("%1(%2)").arg(renamed ? QString::fromStdString(v[0].get<std::string>()) + QStringLiteral(" → ") + name : name,
                                              changeName(qs(c, "change")));
      }
    lines << QStringLiteral("%1 %2개%3")
                 .arg(kind == std::string_view("users") ? QStringLiteral("계정") : QStringLiteral("프로파일"))
                 .arg(items.size())
                 .arg(items.isEmpty() ? QString() : QStringLiteral(" — ") + items.join(QStringLiteral(", ")));
  }
  QStringList reset;
  if (b.is_object() && b.contains("password_reset") && b["password_reset"].is_array())
    for (const nlohmann::json& id : b["password_reset"])
      if (id.is_string()) reset << names.value(QString::fromStdString(id.get<std::string>()), QString::fromStdString(id.get<std::string>()));
  if (!reset.isEmpty())
    lines << QStringLiteral("옛 비밀번호로 돌아가 다음 로그인 때 비밀번호를 바꿔야 하는 계정 %1 — %2(세션이 끊깁니다)")
                 .arg(reset.size())
                 .arg(reset.join(QStringLiteral(", ")));
  return lines.join(QLatin1Char('\n'));
}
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
  // V7b 설정 복원(PRD R21.8) — 미리 보기(dry_run)로 바뀔 것을 먼저 보고, 같은 조건일 때만 복원한다
  auto* rhead = new QLabel(QStringLiteral("설정 복원"), this);
  rhead->setFont(f);
  col->addWidget(rhead);
  auto* frow = new QHBoxLayout;
  auto* pick = ui::kit::secondaryButton(QStringLiteral("백업 파일 고르기"), this);
  pick->setObjectName(QStringLiteral("CB-restore-file"));
  restore_name_label_ = new QLabel(QStringLiteral("고른 파일 없음"), this);
  restore_name_label_->setObjectName(QStringLiteral("CB-restore-name"));
  restore_name_label_->setTextFormat(Qt::PlainText);
  frow->addWidget(pick);
  frow->addWidget(restore_name_label_, 1);
  col->addLayout(frow);
  restore_password_ = new QLineEdit(this);
  restore_password_->setObjectName(QStringLiteral("CB-restore-password"));
  restore_password_->setEchoMode(QLineEdit::Password);
  restore_password_->setPlaceholderText(QStringLiteral("백업 비밀번호"));
  restore_current_ = new QLineEdit(this);
  restore_current_->setObjectName(QStringLiteral("CB-restore-current"));
  restore_current_->setEchoMode(QLineEdit::Password);
  restore_current_->setPlaceholderText(QStringLiteral("지금 내 비밀번호(재인증)"));
  restore_mode_ = new QComboBox(this);
  restore_mode_->setObjectName(QStringLiteral("CB-restore-mode"));
  restore_mode_->addItem(QStringLiteral("합치기 — 백업의 행을 덮어쓰고 나머지는 둔다"), QStringLiteral("merge"));
  restore_mode_->addItem(QStringLiteral("바꾸기 — 백업에 없는 행은 지운다"), QStringLiteral("replace"));
  col->addWidget(restore_password_);
  col->addWidget(restore_current_);
  col->addWidget(restore_mode_);
  auto* arow = new QHBoxLayout;
  restore_summary_ = new QLabel(this);
  restore_summary_->setObjectName(QStringLiteral("CB-restore-summary"));
  restore_summary_->setTextFormat(Qt::PlainText);  // 계정 · 프로파일 이름은 서버 글
  restore_summary_->setWordWrap(true);
  arow->addWidget(restore_summary_, 1);
  restore_preview_ = ui::kit::secondaryButton(QStringLiteral("미리 보기"), this);
  restore_preview_->setObjectName(QStringLiteral("CB-restore-preview"));
  restore_apply_ = ui::kit::primaryButton(QStringLiteral("복원"), this);
  restore_apply_->setObjectName(QStringLiteral("CB-restore-apply"));
  arow->addWidget(restore_preview_);
  arow->addWidget(restore_apply_);
  col->addLayout(arow);
  connect(pick, &QPushButton::clicked, this, &ConfigBackupPage::pickRestoreFile);
  connect(restore_password_, &QLineEdit::textChanged, this, &ConfigBackupPage::restoreInputsChanged);
  connect(restore_current_, &QLineEdit::textChanged, this, &ConfigBackupPage::restoreInputsChanged);
  connect(restore_mode_, &QComboBox::activated, this, &ConfigBackupPage::clearRestoreSecrets);
  connect(restore_preview_, &QPushButton::clicked, this, [this] { sendRestore(true); });
  connect(restore_apply_, &QPushButton::clicked, this, [this] { sendRestore(false); });
  restoreInputsChanged();
  col->addStretch(1);
  connect(password_, &QLineEdit::textChanged, this, &ConfigBackupPage::refreshButton);
  connect(confirm_, &QLineEdit::textChanged, this, &ConfigBackupPage::refreshButton);
  connect(backup_, &QPushButton::clicked, this, &ConfigBackupPage::backup);
  refreshButton();
}

void ConfigBackupPage::refreshButton() {
  backup_->setEnabled(!password_->text().isEmpty() && password_->text() == confirm_->text());
}

void ConfigBackupPage::pickRestoreFile() {
  const QString path = deps_.open_path ? deps_.open_path()
                                       : QFileDialog::getOpenFileName(this, QStringLiteral("설정 백업 고르기"), {},
                                                                      QStringLiteral("설정 백업 (*.ncb)"));
  if (path.isEmpty()) return;
  QFile f(path);
  if (f.size() > kMaxRestoreBytes) {
    restore_summary_->setText(QStringLiteral("파일이 너무 큽니다(64 MiB 넘음) — 설정 백업 파일(.ncb)인지 확인하세요"));
    return;
  }
  if (!f.open(QIODevice::ReadOnly)) {
    restore_summary_->setText(QStringLiteral("파일을 읽지 못했습니다 · %1").arg(path));
    return;
  }
  restore_file_ = f.readAll();
  restore_name_ = QFileInfo(path).fileName();
  restore_name_label_->setText(QStringLiteral("%1 · %2 KB").arg(restore_name_).arg((restore_file_.size() + 1023) / 1024));
  clearRestoreSecrets();  // 파일이 바뀌면 조건이 바뀐 것
}

void ConfigBackupPage::clearRestoreSecrets() {
  const QSignalBlocker b1(restore_password_), b2(restore_current_);
  restore_password_->clear();
  restore_current_->clear();
  restoreInputsChanged();
}

void ConfigBackupPage::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  // 화면이 닫히면(로그아웃 때도 먼저 숨긴다) 비밀번호와 함께 파일 바이트 · 요약도 남기지 않는다
  restore_file_.clear();
  restore_name_.clear();
  restore_name_label_->setText(QStringLiteral("고른 파일 없음"));
  restore_summary_->clear();
  clearRestoreSecrets();
}

void ConfigBackupPage::restoreInputsChanged() {
  previewed_ = false;  // 조건이 바뀌면 다시 미리 봐야 한다
  const bool ready = !restore_file_.isEmpty() && !restore_password_->text().isEmpty() && !restore_current_->text().isEmpty();
  restore_preview_->setEnabled(ready);
  restore_apply_->setEnabled(false);
}

void ConfigBackupPage::sendRestore(bool dry_run) {
  if (!deps_.rest || restore_file_.isEmpty() || (!dry_run && !previewed_)) return;
  if (!dry_run) {
    const QString text = QStringLiteral("설정 복원은 되돌릴 수 없습니다. 미리 본 대로 계정 · 프로파일 · 정책이 바뀌고 세션이 다시 평가됩니다.\n\n%1\n\n복원할까요?")
                             .arg(restore_summary_->text());
    bool go = false;
    if (deps_.confirm) {
      go = deps_.confirm(text);
    } else {
      // 요약에 서버의 계정 · 프로파일 이름이 들어간다 — 서식으로 해석하지 않는다(리뷰2 695d MINOR)
      QMessageBox box(QMessageBox::Warning, QStringLiteral("설정 복원"), text, QMessageBox::Yes | QMessageBox::Cancel, this);
      box.setTextFormat(Qt::PlainText);
      box.setDefaultButton(QMessageBox::Cancel);
      go = box.exec() == QMessageBox::Yes;
    }
    if (!go) return clearRestoreSecrets();  // 취소 — 남긴 비밀번호를 지운다
  }
  // multipart: file · password · current_password · mode · dry_run(PRD R12 config-restore)
  const QByteArray boundary = "nvr-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
  QByteArray body;
  const auto field = [&](const QByteArray& name, const QByteArray& value) {
    body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + value + "\r\n";
  };
  body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"backup.ncb\"\r\n"
          "Content-Type: application/octet-stream\r\n\r\n" + restore_file_ + "\r\n";
  field("password", restore_password_->text().toUtf8());
  field("current_password", restore_current_->text().toUtf8());
  field("mode", restore_mode_->currentData().toString().toUtf8());
  field("dry_run", dry_run ? "true" : "false");
  body += "--" + boundary + "--\r\n";
  if (!dry_run) {
    const QSignalBlocker b1(restore_password_), b2(restore_current_);
    restore_password_->clear();  // 보낸 뒤 입력란에 남기지 않는다
    restore_current_->clear();
  }
  previewed_ = false;
  restore_apply_->setEnabled(false);
  restore_preview_->setEnabled(false);
  restore_summary_->setText(dry_run ? QStringLiteral("바뀔 것을 확인하는 중…") : QStringLiteral("복원하는 중…"));
  QPointer<ConfigBackupPage> self(this);
  deps_.rest->postRaw(kRestore, body, "multipart/form-data; boundary=" + boundary, [self, dry_run](net::ApiResult r) {
    if (!self) return;
    self->restore_preview_->setEnabled(!self->restore_file_.isEmpty() && !self->restore_password_->text().isEmpty() &&
                                       !self->restore_current_->text().isEmpty());
    if (r.ok) {
      self->restore_summary_->setText(describe(r.body, dry_run));
      if (dry_run) {
        self->previewed_ = true;
        self->restore_apply_->setEnabled(true);
      } else {
        self->status_->setText(QStringLiteral("복원했습니다 — 감사 기록에 남습니다"));
        emit self->notice(QStringLiteral("설정을 복원했습니다"));
      }
      return;
    }
    const nlohmann::json details = r.body.is_object() && r.body.contains("error") && r.body["error"].is_object() &&
                                           r.body["error"].contains("details")
                                       ? r.body["error"]["details"]
                                       : nlohmann::json();
    const QString reason = qs(details, "reason");
    QString why = r.error.code == QLatin1String("reauth_required") ? QStringLiteral("지금 내 비밀번호(현재 비밀번호)가 맞지 않습니다")
                  : reason == QLatin1String("auth_failed")        ? QStringLiteral("백업 비밀번호가 틀렸거나 파일이 바뀌었습니다")
                  : reason == QLatin1String("node_mac")           ? QStringLiteral("이 노드(또는 노드 키를 되살린 노드)에서 만든 백업이 아닙니다")
                  : reason == QLatin1String("unsupported_version") ? QStringLiteral("백업 형식 판이 이 서버와 다릅니다")
                  : reason == QLatin1String("bad_format")         ? QStringLiteral("설정 백업 파일 형식이 아닙니다")
                  : r.error.code == QLatin1String("not_active")   ? QStringLiteral("Active 노드에서만 복원할 수 있습니다")
                  : r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status)
                                              : r.error.message;
    if (details.is_object() && details.contains("changes")) why += QStringLiteral("\n") + describe({{"changes", details["changes"]}}, true);
    self->restore_summary_->setText((dry_run ? QStringLiteral("미리 보지 못했습니다 · ") : QStringLiteral("복원하지 못했습니다 · ")) + why);
  });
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
