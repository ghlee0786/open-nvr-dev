#include "app/about_dialog.h"

#include <memory>

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QThread>
#include <QVBoxLayout>
#include <kcrypto/kcrypto.h>
#include <nvr_buildinfo.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "common/product.h"
#include "nvrcore/encoding.h"
#include "ui/kit/buttons.h"

namespace nvr::client::app {

namespace fs = std::filesystem;

namespace {

// kcrypto 공유 라이브러리 경로(서버 identity.cpp 와 같은 방법). 정적으로 묶였으면 exe 경로가 나온다.
QString kcryptoModulePath() {
#ifdef _WIN32
  HMODULE h = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&kc_init), &h))
    return {};
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(h, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return {};
    if (n < buf.size()) return QString::fromStdWString(buf.substr(0, n));
    buf.resize(buf.size() * 2);
  }
#else
  Dl_info info{};
  if (dladdr(reinterpret_cast<const void*>(&kc_init), &info) == 0 || info.dli_fname == nullptr) return {};
  return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).canonicalFilePath();
#endif
}

// 파일의 SHA-256(hex, kcrypto). 읽지 못하거나 kcrypto 가 거부하면 빈 문자열.
QString fileSha256(const QString& path) {
  if (path.isEmpty()) return {};
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return {};
  const QByteArray data = f.readAll();
  uint8_t d[32];
  if (kc_sha256(reinterpret_cast<const uint8_t*>(data.constData()), static_cast<size_t>(data.size()), d) != KC_OK) return {};
  return QString::fromStdString(nvr::hexEncode(d));
}

// kc_module_info() = "kcrypto <모듈 버전> <빌드 식별자> …" 의 둘째 낱말
QString kcryptoVersion(const QString& info) {
  const QStringList w = info.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  return w.size() > 1 ? w[1] : info;
}

Identity compute() {
  Identity id;
  id.product = QString::fromUtf8(NVR_PRODUCT_NAME);
  id.version = QStringLiteral(NVR_PRODUCT_VERSION);
  id.build = QStringLiteral("b%1").arg(NVR_BUILD_NUMBER, 4, 10, QLatin1Char('0'));
  id.commit = QString::fromUtf8(NVR_GIT_COMMIT);
  id.build_time_utc = QString::fromUtf8(NVR_BUILD_TIME_UTC);
  id.preset = QString::fromUtf8(NVR_BUILD_PRESET);
  id.kcrypto_module_info = QString::fromUtf8(kc_module_info());
  const QString exe = QCoreApplication::applicationFilePath();
  id.binaries.push_back({QFileInfo(exe).fileName(), id.version, fileSha256(exe)});
  const QString kc = kcryptoModulePath();
  if (!kc.isEmpty() && QFileInfo(kc) != QFileInfo(exe))
    id.binaries.push_back({QFileInfo(kc).fileName(), kcryptoVersion(id.kcrypto_module_info), fileSha256(kc)});
  const fs::path manifest = installDir() / integrity::kManifestFile;
  std::error_code ec;
  if (fs::is_regular_file(manifest, ec)) id.manifest_sha256 = fileSha256(QString::fromStdWString(manifest.wstring()));
  return id;
}

// work 를 작업 스레드에서 돌리고 결과를 owner 의 스레드(GUI)에서 done 으로 넘긴다. 스레드는 owner 의 자식 —
// owner 가 소멸자에서 끝을 기다리고(~AboutDialog), 그 뒤 온 결과는 버린다.
template <class T>
void runInWorker(QObject* owner, std::function<T()> work, std::function<void(const T&)> done) {
  auto result = std::make_shared<T>();
  QThread* t = QThread::create([work = std::move(work), result] { *result = work(); });
  t->setParent(owner);
  QObject::connect(t, &QThread::finished, owner, [result, done = std::move(done)] { done(*result); });
  QObject::connect(t, &QThread::finished, t, &QObject::deleteLater);
  t->start();
}

}  // namespace

const Identity& clientIdentity() {
  static const Identity id = compute();
  return id;
}

QString describeConfiguration(const std::optional<StartupCheck>& check) {
  if (!check) return QStringLiteral("검사하지 않음");
  using R = StartupCheck::Result;
  switch (check->result) {
    case R::Pass: return QStringLiteral("평가 구성 — 설치 파일 무결성 확인");
    case R::Unverified: return QStringLiteral("검증하지 않음 — 무결성 목록(manifest.json) 없음");
    case R::Modified: return check->message;
    case R::Refuse: return QStringLiteral("✕ ") + check->message;
  }
  return {};
}

AboutDialog::AboutDialog(Deps deps, QWidget* parent) : QDialog(parent), deps_(std::move(deps)), check_(deps_.last) {
  setObjectName(QStringLiteral("about-dialog"));
  setWindowTitle(QStringLiteral("정보"));
  resize(640, 380);
  auto* v = new QVBoxLayout(this);
  // 형상은 읽기 전용 글 — 고를 수 · 복사할 수는 있지만 바꿀 수 없다(R21.3)
  text_ = new QPlainTextEdit(this);
  text_->setObjectName(QStringLiteral("about-identity"));
  text_->setReadOnly(true);
  text_->setLineWrapMode(QPlainTextEdit::NoWrap);
  v->addWidget(text_, 1);
  auto* row = new QHBoxLayout();
  verify_ = new QPushButton(QStringLiteral("지금 검증"), this);
  verify_->setObjectName(QStringLiteral("about-verify"));
  verify_->setToolTip(QStringLiteral("암호 모듈 자체시험과 설치 파일 무결성을 다시 검사합니다"));
  connect(verify_, &QPushButton::clicked, this, &AboutDialog::verifyNow);
  verify_->setVisible(deps_.can_verify);
  row->addWidget(verify_);
  row->addStretch(1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  row->addWidget(buttons);
  v->addLayout(row);
  render();
  // 실행 파일 해시가 들어가므로 작업 스레드에서 센다
  runInWorker<Identity>(this, deps_.identity, [this](const Identity& id) {
    identity_ = id;
    have_identity_ = true;
    render();
  });
}

AboutDialog::~AboutDialog() {
  for (QThread* t : findChildren<QThread*>(Qt::FindDirectChildrenOnly)) t->wait();
}

void AboutDialog::render() {
  const auto hash = [](const QString& h) { return h.isEmpty() ? QStringLiteral("계산하지 못함") : h; };
  QStringList lines;
  lines << QStringLiteral("%1 클라이언트").arg(QLatin1StringView(kProductName));
  if (!have_identity_) {
    lines << QStringLiteral("형상 계산 중…");
  } else {
    const Identity& id = identity_;
    lines << QStringLiteral("제품 %1 · 버전 %2 · 빌드 %3").arg(id.product, id.version, id.build)
          << QStringLiteral("커밋 %1").arg(id.commit)
          << QStringLiteral("빌드 시각(UTC) %1 · 프리셋 %2").arg(id.build_time_utc, id.preset)
          << QStringLiteral("실행 파일");
    for (const auto& b : id.binaries)
      lines << QStringLiteral("  %1  %2  SHA-256 %3").arg(b.name, b.version, hash(b.sha256));
    lines << QStringLiteral("manifest.json SHA-256 %1").arg(id.manifest_sha256.isEmpty() ? QStringLiteral("없음") : id.manifest_sha256)
          << QStringLiteral("암호 모듈 %1").arg(id.kcrypto_module_info);
  }
  lines << QStringLiteral("무결성 구성 %1").arg(describeConfiguration(check_));
  if (deps_.dev) lines << QStringLiteral("개발 판 — 평가 구성 아님");
  text_->setPlainText(lines.join(QLatin1Char('\n')));
}

void AboutDialog::verifyNow() {
  if (!deps_.can_verify) return;
  verify_->setEnabled(false);
  ui::kit::setButtonBusy(verify_, true);
  runInWorker<StartupCheck>(this, deps_.verify, [this](const StartupCheck& c) {
    check_ = c;
    ui::kit::setButtonBusy(verify_, false);
    verify_->setEnabled(true);
    render();
  });
}

}  // namespace nvr::client::app
