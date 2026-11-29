// 저장소 페이지(S13)의 오른쪽 열 — S13-04 암호 모듈 · S13-05 키 · S13-06 파기 기록과 그 대화 상자(KEK 교체 · 키 백업 · 자가시험).
// 계약은 PRD R1.2 · R1.5 · R12.5(GET /system/crypto · POST …/selftest · …/reinit · GET /keys · PUT /keys/kek · POST /keys/backup —
// 모두 system.config + 재인증). 서버 계약에 아직 없는 것(시험 복호화 · 파기 기록 목록)은 이름을 정해 부르고, 없으면 그 자리만
// "서버 준비 중"으로 보인다.
#include <algorithm>
#include <memory>

#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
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
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/form_row.h"
#include "ui/kit/format_time.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::storage_cluster {

namespace m = ui::metrics;
using camera_settings::cardHead;
using health::Card;
using nlohmann::json;

namespace {

const QString kCrypto = QStringLiteral("/api/v1/system/crypto");
const QString kKeys = QStringLiteral("/api/v1/keys");
const QString kShredLog = QStringLiteral("/api/v1/storage/shred-log");
const QString kClusterStatus = QStringLiteral("/api/v1/cluster/status");
const QString kSystemConfig = QStringLiteral("system.config");
const QString kStorageManage = QStringLiteral("storage.manage");
constexpr int kDialogWidth = 480;  // 와이어프레임 .dlg max-width
constexpr qint64 kPeerStaleUs = 5'000'000;
constexpr qint64 kBackupStaleDays = 90;  // 분기마다 시험 복호화(설계 문서 "키 분실 대비")

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

QString providerName(const QString& p) {
  if (p == QLatin1String("dpapi-machine")) return QStringLiteral("DPAPI(머신 범위) · 서비스 계정만 읽기");
  if (p == QLatin1String("systemd-creds")) return QStringLiteral("systemd-creds · 서비스 계정만 읽기");
  if (p == QLatin1String("file-test") || p == QLatin1String("test-passphrase")) return QStringLiteral("시험용 · 운영 금지");
  return p.isEmpty() ? QStringLiteral("—") : p;
}

QHBoxLayout* buttonRow() {
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  return row;
}

QWidget* page(const QString& name, QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(name);
  auto* col = new QVBoxLayout(w);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceMd + m::kSpace2xs);
  return w;
}

QFrame* boxFrame(const QString& name, const QString& kind, QWidget* parent) {
  auto* f = new QFrame(parent);
  f->setObjectName(name);
  f->setProperty("box", kind);
  f->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(f);
  col->setContentsMargins(m::kSpaceMd + m::kSpace2xs, m::kSpaceMd, m::kSpaceMd + m::kSpace2xs, m::kSpaceMd);
  col->setSpacing(m::kSpaceXs);
  return f;
}

}  // namespace

// ---------------------------------------------------------------- 카드

QWidget* StoragePage::buildCrypto(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-04"));
  auto* head = cardHead(card, QStringLiteral("암호 모듈"), nullptr, QStringLiteral("S13-04 암호 모듈"),
                        QStringLiteral("녹화 암호화를 맡는 모듈의 상태입니다. APPROVED 일 때만 녹화가 저장됩니다."),
                        QStringLiteral("시동 때 자가시험(KAT · 무결성)을 통과해야 APPROVED 가 됩니다. ERROR 면 녹화를 멈추고 알립니다(평문 저장 "
                                       "금지). ERROR 상태에서는 자가시험 대신 재초기화 버튼이 나오고, 실행은 사유와 함께 감사 로그에 남습니다. "
                                       "system.config 권한과 비밀번호 재인증이 필요합니다. kcrypto.h C API 경계로 검증필 상용 모듈과 바꿀 수 있습니다."));
  cm_state_label_ = new QLabel(card);
  cm_state_label_->setObjectName(QStringLiteral("S13-04-state"));
  cm_state_label_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  head->insertWidget(head->count() - 1, cm_state_label_);
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceMd + m::kSpace2xs);
  QGridLayout* grid = kvGrid();
  cm_module_ = addKv(grid, QStringLiteral("모듈"), QStringLiteral("S13-04-module"), content);
  cm_selftest_ = addKv(grid, QStringLiteral("자가시험"), QStringLiteral("S13-04-selftest"), content);
  cm_suite_ = addKv(grid, QStringLiteral("스위트"), QStringLiteral("S13-04-suite"), content);
  cm_throughput_ = addKv(grid, QStringLiteral("처리량"), QStringLiteral("S13-04-throughput"), content);
  cm_throughput_->setFont(monoFont(m::kTextSm));
  box->addLayout(grid);
  cm_note_ = valueLabel(QStringLiteral("S13-04-note"), content);
  cm_note_->hide();
  box->addWidget(cm_note_);
  cm_msg_ = valueLabel(QStringLiteral("S13-04-msg"), content);
  cm_msg_->hide();
  box->addWidget(cm_msg_);
  cm_run_ = ui::kit::secondaryButton(QStringLiteral("자가시험 실행"), content);
  cm_run_->setObjectName(QStringLiteral("S13-04-run"));
  connect(cm_run_, &QPushButton::clicked, this, [this] { askSelftest(); });
  box->addWidget(cm_run_, 0, Qt::AlignLeft);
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
           QStringLiteral("KEK 를 잃으면 모든 녹화를 복호화할 수 없습니다. 키 백업을 금고 · 별도 매체에 두고 분기마다 백업으로 시험 복호화해 "
                          "확인합니다. KEK 교체는 DEK · 노드 키를 새 KEK 로 다시 감싸기만 하며 녹화는 건드리지 않습니다. 새 KEK 의 에스크로는 "
                          "서버 로컬 콘솔(nvr-server keys escrow-export)에서만 내보냅니다. 운영 모드에는 KEK 패스프레이즈가 없습니다(KWK 는 OS "
                          "보호). 교체 · 백업 · 시험은 모두 감사 로그에 남고 system.config 권한과 비밀번호 재인증이 필요합니다."));
  auto* content = new QWidget;
  auto* box = new QVBoxLayout(content);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(m::kSpaceMd + m::kSpace2xs);
  QGridLayout* grid = kvGrid();
  {
    const int row = grid->rowCount();
    auto* k = new QLabel(QStringLiteral("KEK"), content);
    k->setProperty("muted", true);
    grid->addWidget(k, row, 0);
    auto* v = new QHBoxLayout;
    v->setSpacing(m::kSpaceXs);
    key_kek_ = monoLabel(QString(), QStringLiteral("S13-05-kek"), content);
    v->addWidget(key_kek_);
    key_kek_state_ = valueLabel(QStringLiteral("S13-05-kek-state"), content);
    key_kek_state_->setWordWrap(false);
    v->addWidget(key_kek_state_, 1);
    grid->addLayout(v, row, 1);
  }
  key_dek_ = addKv(grid, QStringLiteral("DEK"), QStringLiteral("S13-05-dek"), content);
  key_store_ = addKv(grid, QStringLiteral("보관"), QStringLiteral("S13-05-store"), content);
  key_backup_ = addKv(grid, QStringLiteral("백업"), QStringLiteral("S13-05-backup"), content);
  box->addLayout(grid);
  key_msg_ = valueLabel(QStringLiteral("S13-05-msg"), content);
  key_msg_->hide();
  box->addWidget(key_msg_);
  auto* buttons = buttonRow();
  key_pass_ = ui::kit::secondaryButton(QStringLiteral("KEK 교체"), content);
  key_pass_->setObjectName(QStringLiteral("S13-05-pass"));
  connect(key_pass_, &QPushButton::clicked, this, [this] { askChangeKek(); });
  buttons->addWidget(key_pass_);
  key_backup_btn_ = ui::kit::secondaryButton(QStringLiteral("키 백업"), content);
  key_backup_btn_->setObjectName(QStringLiteral("S13-05-backup-run"));
  connect(key_backup_btn_, &QPushButton::clicked, this, [this] { askBackup(); });
  buttons->addWidget(key_backup_btn_);
  buttons->addStretch(1);
  box->addLayout(buttons);
  key_state_ = new ui::kit::ScreenState(content, card);
  key_state_->setObjectName(QStringLiteral("S13-05-state"));
  connect(key_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadKeys);
  card->box()->addWidget(key_state_);
  return card;
}

QWidget* StoragePage::buildShred(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S13-06"));
  cardHead(card, QStringLiteral("파기 기록"), nullptr, QStringLiteral("S13-06 파기 기록"),
           QStringLiteral("보존 기간이 지난 녹화는 매일 0시 5분에 해당 날짜의 DEK 를 지워 파기합니다."),
           QStringLiteral("키를 지우면 파일이 남아 있어도 복호화할 수 없습니다(crypto-shredding). 용량 부족으로 먼저 지운 경우도 따로 "
                          "남습니다(▲). 증거 보존 잠금(S21)이 걸린 구간은 파기하지 않습니다. 서버: GET /api/v1/storage/shred-log(감사 "
                          "crypto.shred 를 날짜별로 묶은 것)."));
  auto* content = new QWidget;
  shred_rows_ = new QVBoxLayout(content);
  shred_rows_->setContentsMargins(0, 0, 0, 0);
  shred_rows_->setSpacing(m::kSpaceXs);
  shred_state_ = new ui::kit::ScreenState(content, card);
  shred_state_->setObjectName(QStringLiteral("S13-06-state"));
  connect(shred_state_, &ui::kit::ScreenState::retryRequested, this, &StoragePage::loadShred);
  card->box()->addWidget(shred_state_);
  return card;
}

// ---------------------------------------------------------------- 불러오기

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

void StoragePage::loadShred() {
  if (!deps_.rest) return;
  if (!shred_.is_array()) shred_state_->showLoading();
  const int gen = generation_;
  QPointer<StoragePage> self(this);
  deps_.rest->get(kShredLog, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!ui::kit::applyProbe(self->shred_state_, ui::kit::classifyProbe(r), r, {QStringLiteral("GET /api/v1/storage/shred-log")}, kStorageManage))
      return;
    self->shred_ = r.body.is_array() ? r.body : field(r.body, "items").is_array() ? field(r.body, "items") : json::array();
    self->fillShred();
  });
}

// ---------------------------------------------------------------- 채우기

void StoragePage::fillCrypto() {
  cm_state_->showReady();
  const QString state = jstr(crypto_, "state");
  const bool ok = state == QLatin1String("APPROVED");
  const bool error = state == QLatin1String("ERROR");
  cm_state_label_->setText(ok ? QStringLiteral("● APPROVED") : error ? QStringLiteral("✕ ERROR") : QStringLiteral("↻ %1").arg(state));
  cm_state_label_->setProperty("cryptoState", state);
  setLabelTone(cm_state_label_, ok ? QStringLiteral("ok") : error ? QStringLiteral("bad") : QStringLiteral("warn"));
  const json mod = field(crypto_, "module");
  QStringList parts;
  if (!jstr(mod, "name").isEmpty()) parts << QStringLiteral("%1 %2").arg(jstr(mod, "name"), jstr(mod, "version")).trimmed();
  if (!jstr(crypto_, "module_info").isEmpty()) parts << jstr(crypto_, "module_info");
  cm_module_->setText(parts.isEmpty() ? QStringLiteral("—") : parts.join(QStringLiteral(" · ")));
  const json st = field(crypto_, "selftest");
  const json tests = field(st, "tests");
  const int total = tests.is_array() ? static_cast<int>(tests.size()) : 0;
  const int passed =
      tests.is_array() ? static_cast<int>(std::count_if(tests.begin(), tests.end(), [](const json& t) {
        // ok: 통과 true · 실패 false · 아직 안 함 null(서버 routes_crypto.cpp) — value() 는 null 에 던진다
        return t.is_object() && t.contains("ok") && t["ok"].is_boolean() && t["ok"].get<bool>();
      }))
                        : 0;
  const bool st_ok = st.is_object() && st.value("ok", false);
  // "통과 · 2026-10-23 09:00:01 시동 · KAT 14" — 이 화면에서 돌렸거나 서버가 manual 이라 하면 "수동"
  const bool manual = jstr(st, "kind") == QLatin1String("manual") || !cm_manual_at_.isEmpty();
  if (!st.is_object())
    cm_selftest_->setText(QStringLiteral("—"));
  else if (st_ok)
    cm_selftest_->setText(QStringLiteral("통과 · %1 %2 · KAT %3")
                              .arg(ui::kit::formatTime(jint(st, "at_us")), manual ? QStringLiteral("수동") : QStringLiteral("시동"))
                              .arg(total));
  else
    cm_selftest_->setText(QStringLiteral("✕ 실패 %1/%2 · %3").arg(passed).arg(total).arg(ui::kit::formatTime(jint(st, "at_us"))));
  setLabelTone(cm_selftest_, st_ok || !st.is_object() ? QStringLiteral("normal") : QStringLiteral("bad"));
  cm_suite_->setText(jstr(crypto_, "suite").isEmpty() ? QStringLiteral("—") : jstr(crypto_, "suite"));
  cm_throughput_->setText(crypto_.contains("throughput_mbps")
                              ? QStringLiteral("%1 MB/s · 부하 %2%").arg(jnum(crypto_, "throughput_mbps"), 0, 'f', 0).arg(jnum(crypto_, "load_pct"), 0, 'f', 0)
                              : QStringLiteral("—"));
  cm_note_->setVisible(error);
  if (error) {
    cm_note_->setText(QStringLiteral("✕ 녹화 멈춤 · 평문으로 저장하지 않습니다%1")
                          .arg(jstr(crypto_, "last_error").isEmpty() ? QString() : QStringLiteral(" · ") + jstr(crypto_, "last_error")));
    setLabelTone(cm_note_, QStringLiteral("bad"));
  }
  cm_run_->setText(error ? QStringLiteral("재초기화") : QStringLiteral("자가시험 실행"));
}

void StoragePage::fillKeys() {
  if (!keys_.is_object()) return;
  key_state_->showReady();
  QString active;
  qint64 escrow = 1, kek_since = 0;
  for (const json& k : field(keys_, "kek"))
    if (jstr(k, "state") == QLatin1String("active")) active = jstr(k, "id"), escrow = jint(k, "escrowed_us"), kek_since = jint(k, "created_us");
  // 이 화면에서 KEK 를 바꿨으면(passApply) 서버가 새 KEK 를 알리기 전이라도 그 시각부터가 새 KEK 다
  kek_since = std::max(kek_since, kek_changed_us_);
  key_kek_->setText(active.isEmpty() ? QStringLiteral("—") : active);
  // 두 노드 확인 — 서버가 kek_match 를 주면 그것, 피어가 꺼져 있으면 확인 불가, 단일이면 없음
  QString match, tone = QStringLiteral("ok");
  const QString down = peerDownName();
  if (keys_.contains("kek_match") && keys_.at("kek_match").is_boolean()) {
    const bool same = keys_.at("kek_match").get<bool>();
    match = same ? QStringLiteral("✓ 두 노드 일치") : QStringLiteral("✕ 노드 불일치");
    if (!same) tone = QStringLiteral("bad");
  } else if (!down.isEmpty()) {
    match = QStringLiteral("▲ %1 확인 불가").arg(down);
    tone = QStringLiteral("warn");
  }
  if (escrow == 0 && !active.isEmpty()) {
    match += (match.isEmpty() ? QString() : QStringLiteral(" · ")) + QStringLiteral("▲ 에스크로 없음");
    if (tone == QLatin1String("ok")) tone = QStringLiteral("warn");
  }
  key_kek_state_->setText(match.isEmpty() ? QString() : QStringLiteral("· ") + match);
  key_kek_state_->setToolTip(keys_.contains("kek_match") || field(cluster_, "peers").empty()
                                 ? QString()
                                 : QStringLiteral("두 노드 KEK 일치 확인은 서버가 kek_match 를 알려 줘야 보입니다(서버 계약 추가 필요)"));
  setLabelTone(key_kek_state_, tone);
  const json dek = field(keys_, "dek");
  if (!dek.is_object())
    key_dek_->setText(QStringLiteral("—"));
  else if (dek.contains("today"))
    key_dek_->setText(QStringLiteral("%1개 · 오늘 %2 생성").arg(groupedNumber(jint(dek, "active"))).arg(jint(dek, "today")));
  else
    key_dek_->setText(QStringLiteral("%1개 · 파기 %2").arg(groupedNumber(jint(dek, "active"))).arg(groupedNumber(jint(dek, "shredded"))));
  key_store_->setText(providerName(jstr(keys_, "kwk_provider")));
  const json backups = field(keys_, "backups");
  if (backups.is_array() && !backups.empty()) {
    const json last = *std::max_element(backups.begin(), backups.end(),
                                        [](const json& a, const json& b) { return jint(a, "created_us") < jint(b, "created_us"); });
    const QString date = ui::kit::formatTime(jint(last, "created_us"), ui::kit::TimeFormat::Date);
    const qint64 age_days = (nowUs() - jint(last, "created_us")) / 86'400'000'000LL;
    // 지금 KEK 보다 먼저 만든 백업은 옛 KEK 로 감싼 것 — 시험을 통과했어도 확인 상태가 아니다(와이어프레임 passApply:
    // backedUp = false · tested = false)
    const bool old_kek = kek_since > 0 && jint(last, "created_us") < kek_since;
    const bool tested = !old_kek && (jint(last, "verified_us") > 0 || jstr(last, "name") == tested_backup_);
    if (tested) {
      key_backup_->setText(QStringLiteral("✓ %1 · 시험 복호화 통과").arg(date));
      setLabelTone(key_backup_, QStringLiteral("ok"));
    } else if (age_days > kBackupStaleDays) {
      key_backup_->setText(QStringLiteral("▲ %1 · %2일 지남").arg(date).arg(age_days));
      setLabelTone(key_backup_, QStringLiteral("warn"));
    } else if (old_kek) {
      key_backup_->setText(QStringLiteral("▲ %1 · 옛 KEK 백업 · 새로 만들기 필요").arg(date));
      setLabelTone(key_backup_, QStringLiteral("warn"));
    } else {
      key_backup_->setText(QStringLiteral("▲ %1 만듦 · 시험 복호화 전").arg(date));
      setLabelTone(key_backup_, QStringLiteral("warn"));
    }
    key_backup_->setProperty("backupState", tested ? QStringLiteral("tested") : old_kek ? QStringLiteral("old_kek") : QStringLiteral("untested"));
  } else {
    key_backup_->setText(QStringLiteral("▲ 백업 없음 · 키 백업을 만들어 별도 매체에 두세요"));
    key_backup_->setProperty("backupState", QStringLiteral("none"));
    setLabelTone(key_backup_, QStringLiteral("warn"));
  }
}

void StoragePage::fillShred() {
  clearLayout(shred_rows_);
  if (shred_.empty()) {
    shred_state_->showEmpty(QStringLiteral("파기 기록이 없습니다"), QStringLiteral("보존 기간이 지난 녹화는 매일 0시 5분에 파기됩니다"));
    return;
  }
  shred_state_->showReady();
  auto* host = shred_rows_->parentWidget();
  int i = 0;
  for (const json& s : shred_) {
    const QString at = ui::kit::formatTime(jint(s, "at_us")).left(16);  // 분까지
    const bool early = jstr(s, "reason") == QLatin1String("volume_full");
    QString text;
    if (early) {
      text = QStringLiteral("▲ %1 · 용량 선삭제").arg(at);
      if (!jstr(s, "camera_name").isEmpty()) text += QStringLiteral(" · ") + jstr(s, "camera_name");
      if (s.contains("hours")) text += QStringLiteral(" · %1시간").arg(jint(s, "hours"));
    } else {
      text = QStringLiteral("%1 · %2 · %3대 · %4 파일 · DEK %5")
                 .arg(at, jstr(s, "day"))
                 .arg(jint(s, "cameras"))
                 .arg(groupedNumber(jint(s, "files")))
                 .arg(jint(s, "deks"));
    }
    auto* l = new QLabel(text, host);
    l->setObjectName(QStringLiteral("S13-06-row-%1").arg(i++));
    l->setFont(monoFont(m::kTextSm));
    l->setWordWrap(true);
    l->setProperty("shred", early ? QStringLiteral("early") : QStringLiteral("retention"));
    if (early) setLabelTone(l, QStringLiteral("warn"));
    shred_rows_->addWidget(l);
    l->show();
  }
}

// ---------------------------------------------------------------- 자가시험 · 재초기화

QDialog* StoragePage::askSelftest() {
  const QString state = jstr(crypto_, "state");
  if (!deps_.rest || !can(kSystemConfig) || switching()) return nullptr;
  QPointer<StoragePage> self(this);
  auto done = [self](const QString& what, bool manual, net::ApiResult r) {
    if (!self) return;
    if (r.ok && manual) self->cm_manual_at_ = ui::kit::formatTime(nowUs());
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
                                                   [done](net::ApiResult r) { done(QStringLiteral("재초기화"), false, r); });
                          });
  if (state != QLatin1String("APPROVED")) return nullptr;
  return passwordDialog(QStringLiteral("S13-04-selftest"), QStringLiteral("자가시험 실행"),
                        QStringLiteral("운영 중 재시험입니다. 녹화 암호화는 멈추지 않습니다. 감사 로그에 남습니다."), false, QStringLiteral("실행"),
                        [self, done](const QString& password, const QString&) {
                          if (!self) return;
                          self->deps_.rest->post(kCrypto + QStringLiteral("/selftest"), {{"password", ss(password)}},
                                                 [done](net::ApiResult r) { done(QStringLiteral("자가시험"), true, r); });
                        });
}

// ---------------------------------------------------------------- KEK 교체(1 입력 · 2 노드 준비 · 3 적용)

QDialog* StoragePage::askChangeKek() {
  QString active;
  for (const json& k : field(keys_, "kek"))
    if (jstr(k, "state") == QLatin1String("active")) active = jstr(k, "id");
  if (!deps_.rest || active.isEmpty() || !can(kSystemConfig) || switching()) return nullptr;
  auto* dlg = new PanelDialog(QStringLiteral("KEK 교체 · %1").arg(active), QStringLiteral("S13-05-pass"), kDialogWidth, this);
  QVBoxLayout* col = dlg->body();

  // 단계 칩
  auto* steps = new QHBoxLayout;
  steps->setSpacing(m::kSpaceSm);
  const QStringList names = {QStringLiteral("1 입력"), QStringLiteral("2 노드 준비"), QStringLiteral("3 적용")};
  QList<QLabel*> chips;
  for (int i = 0; i < names.size(); ++i) {
    auto* c = new QLabel(names[i], dlg);
    c->setObjectName(QStringLiteral("S13-05-pass-step-%1").arg(i + 1));
    c->setFont(ui::uiFont(m::kTextXs));
    c->setFixedHeight(m::kBadge);
    chips << c;
    steps->addWidget(c);
  }
  steps->addStretch(1);
  col->addLayout(steps);

  // 1 입력 — 계약 PUT /keys/kek {password, reason}(운영 모드에는 패스프레이즈가 없다 — PRD R1.5)
  QWidget* p1 = page(QStringLiteral("S13-05-pass-1"), dlg);
  auto* impact = new QLabel(QStringLiteral("새 KEK 를 만들고 DEK %1개 · 노드 키를 다시 감쌉니다. 녹화와 DEK 값은 바뀌지 않습니다.")
                                .arg(groupedNumber(jint(field(keys_, "dek"), "active"))),
                            p1);
  impact->setObjectName(QStringLiteral("S13-05-pass-impact"));
  impact->setWordWrap(true);
  impact->setProperty("muted", true);
  p1->layout()->addWidget(impact);
  auto* reason = new QLineEdit(p1);
  reason->setObjectName(QStringLiteral("S13-05-pass-reason"));
  reason->setPlaceholderText(QStringLiteral("예: 정기 교체 · 담당자 퇴사"));
  p1->layout()->addWidget(new ui::kit::FormRow(QStringLiteral("사유"), reason, p1, true));
  auto* password = new QLineEdit(p1);
  password->setObjectName(QStringLiteral("S13-05-pass-password"));
  password->setEchoMode(QLineEdit::Password);
  p1->layout()->addWidget(new ui::kit::FormRow(QStringLiteral("내 비밀번호(재인증)"), password, p1, true));
  auto* r1 = buttonRow();
  r1->addWidget(new ui::HelpButton(QStringLiteral("KEK 재감싸기"), QStringLiteral("새 KEK 로 DEK · 노드 키를 다시 감쌉니다. 녹화와 DEK 는 바뀌지 않습니다."),
                                   QStringLiteral("두 노드가 모두 준비돼야 적용하고, 하나라도 응답하지 않으면 아무것도 바꾸지 않습니다. 끝나면 서버 로컬 "
                                                  "콘솔에서 새 KEK 에스크로를 내보내야 옛 KEK 가 폐기됩니다. 키 백업도 새로 만듭니다."),
                                   p1));
  r1->addStretch(1);
  auto* cancel1 = ui::kit::secondaryButton(QStringLiteral("취소"), p1);
  cancel1->setObjectName(QStringLiteral("S13-05-pass-cancel-1"));
  connect(cancel1, &QPushButton::clicked, dlg, &QDialog::reject);
  r1->addWidget(cancel1);
  auto* next = ui::kit::primaryButton(QStringLiteral("다음"), p1);
  next->setObjectName(QStringLiteral("S13-05-pass-next"));
  r1->addWidget(next);
  qobject_cast<QVBoxLayout*>(p1->layout())->addLayout(r1);
  col->addWidget(p1);
  auto check1 = [next, reason, password] {
    const bool ok = !reason->text().trimmed().isEmpty() && !password->text().isEmpty();
    next->setEnabled(ok);
    next->setToolTip(ok ? QString() : QStringLiteral("사유와 비밀번호를 입력해야 합니다"));
  };
  connect(reason, &QLineEdit::textChanged, dlg, check1);
  connect(password, &QLineEdit::textChanged, dlg, check1);
  check1();

  // 2 노드 준비
  QWidget* p2 = page(QStringLiteral("S13-05-pass-2"), dlg);
  QFrame* table = boxFrame(QStringLiteral("S13-05-pass-nodes"), QStringLiteral("plain"), p2);
  auto* node_rows = qobject_cast<QVBoxLayout*>(table->layout());
  p2->layout()->addWidget(table);
  QFrame* fail = boxFrame(QStringLiteral("S13-05-pass-fail"), QStringLiteral("bad"), p2);
  fail->setAccessibleName(QStringLiteral("적용 안 함"));
  auto* fail_text = new QLabel(fail);
  fail_text->setObjectName(QStringLiteral("S13-05-pass-fail-text"));
  fail_text->setWordWrap(true);
  fail->layout()->addWidget(fail_text);
  p2->layout()->addWidget(fail);
  auto* ready_note = new QLabel(QStringLiteral("두 노드에 함께 적용 · 감사 기록"), p2);
  ready_note->setObjectName(QStringLiteral("S13-05-pass-ready"));
  ready_note->setProperty("muted", true);
  ready_note->setFont(ui::uiFont(m::kTextSm));
  p2->layout()->addWidget(ready_note);
  auto* r2 = buttonRow();
  r2->addStretch(1);
  auto* cancel2 = ui::kit::secondaryButton(QStringLiteral("취소"), p2);
  cancel2->setObjectName(QStringLiteral("S13-05-pass-cancel-2"));
  connect(cancel2, &QPushButton::clicked, dlg, &QDialog::reject);
  r2->addWidget(cancel2);
  auto* recheck = ui::kit::primaryButton(QStringLiteral("다시 확인"), p2);
  recheck->setObjectName(QStringLiteral("S13-05-pass-recheck"));
  r2->addWidget(recheck);
  auto* apply = ui::kit::primaryButton(QStringLiteral("적용"), p2);
  apply->setObjectName(QStringLiteral("S13-05-pass-apply"));
  r2->addWidget(apply);
  qobject_cast<QVBoxLayout*>(p2->layout())->addLayout(r2);
  col->addWidget(p2);

  // 3 적용
  QWidget* p3 = page(QStringLiteral("S13-05-pass-3"), dlg);
  QFrame* done_box = boxFrame(QStringLiteral("S13-05-pass-done"), QStringLiteral("ok"), p3);
  auto* done_text = new QLabel(done_box);
  done_text->setObjectName(QStringLiteral("S13-05-pass-done-text"));
  done_text->setWordWrap(true);
  done_box->layout()->addWidget(done_text);
  p3->layout()->addWidget(done_box);
  QGridLayout* g3 = kvGrid();
  QLabel* escrow = addKv(g3, QStringLiteral("에스크로"), QStringLiteral("S13-05-pass-escrow"), p3);
  QLabel* backup_need = addKv(g3, QStringLiteral("키 백업"), QStringLiteral("S13-05-pass-backup-state"), p3);
  backup_need->setText(QStringLiteral("▲ 새로 만들기 필요"));
  setLabelTone(backup_need, QStringLiteral("warn"));
  qobject_cast<QVBoxLayout*>(p3->layout())->addLayout(g3);
  auto* r3 = buttonRow();
  r3->addStretch(1);
  auto* close3 = ui::kit::secondaryButton(QStringLiteral("닫기"), p3);
  close3->setObjectName(QStringLiteral("S13-05-pass-close-3"));
  connect(close3, &QPushButton::clicked, dlg, &QDialog::accept);
  r3->addWidget(close3);
  auto* to_backup = ui::kit::primaryButton(QStringLiteral("키 백업"), p3);
  to_backup->setObjectName(QStringLiteral("S13-05-pass-backup"));
  r3->addWidget(to_backup);
  qobject_cast<QVBoxLayout*>(p3->layout())->addLayout(r3);
  col->addWidget(p3);

  auto setStep = [dlg, chips, p1, p2, p3](int n) {
    dlg->setProperty("step", n);
    for (int i = 0; i < chips.size(); ++i) {
      const int s = i + 1;
      const QString base = chips[i]->text().startsWith(QStringLiteral("✓ ")) ? chips[i]->text().mid(2) : chips[i]->text();
      chips[i]->setText(s < n ? QStringLiteral("✓ ") + base : base);
      chips[i]->setProperty("step", s == n ? QStringLiteral("on") : s < n ? QStringLiteral("done") : QStringLiteral("todo"));
      ui::kit::repolish(chips[i]);
    }
    p1->setVisible(n == 1);
    p2->setVisible(n == 2);
    p3->setVisible(n == 3);
    dlg->adjustSize();
    // 2 · 3 단계에는 입력 칸이 없다 — 숨긴 칸의 초점이 닫기(✕)로 옮겨 가 초점 고리가 생기지 않게 창 자체가 초점을 갖는다
    // (Tab 을 누르면 그 단계의 첫 버튼으로 간다)
    if (n > 1) dlg->setFocus(Qt::OtherFocusReason);
  };

  // 노드 준비 확인 — GET /cluster/status. 단일 구성(404 · 405 · 501)이면 이 노드만.
  QPointer<StoragePage> self(this);
  QPointer<PanelDialog> guard(dlg);
  auto setReady = [fail, fail_text, ready_note, recheck, apply, dlg](bool checking, bool ready, const QString& why) {
    dlg->setProperty("nodesReady", ready);
    fail->setVisible(!checking && !ready);
    fail_text->setText(QStringLiteral("✕ 적용 안 함 · %1 아무것도 바꾸지 않았습니다.").arg(why));
    setLabelTone(fail_text, QStringLiteral("bad"));
    ready_note->setVisible(!checking && ready);
    recheck->setVisible(checking || !ready);
    recheck->setEnabled(!checking);
    apply->setVisible(!checking && ready);
    apply->setEnabled(!checking && ready);
    dlg->adjustSize();
  };
  auto addNode = [node_rows, table](const QString& name, const QString& text, const QString& tone, int i) {
    auto* row = new QWidget(table);
    row->setObjectName(QStringLiteral("S13-05-pass-node-%1").arg(i));
    auto* hl = new QHBoxLayout(row);
    hl->setContentsMargins(0, m::kSpaceXs, 0, m::kSpaceXs);
    hl->setSpacing(m::kSpaceMd);
    auto* n = new QLabel(name, row);
    n->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    n->setMinimumWidth(64);
    hl->addWidget(n);
    auto* t = new QLabel(text, row);
    t->setObjectName(QStringLiteral("S13-05-pass-node-%1-state").arg(i));
    setLabelTone(t, tone);
    hl->addWidget(t, 1);
    node_rows->addWidget(row);
    row->show();  // 보이는 창에 더한 위젯은 다음 이벤트 루프에야 보인다 — 크기를 바로 다시 재게 지금 보인다
  };
  auto checkNodes = [self, guard, node_rows, addNode, setReady] {
    if (!self || !guard) return;
    clearLayout(node_rows);
    addNode(QStringLiteral("노드"), QStringLiteral("↻ 확인 중…"), QStringLiteral("idle"), 0);
    setReady(true, false, {});
    self->deps_.rest->get(kClusterStatus, [self, guard, node_rows, addNode, setReady](net::ApiResult r) {
      if (!self || !guard) return;
      clearLayout(node_rows);
      if (!r.ok && ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending) {
        addNode(QStringLiteral("이 노드"), QStringLiteral("✓ 준비됨 · 단일 구성"), QStringLiteral("ok"), 0);
        return setReady(false, true, {});
      }
      if (!r.ok) {
        addNode(QStringLiteral("노드"), QStringLiteral("✕ 확인 실패 · %1").arg(failReason(r, QStringLiteral("cluster.manage"))), QStringLiteral("bad"), 0);
        return setReady(false, false, QStringLiteral("노드 상태를 확인하지 못했습니다."));
      }
      bool all = true;
      int i = 0;
      const QString self_name = jstr(r.body, "name").isEmpty() ? jstr(r.body, "node") : jstr(r.body, "name");
      addNode(self_name.isEmpty() ? QStringLiteral("이 노드") : self_name, QStringLiteral("✓ 준비됨"), QStringLiteral("ok"), i++);
      for (const json& p : field(r.body, "peers")) {
        const QString name = jstr(p, "name").isEmpty() ? jstr(p, "node") : jstr(p, "name");
        const qint64 last = jint(p, "last_ok_us");
        const bool up = last > 0 ? nowUs() - last <= kPeerStaleUs : jstr(p, "role") == QLatin1String("standby") || jstr(p, "role") == QLatin1String("active");
        all = all && up;
        addNode(name, up ? QStringLiteral("✓ 준비됨") : QStringLiteral("✕ 응답 없음 · 꺼짐"), up ? QStringLiteral("ok") : QStringLiteral("bad"), i++);
      }
      setReady(false, all, QStringLiteral("두 노드가 모두 준비돼야 합니다."));
      // recheckB — 다시 확인한 노드 상태는 화면 전체에도 반영한다(노드 고르기 · KEK 두 노드 줄 · 연결 안 됨 띠).
      // 볼륨(노드의 offline 여부) · 키(kek_match)도 새로 읽는다.
      if (r.body.is_object()) {
        self->cluster_ = r.body;
        self->fillNodes();
        self->fillKeys();
        self->fillRetention();
        self->refreshState();
        self->loadVolumes();
        self->loadKeys();
      }
    });
  };

  // passNext → 2 · recheckB → 다시 확인 · passApply → 3
  connect(next, &QPushButton::clicked, dlg, [setStep, checkNodes] {
    setStep(2);
    checkNodes();
  });
  connect(recheck, &QPushButton::clicked, dlg, checkNodes);
  connect(apply, &QPushButton::clicked, dlg, [self, guard, reason, password, apply, fail, fail_text, done_text, escrow, setStep] {
    if (!self || !guard || self->switching()) return;
    apply->setEnabled(false);
    const json body = {{"password", ss(password->text())}, {"reason", ss(reason->text().trimmed())}};
    self->deps_.rest->put(kKeys + QStringLiteral("/kek"), body, [self, guard, password, apply, fail, fail_text, done_text, escrow, setStep](net::ApiResult r) {
      if (!self) return;
      if (!guard) return self->loadKeys();
      if (!r.ok) {
        // 저장 실패 — 입력 · 단계를 유지하고 다시 누르게
        fail_text->setText(QStringLiteral("✕ 적용 실패 · %1 · 아무것도 바꾸지 않았습니다.").arg(failReason(r, kSystemConfig)));
        fail->show();
        apply->setEnabled(true);
        return;
      }
      password->clear();
      const QString st = jstr(r.body, "state");
      guard->setProperty("jobState", st);
      if (st == QLatin1String("rewrapping"))
        done_text->setText(QStringLiteral("↻ 다시 감싸는 중 · %1 / %2").arg(jint(r.body, "done_rows")).arg(jint(r.body, "total_rows")));
      else
        done_text->setText(QStringLiteral("✓ 적용됨 · 다시 감싸기 %1 / %2").arg(jint(r.body, "done_rows")).arg(jint(r.body, "total_rows")));
      setLabelTone(done_text, st == QLatin1String("rewrapping") ? QStringLiteral("normal") : QStringLiteral("ok"));
      const bool need_escrow = st == QLatin1String("escrow_required");
      escrow->setText(need_escrow ? QStringLiteral("▲ 서버 콘솔에서 내보내기 필요 · nvr-server keys escrow-export") : QStringLiteral("✓ 끝"));
      setLabelTone(escrow, need_escrow ? QStringLiteral("warn") : QStringLiteral("ok"));
      setStep(3);
      // passApply — 키 카드의 백업 줄도 확인 상태에서 빠진다(옛 KEK 로 감싼 백업 · backedUp = false · tested = false)
      self->tested_backup_.clear();
      self->kek_changed_us_ = nowUs();
      self->fillKeys();
      emit self->notice(QStringLiteral("KEK 교체 적용됨"));
      self->loadKeys();
    });
  });
  // 3 의 [키 백업] → 이 창을 닫고 키 백업(openBackup)
  connect(to_backup, &QPushButton::clicked, dlg, [self, guard] {
    if (guard) guard->accept();
    if (self) self->askBackup();
  });
  setStep(1);
  dlg->open();
  return dlg;
}

// ---------------------------------------------------------------- 키 백업(만들기 → 시험 복호화)

QDialog* StoragePage::askBackup() {
  if (!deps_.rest || !can(kSystemConfig) || switching() || !keys_.is_object()) return nullptr;
  auto* dlg = new PanelDialog(QStringLiteral("키 백업"), QStringLiteral("S13-05-backup-dialog"), kDialogWidth, this);
  QVBoxLayout* col = dlg->body();

  QWidget* p1 = page(QStringLiteral("S13-05-backup-1"), dlg);
  auto* to = new QComboBox(p1);
  to->setObjectName(QStringLiteral("S13-05-backup-to"));
  to->addItem(QStringLiteral("서버 백업 폴더 · keys-<노드>-<시각>.nkb"));
  to->setToolTip(QStringLiteral("다른 위치(이동식 매체 · 네트워크 경로)는 서버 계약에 추가가 필요합니다"));
  p1->layout()->addWidget(new ui::kit::FormRow(QStringLiteral("저장 위치"), to, p1));
  auto* password = new QLineEdit(p1);
  password->setObjectName(QStringLiteral("S13-05-backup-password"));
  password->setEchoMode(QLineEdit::Password);
  p1->layout()->addWidget(new ui::kit::FormRow(QStringLiteral("내 비밀번호(재인증)"), password, p1, true));
  auto* err = valueLabel(QStringLiteral("S13-05-backup-error"), p1);
  setLabelTone(err, QStringLiteral("bad"));
  err->hide();
  p1->layout()->addWidget(err);
  auto* r1 = buttonRow();
  r1->addWidget(new ui::HelpButton(QStringLiteral("키 백업"), QStringLiteral("KEK 로 감싼 키(keys.db 의 KEK · DEK · 노드 키)를 .nkb 파일로 남깁니다. 금고나 별도 매체에 보관하세요."),
                                   QStringLiteral("백업 안의 키는 모두 KEK 로 감싼 값이라 백업 파일만으로는 녹화를 열 수 없습니다(복원은 에스크로와 함께 "
                                                  "서버 콘솔에서). 만든 뒤 시험 복호화까지 마쳐야 확인 완료로 기록됩니다. 보관 기간이 지나면 서버가 "
                                                  "자기 백업 폴더에서 지웁니다."),
                                   p1));
  r1->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), p1);
  cancel->setObjectName(QStringLiteral("S13-05-backup-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  r1->addWidget(cancel);
  auto* make = ui::kit::primaryButton(QStringLiteral("백업 만들기"), p1);
  make->setObjectName(QStringLiteral("S13-05-backup-make"));
  r1->addWidget(make);
  qobject_cast<QVBoxLayout*>(p1->layout())->addLayout(r1);
  col->addWidget(p1);
  auto check = [make, password] { make->setEnabled(!password->text().isEmpty()); };
  connect(password, &QLineEdit::textChanged, dlg, check);
  check();

  QWidget* p2 = page(QStringLiteral("S13-05-backup-2"), dlg);
  QGridLayout* g = kvGrid();
  QLabel* file = addKv(g, QStringLiteral("파일"), QStringLiteral("S13-05-backup-file"), p2);
  file->setFont(monoFont(m::kTextSm));
  QLabel* sha = addKv(g, QStringLiteral("SHA-256"), QStringLiteral("S13-05-backup-sha"), p2);
  sha->setFont(monoFont(m::kTextSm));
  QLabel* tested = addKv(g, QStringLiteral("확인"), QStringLiteral("S13-05-backup-check"), p2);
  qobject_cast<QVBoxLayout*>(p2->layout())->addLayout(g);
  auto* r2 = buttonRow();
  r2->addStretch(1);
  auto* close2 = ui::kit::secondaryButton(QStringLiteral("닫기"), p2);
  close2->setObjectName(QStringLiteral("S13-05-backup-close-2"));
  connect(close2, &QPushButton::clicked, dlg, &QDialog::accept);
  r2->addWidget(close2);
  auto* test = ui::kit::primaryButton(QStringLiteral("시험 복호화"), p2);
  test->setObjectName(QStringLiteral("S13-05-backup-test"));
  r2->addWidget(test);
  qobject_cast<QVBoxLayout*>(p2->layout())->addLayout(r2);
  col->addWidget(p2);
  p2->hide();

  auto setTested = [tested, test](const QString& text, const QString& tone, bool pending) {
    tested->setText(text);
    setLabelTone(tested, tone);
    test->setVisible(pending);
  };
  setTested(QStringLiteral("▲ 시험 복호화 전 · 아직 확인 안 됨"), QStringLiteral("warn"), true);
  dlg->setProperty("step", 1);

  QPointer<StoragePage> self(this);
  QPointer<PanelDialog> guard(dlg);
  // bkMake → 2
  connect(make, &QPushButton::clicked, dlg, [self, guard, password, make, err, file, sha, p1, p2] {
    if (!self || !guard || self->switching()) return;
    make->setEnabled(false);
    self->deps_.rest->post(kKeys + QStringLiteral("/backup"), {{"password", ss(password->text())}},
                           [self, guard, make, err, file, sha, p1, p2](net::ApiResult r) {
                             if (!self) return;
                             if (!r.ok) {
                               self->loadKeys();
                               if (!guard) return;
                               err->setText(QStringLiteral("✕ 백업 실패 · %1").arg(failReason(r, kSystemConfig)));
                               err->show();
                               make->setEnabled(true);
                               return;
                             }
                             const QString name = jstr(r.body, "name");
                             // bkMake — 키 카드는 서버를 다시 읽기 전에도 새 백업으로("▲ 만듦 · 시험 복호화 전")
                             if (self->keys_.is_object()) {
                               json& list = self->keys_["backups"];
                               if (!list.is_array()) list = json::array();
                               const bool known = std::any_of(list.begin(), list.end(), [&](const json& b) { return jstr(b, "name") == name; });
                               if (!known && !name.isEmpty())
                                 list.push_back({{"name", ss(name)}, {"created_us", jint(r.body, "created_us") > 0 ? jint(r.body, "created_us") : nowUs()}});
                             }
                             self->kek_changed_us_ = 0;  // 새 KEK 로 만든 백업이다
                             self->fillKeys();
                             self->loadKeys();
                             if (!guard) return;
                             guard->setProperty("backupName", name);
                             file->setText(name.isEmpty() ? QStringLiteral("—") : name);
                             const QString h = jstr(r.body, "sha256");
                             sha->setText(h.size() > 8 ? h.left(4) + QStringLiteral("…") + h.right(4) : h.isEmpty() ? QStringLiteral("—") : h);
                             sha->setToolTip(h);
                             p1->hide();
                             p2->show();
                             guard->setProperty("step", 2);
                             guard->adjustSize();
                             guard->setFocus(Qt::OtherFocusReason);  // 2 단계엔 입력 칸이 없다 — 닫기(✕)에 초점 고리를 두지 않는다
                             emit self->notice(QStringLiteral("키 백업 만듦"));
                           });
  });
  // runTest — 서버 계약에 추가 필요: POST /keys/backup/verify {name, password} → {ok, camera_name, segment_us}
  connect(test, &QPushButton::clicked, dlg, [self, guard, password, test, setTested] {
    if (!self || !guard) return;
    test->setEnabled(false);
    const QString name = guard->property("backupName").toString();
    self->deps_.rest->post(kKeys + QStringLiteral("/backup/verify"), {{"name", ss(name)}, {"password", ss(password->text())}},
                           [self, guard, test, setTested, name](net::ApiResult r) {
                             if (!self || !guard) return;
                             test->setEnabled(true);
                             if (r.ok && (!r.body.is_object() || r.body.value("ok", true))) {
                               self->tested_backup_ = name;
                               setTested(QStringLiteral("✓ %1 · %2 세그먼트 복호화 성공")
                                             .arg(jstr(r.body, "camera_name").isEmpty() ? QStringLiteral("녹화") : jstr(r.body, "camera_name"),
                                                  ui::kit::formatTime(jint(r.body, "segment_us"))),
                                         QStringLiteral("ok"), false);
                               guard->setProperty("tested", true);
                               self->fillKeys();
                               self->loadKeys();
                             } else if (ui::kit::classifyProbe(r) == ui::kit::Probe::ServerPending) {
                               setTested(QStringLiteral("▲ 서버 준비 중 · 시험 복호화 API 가 아직 없습니다"), QStringLiteral("warn"), true);
                             } else {
                               setTested(QStringLiteral("✕ 시험 복호화 실패 · %1").arg(r.ok ? jstr(r.body, "error") : failReason(r, kSystemConfig)),
                                         QStringLiteral("bad"), true);
                             }
                           });
  });
  dlg->open();
  return dlg;
}

}  // namespace nvr::client::screens::storage_cluster
