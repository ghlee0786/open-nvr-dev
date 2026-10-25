// 저장소 페이지(S13)의 오른쪽 열 — S13-04 암호 모듈 · S13-05 키. 계약은 PRD R1.2 · R1.5 · R12.5
// (GET /system/crypto · POST …/selftest · …/reinit · GET /keys · PUT /keys/kek · POST /keys/backup — 모두 system.config + 재인증).
#include <algorithm>

#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/camera_settings/settings_widgets.h"
#include "screens/storage_cluster/storage_cluster_widgets.h"
#include "screens/storage_cluster/storage_page.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/form_row.h"
#include "ui/kit/format_time.h"
#include "ui/kit/screen_state.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::storage_cluster {

namespace m = ui::metrics;
using camera_settings::cardHead;
using health::Card;
using health::Tone;
using nlohmann::json;

namespace {

const QString kCrypto = QStringLiteral("/api/v1/system/crypto");
const QString kKeys = QStringLiteral("/api/v1/keys");
const QString kSystemConfig = QStringLiteral("system.config");

QString kekLine(const json& k) {
  const QString state = jstr(k, "state");
  const QString st = state == QLatin1String("active")     ? QStringLiteral("● 사용 중")
                     : state == QLatin1String("retiring") ? QStringLiteral("↻ 교체 중")
                     : state == QLatin1String("retired")  ? QStringLiteral("○ 폐기됨")
                                                          : state;
  const qint64 escrow = jint(k, "escrowed_us");
  return QStringLiteral("%1 · %2 · %3 · %4")
      .arg(jstr(k, "id"), st, ui::kit::formatTime(jint(k, "created_us"), ui::kit::TimeFormat::Date),
           escrow > 0 ? QStringLiteral("에스크로 ✓ %1").arg(ui::kit::formatTime(escrow, ui::kit::TimeFormat::Date))
                      : QStringLiteral("▲ 에스크로 없음"));
}

QString providerName(const QString& p) {
  if (p == QLatin1String("dpapi-machine")) return QStringLiteral("DPAPI(머신 범위) · 서비스 계정만 읽기");
  if (p == QLatin1String("file-test")) return QStringLiteral("시험용 파일 · 운영 금지");
  return p.isEmpty() ? QStringLiteral("—") : p;
}

}  // namespace

QWidget* StoragePage::buildCrypto(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-04"));
  auto* head = cardHead(card, QStringLiteral("암호 모듈"), nullptr, QStringLiteral("S13-04 암호 모듈"),
                        QStringLiteral("녹화 암호화를 맡는 모듈의 상태입니다. APPROVED 일 때만 녹화가 저장됩니다."),
                        QStringLiteral("시동 때 자가시험(KAT · 무결성)을 통과해야 APPROVED 가 됩니다. ERROR 면 녹화를 멈추고 알립니다(평문 저장 "
                                       "금지). ERROR 상태에서는 자가시험 대신 재초기화 버튼이 나오고, 실행은 사유와 함께 감사 로그에 남습니다. "
                                       "system.config 권한과 비밀번호 재인증이 필요합니다."));
  cm_run_ = ui::kit::secondaryButton(QStringLiteral("자가시험 실행"), card);
  cm_run_->setObjectName(QStringLiteral("S13-04-run"));
  connect(cm_run_, &QPushButton::clicked, this, [this] { askSelftest(); });
  head->insertWidget(head->count() - 1, cm_run_);
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceSm);
  cm_state_label_ = valueLabel(QStringLiteral("S13-04-state"), content);
  cm_state_label_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  box->addWidget(cm_state_label_);
  cm_module_ = valueLabel(QStringLiteral("S13-04-module"), content);
  box->addLayout(kv(QStringLiteral("모듈"), cm_module_, content));
  cm_selftest_ = valueLabel(QStringLiteral("S13-04-selftest"), content);
  box->addLayout(kv(QStringLiteral("자가시험"), cm_selftest_, content));
  cm_note_ = valueLabel(QStringLiteral("S13-04-note"), content);
  cm_note_->hide();
  box->addWidget(cm_note_);
  cm_msg_ = valueLabel(QStringLiteral("S13-04-msg"), content);
  cm_msg_->hide();
  box->addWidget(cm_msg_);
  cm_state_ = new ui::kit::ScreenState(content, card);
  cm_state_->setObjectName(QStringLiteral("S13-04-state-box"));
  connect(cm_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadCrypto);
  card->box()->addWidget(cm_state_);
  return card;
}

QWidget* StoragePage::buildKeys(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-05"));
  cardHead(card, QStringLiteral("키"), nullptr, QStringLiteral("S13-05 키"),
           QStringLiteral("녹화마다 DEK 로 암호화하고, DEK 는 KEK 로 감싸 둡니다. 키 값은 서버 밖으로 나가지 않습니다."),
           QStringLiteral("KEK 를 잃으면 모든 녹화를 복호화할 수 없습니다. KEK 회전은 DEK · 노드 키를 새 KEK 로 다시 감싸기만 하며 녹화는 "
                          "건드리지 않습니다. 새 KEK 의 에스크로는 서버 로컬 콘솔(nvr-server keys escrow-export)에서만 내보내며, 그 전에는 "
                          "옛 KEK 가 '교체 중'으로 남습니다. 키 백업(.nkb)은 KEK 로 감싼 값만 담습니다. 회전 · 백업은 감사 로그에 남고 "
                          "system.config 권한과 비밀번호 재인증이 필요합니다."));
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceSm);
  key_kek_ = monoLabel(QString(), QStringLiteral("S13-05-kek"), content);
  box->addLayout(kv(QStringLiteral("KEK"), key_kek_, content));
  key_list_ = monoLabel(QString(), QStringLiteral("S13-05-list"), content);
  key_list_->setWordWrap(true);
  box->addLayout(kv(QStringLiteral("키 목록"), key_list_, content));
  key_dek_ = valueLabel(QStringLiteral("S13-05-dek"), content);
  box->addLayout(kv(QStringLiteral("DEK"), key_dek_, content));
  key_store_ = valueLabel(QStringLiteral("S13-05-store"), content);
  box->addLayout(kv(QStringLiteral("보관"), key_store_, content));
  key_backup_ = valueLabel(QStringLiteral("S13-05-backup"), content);
  box->addLayout(kv(QStringLiteral("백업"), key_backup_, content));
  // 내보내기 금지 안내 — 이 화면에는 키 값을 보이거나 파일로 꺼내는 기능이 없다(PRD R1.5 · 공통 규칙 "영상 복호화")
  auto* noexport = valueLabel(QStringLiteral("S13-05-noexport"), content);
  noexport->setText(QStringLiteral("✕ 키 값은 이 화면에서 보거나 내보낼 수 없습니다 · 에스크로는 서버 로컬 콘솔에서만"));
  health::setTone(noexport, Tone::Muted);
  box->addWidget(noexport);
  key_job_ = valueLabel(QStringLiteral("S13-05-job"), content);
  key_job_->hide();
  box->addWidget(key_job_);
  key_msg_ = valueLabel(QStringLiteral("S13-05-msg"), content);
  key_msg_->hide();
  box->addWidget(key_msg_);
  auto* buttons = new QHBoxLayout;
  buttons->addStretch(1);
  key_backup_btn_ = ui::kit::secondaryButton(QStringLiteral("키 백업"), content);
  key_backup_btn_->setObjectName(QStringLiteral("S13-05-backup-run"));
  connect(key_backup_btn_, &QPushButton::clicked, this, [this] { askBackup(); });
  buttons->addWidget(key_backup_btn_);
  key_rotate_ = ui::kit::secondaryButton(QStringLiteral("KEK 회전"), content);
  key_rotate_->setObjectName(QStringLiteral("S13-05-rotate"));
  connect(key_rotate_, &QPushButton::clicked, this, [this] { askRotateKek(); });
  buttons->addWidget(key_rotate_);
  box->addLayout(buttons);
  key_state_ = new ui::kit::ScreenState(content, card);
  key_state_->setObjectName(QStringLiteral("S13-05-state"));
  connect(key_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadKeys);
  card->box()->addWidget(key_state_);
  return card;
}

void StoragePage::loadCrypto() {
  if (!deps_.rest) return;
  if (!crypto_.is_object()) cm_state_->showLoading();
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kCrypto, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!ui::kit::applyProbe(self->cm_state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET /api/v1/system/crypto"), QStringLiteral("POST /api/v1/system/crypto/selftest"),
                              QStringLiteral("POST /api/v1/system/crypto/reinit")},
                             kSystemConfig))
      return self->refreshState();
    self->crypto_ = r.body;
    self->fillCrypto();
    self->refreshState();
  });
}

void StoragePage::loadKeys() {
  if (!deps_.rest) return;
  if (!keys_.is_object()) key_state_->showLoading();
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kKeys, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!ui::kit::applyProbe(self->key_state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET /api/v1/keys"), QStringLiteral("PUT /api/v1/keys/kek"), QStringLiteral("POST /api/v1/keys/backup")},
                             kSystemConfig))
      return self->refreshState();
    self->keys_ = r.body.is_object() ? r.body : json::object();
    self->fillKeys();
    self->refreshState();
  });
}

void StoragePage::fillCrypto() {
  cm_state_->showReady();
  const QString state = jstr(crypto_, "state");
  const bool ok = state == QLatin1String("APPROVED");
  const bool error = state == QLatin1String("ERROR");
  cm_state_label_->setText(ok ? QStringLiteral("● APPROVED") : error ? QStringLiteral("✕ ERROR") : QStringLiteral("↻ %1").arg(state));
  cm_state_label_->setProperty("cryptoState", state);
  health::setTone(cm_state_label_, ok ? Tone::Ok : error ? Tone::Bad : Tone::Warn);
  const json mod = field(crypto_, "module");
  QStringList parts;
  if (!jstr(mod, "name").isEmpty()) parts << QStringLiteral("%1 %2").arg(jstr(mod, "name"), jstr(mod, "version")).trimmed();
  if (!jstr(crypto_, "module_info").isEmpty()) parts << jstr(crypto_, "module_info");
  cm_module_->setText(parts.isEmpty() ? QStringLiteral("—") : parts.join(QStringLiteral(" · ")));
  const json st = field(crypto_, "selftest");
  const json tests = field(st, "tests");
  const int total = tests.is_array() ? static_cast<int>(tests.size()) : 0;
  const int passed = tests.is_array() ? static_cast<int>(std::count_if(tests.begin(), tests.end(), [](const json& t) {
    return t.is_object() && t.value("ok", false);
  }))
                                      : 0;
  const bool st_ok = st.is_object() && st.value("ok", false);
  cm_selftest_->setText(!st.is_object() ? QStringLiteral("—")
                                        : QStringLiteral("%1 %2/%3 · %4")
                                              .arg(st_ok ? QStringLiteral("✓ 통과") : QStringLiteral("✕ 실패"))
                                              .arg(passed)
                                              .arg(total)
                                              .arg(ui::kit::formatTime(jint(st, "at_us"))));
  health::setTone(cm_selftest_, st_ok ? Tone::Normal : Tone::Bad);
  cm_note_->setVisible(error);
  if (error) {
    cm_note_->setText(QStringLiteral("✕ 녹화 멈춤 · 평문으로 저장하지 않습니다%1")
                          .arg(jstr(crypto_, "last_error").isEmpty() ? QString() : QStringLiteral(" · ") + jstr(crypto_, "last_error")));
    health::setTone(cm_note_, Tone::Bad);
  }
  cm_run_->setText(error ? QStringLiteral("재초기화") : QStringLiteral("자가시험 실행"));
}

void StoragePage::fillKeys() {
  key_state_->showReady();
  const json keks = field(keys_, "kek");
  QStringList lines;
  QString active;
  if (keks.is_array())
    for (const json& k : keks) {
      lines << kekLine(k);
      if (jstr(k, "state") == QLatin1String("active")) active = jstr(k, "id");
    }
  key_kek_->setText(active.isEmpty() ? QStringLiteral("—") : active);
  key_list_->setText(lines.isEmpty() ? QStringLiteral("—") : lines.join(QLatin1Char('\n')));
  const json dek = field(keys_, "dek");
  key_dek_->setText(dek.is_object() ? QStringLiteral("%1개 사용 · 파기 %2").arg(jint(dek, "active")).arg(jint(dek, "shredded")) : QStringLiteral("—"));
  key_store_->setText(providerName(jstr(keys_, "kwk_provider")));
  const json backups = field(keys_, "backups");
  if (backups.is_array() && !backups.empty()) {
    const json last = *std::max_element(backups.begin(), backups.end(),
                                        [](const json& a, const json& b) { return jint(a, "created_us") < jint(b, "created_us"); });
    key_backup_->setText(QStringLiteral("✓ %1 · 만료 %2")
                             .arg(jstr(last, "name"), ui::kit::formatTime(jint(last, "expires_us"), ui::kit::TimeFormat::Date)));
    health::setTone(key_backup_, Tone::Normal);
  } else {
    key_backup_->setText(QStringLiteral("▲ 백업 없음 · 키 백업을 만들어 별도 매체에 두세요"));
    health::setTone(key_backup_, Tone::Warn);
  }
}

// ---------------------------------------------------------------- 동작

QDialog* StoragePage::askSelftest() {
  const QString state = jstr(crypto_, "state");
  if (!deps_.rest || !can(kSystemConfig) || switching()) return nullptr;
  QPointer<StoragePage> self(this);
  auto done = [self](const QString& what, net::ApiResult r) {
    if (!self) return;
    self->setMessage(self->cm_msg_, r.ok ? QStringLiteral("✓ %1 끝 · 감사 기록").arg(what) : QStringLiteral("✕ %1 실패 · %2").arg(what, failReason(r, kSystemConfig)),
                     !r.ok);
    self->loadCrypto();
  };
  if (state == QLatin1String("ERROR"))
    return passwordDialog(QStringLiteral("S13-04-reinit"), QStringLiteral("암호 모듈 재초기화"),
                          QStringLiteral("자가시험부터 다시 합니다. 통과하면 KEK 를 다시 풀고 멈춘 녹화를 다시 엽니다. 사유와 함께 감사 로그에 남습니다."),
                          true, QStringLiteral("재초기화"), [self, done](const QString& password, const QString& reason) {
                            if (!self) return;
                            self->deps_.rest->post(kCrypto + QStringLiteral("/reinit"), {{"password", ss(password)}, {"reason", ss(reason)}},
                                                   [done](net::ApiResult r) { done(QStringLiteral("재초기화"), r); });
                          });
  if (state != QLatin1String("APPROVED")) return nullptr;
  return passwordDialog(QStringLiteral("S13-04-selftest"), QStringLiteral("자가시험 실행"),
                        QStringLiteral("운영 중 재시험입니다. 녹화 암호화는 멈추지 않습니다. 감사 로그에 남습니다."), false,
                        QStringLiteral("실행"), [self, done](const QString& password, const QString&) {
                          if (!self) return;
                          self->deps_.rest->post(kCrypto + QStringLiteral("/selftest"), {{"password", ss(password)}},
                                                 [done](net::ApiResult r) { done(QStringLiteral("자가시험"), r); });
                        });
}

QDialog* StoragePage::askRotateKek() {
  QString active;
  for (const json& k : field(keys_, "kek"))
    if (jstr(k, "state") == QLatin1String("active")) active = jstr(k, "id");
  if (!deps_.rest || active.isEmpty() || !can(kSystemConfig) || switching()) return nullptr;
  const json dek = field(keys_, "dek");
  // KEK 회전 = 위험 동작: 범위가 전체 키이고, 에스크로를 내보내기 전에 새 KEK 를 잃으면 모든 녹화를 못 연다
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("KEK 회전 · %1").arg(active),
      QStringLiteral("▲ 새 KEK 를 만들고 DEK %1개 · 노드 키를 모두 다시 감쌉니다. 녹화 · 재생은 멈추지 않습니다. 끝내려면 서버 로컬 콘솔에서 새 KEK "
                     "에스크로를 내보내야 하며, 그 전까지 옛 KEK 는 '교체 중'으로 남습니다. 사유와 사용자는 감사 로그에 남습니다.")
          .arg(jint(dek, "active")),
      active, QStringLiteral("회전"), this);
  dlg->setObjectName(QStringLiteral("S13-05-rotate-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  auto* password = new QLineEdit(dlg);
  password->setObjectName(QStringLiteral("S13-05-rotate-password"));
  password->setEchoMode(QLineEdit::Password);
  if (auto* box = qobject_cast<QVBoxLayout*>(dlg->layout()))
    box->insertWidget(box->count() - 1, new ui::kit::FormRow(QStringLiteral("내 비밀번호(재인증)"), password, dlg, true));
  // DangerConfirm 은 사유 · 이름만 본다 — 그 판정 뒤에 비밀번호 조건을 더 건다(나중에 연결한 슬롯이 뒤에 돈다)
  auto gate = [dlg, password] {
    if (password->text().isEmpty()) dlg->executeButton()->setEnabled(false);
  };
  connect(dlg->reasonEdit(), &QLineEdit::textChanged, dlg, gate);
  connect(dlg->nameEdit(), &QLineEdit::textChanged, dlg, gate);
  // 비밀번호를 치면 DangerConfirm 의 판정(이름 칸 신호)부터 다시 돌린다
  connect(password, &QLineEdit::textChanged, dlg, [dlg] { emit dlg->nameEdit()->textChanged(dlg->nameEdit()->text()); });
  gate();
  QPointer<StoragePage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg, password] {
    if (!self || self->switching()) return;
    const json body = {{"password", ss(password->text())}, {"reason", ss(dlg->reason())}};
    password->clear();
    self->deps_.rest->put(kKeys + QStringLiteral("/kek"), body, [self](net::ApiResult r) {
      if (!self) return;
      if (!r.ok) {
        self->setMessage(self->key_msg_, QStringLiteral("✕ KEK 회전 실패 · %1").arg(failReason(r, kSystemConfig)), true);
        self->key_job_->hide();
        return self->loadKeys();
      }
      self->setMessage(self->key_msg_, {}, false);
      const QString st = jstr(r.body, "state");
      QString text;
      Tone tone = Tone::Normal;
      if (st == QLatin1String("done")) {
        text = QStringLiteral("✓ KEK 회전 끝 · 감사 기록"), tone = Tone::Ok;
      } else if (st == QLatin1String("escrow_required")) {
        text = QStringLiteral("▲ 다시 감싸기 끝 · 에스크로 필요 — 서버 콘솔에서 nvr-server keys escrow-export 를 실행해야 옛 KEK 가 폐기됩니다");
        tone = Tone::Warn;
      } else {
        text = QStringLiteral("↻ 다시 감싸는 중 · %1 / %2").arg(jint(r.body, "done_rows")).arg(jint(r.body, "total_rows"));
      }
      self->key_job_->setText(text);
      self->key_job_->setProperty("jobState", st);
      health::setTone(self->key_job_, tone);
      self->key_job_->show();
      emit self->notice(QStringLiteral("KEK 회전 요청됨"));
      self->loadKeys();
    });
  });
  dlg->open();
  return dlg;
}

QDialog* StoragePage::askBackup() {
  if (!deps_.rest || !can(kSystemConfig) || switching() || !keys_.is_object()) return nullptr;
  QPointer<StoragePage> self(this);
  return passwordDialog(QStringLiteral("S13-05-backup-dialog"), QStringLiteral("키 백업"),
                        QStringLiteral("keys.db 의 KEK · DEK · 노드 키(모두 KEK 로 감싼 값)를 서버 백업 폴더에 .nkb 파일로 남깁니다. 키 값은 이 PC "
                                       "로 오지 않습니다. 감사 로그에 남습니다."),
                        false, QStringLiteral("백업 만들기"), [self](const QString& password, const QString&) {
                          if (!self) return;
                          self->deps_.rest->post(kKeys + QStringLiteral("/backup"), {{"password", ss(password)}}, [self](net::ApiResult r) {
                            if (!self) return;
                            self->setMessage(self->key_msg_,
                                             r.ok ? QStringLiteral("✓ 백업 만듦 · %1 · 만료 %2")
                                                        .arg(jstr(r.body, "name"),
                                                             ui::kit::formatTime(jint(r.body, "expires_us"), ui::kit::TimeFormat::Date))
                                                  : QStringLiteral("✕ 백업 실패 · %1").arg(failReason(r, kSystemConfig)),
                                             !r.ok);
                            self->loadKeys();
                          });
                        });
}

}  // namespace nvr::client::screens::storage_cluster
