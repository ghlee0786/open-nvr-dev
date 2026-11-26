// 정보 창 형상 출력(PRD R21.3 · R21.8 · 3401, U-019 V5) — 실행 파일 해시 · 매니페스트 · 무결성 구성 · [지금 검증].
#include <atomic>
#include <memory>
#include <thread>

#include <QCoreApplication>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QThread>
#include <QTest>
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "app/about_dialog.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using nvr::client::test::waitFor;
using app::AboutDialog;
using app::Identity;
using app::StartupCheck;
using R = StartupCheck::Result;

namespace {

Identity fakeIdentity() {
  Identity id;
  id.product = QStringLiteral("NVR");
  id.version = QStringLiteral("1.2.3");
  id.build = QStringLiteral("b0042");
  id.commit = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
  id.build_time_utc = QStringLiteral("2026-11-27T01:02:03Z");
  id.preset = QStringLiteral("release");
  id.binaries = {{QStringLiteral("nvr-client.exe"), QStringLiteral("1.2.3"), QString(64, QLatin1Char('a'))},
                 {QStringLiteral("kcrypto.dll"), QStringLiteral("2.0.1"), QString()}};
  id.manifest_sha256 = QString(64, QLatin1Char('b'));
  id.kcrypto_module_info = QStringLiteral("kcrypto 2.0.1 abc");
  return id;
}

QString textOf(AboutDialog& d) { return d.findChild<QPlainTextEdit*>(QStringLiteral("about-identity"))->toPlainText(); }

}  // namespace

// 정보 창이 형상을 모두 보인다 — 계산하지 못한 해시는 그렇게 적고, 글은 읽기 전용이다
TEST(AboutDialog, ShowsIdentityAndConfiguration) {
  AboutDialog::Deps d;
  d.identity = fakeIdentity;
  d.verify = [] { return StartupCheck{}; };
  d.last = StartupCheck{R::Modified, QStringLiteral("⚠ 비평가 구성 — 바뀐 제3자 라이브러리: modified: Qt6Core.dll")};
  d.dev = false;
  AboutDialog dlg(d);
  ASSERT_TRUE(waitFor([&] { return textOf(dlg).contains(QStringLiteral("빌드 b0042")); })) << textOf(dlg).toStdString();
  const QString t = textOf(dlg);
  for (const QString& want :
       {QStringLiteral("버전 1.2.3"), QStringLiteral("커밋 0123456789abcdef0123456789abcdef01234567"),
        QStringLiteral("빌드 시각(UTC) 2026-11-27T01:02:03Z · 프리셋 release"),
        QStringLiteral("nvr-client.exe  1.2.3  SHA-256 ") + QString(64, QLatin1Char('a')),
        QStringLiteral("kcrypto.dll  2.0.1  SHA-256 계산하지 못함"),
        QStringLiteral("manifest.json SHA-256 ") + QString(64, QLatin1Char('b')), QStringLiteral("암호 모듈 kcrypto 2.0.1 abc"),
        QStringLiteral("무결성 구성 ⚠ 비평가 구성 — 바뀐 제3자 라이브러리: modified: Qt6Core.dll")})
    EXPECT_TRUE(t.contains(want)) << want.toStdString() << "\n" << t.toStdString();
  EXPECT_FALSE(t.contains(QStringLiteral("개발 판")));
  // [지금 검증] 은 system.config 일 때만(PRD 2459) — 기본은 숨김, 결과 보기는 누구나
  EXPECT_TRUE(dlg.findChild<QPushButton*>(QStringLiteral("about-verify"))->isHidden());
  EXPECT_TRUE(dlg.findChild<QPlainTextEdit*>(QStringLiteral("about-identity"))->isReadOnly());
}

// 개발 판 표시(PRD 2977) · 매니페스트 없음 · 시동 검사 전
TEST(AboutDialog, DevEditionAndNoManifest) {
  AboutDialog::Deps d;
  d.identity = [] {
    Identity id = fakeIdentity();
    id.manifest_sha256.clear();
    return id;
  };
  d.verify = [] { return StartupCheck{}; };
  d.last = std::nullopt;
  d.dev = true;
  AboutDialog dlg(d);
  ASSERT_TRUE(waitFor([&] { return textOf(dlg).contains(QStringLiteral("빌드 b0042")); }));
  const QString t = textOf(dlg);
  EXPECT_TRUE(t.contains(QStringLiteral("manifest.json SHA-256 없음"))) << t.toStdString();
  EXPECT_TRUE(t.contains(QStringLiteral("무결성 구성 검사하지 않음"))) << t.toStdString();
  EXPECT_TRUE(t.contains(QStringLiteral("개발 판 — 평가 구성 아님"))) << t.toStdString();
}

// [지금 검증] 은 작업 스레드에서 돈다(GUI 를 막지 않는다) — 도는 동안 버튼이 꺼지고 끝나면 결과로 바뀐다
TEST(AboutDialog, VerifyNowRunsOffGuiThread) {
  std::atomic<bool> release{false};
  std::atomic<bool> on_gui{true};
  AboutDialog::Deps d;
  d.identity = fakeIdentity;
  d.verify = [&] {
    on_gui = QThread::currentThread() == qApp->thread();
    while (!release) QThread::msleep(5);
    return StartupCheck{R::Refuse, QStringLiteral("설치 파일이 변조되어 시작하지 않습니다: modified: nvr-client.exe")};
  };
  d.last = StartupCheck{R::Pass, {}};
  d.dev = false;
  d.can_verify = true;
  AboutDialog dlg(d);
  ASSERT_TRUE(waitFor([&] { return textOf(dlg).contains(QStringLiteral("빌드 b0042")); }));
  EXPECT_TRUE(textOf(dlg).contains(QStringLiteral("무결성 구성 평가 구성 — 설치 파일 무결성 확인"))) << textOf(dlg).toStdString();
  auto* verify = dlg.findChild<QPushButton*>(QStringLiteral("about-verify"));
  verify->click();
  QTest::qWait(50);  // 검증이 막혀 있어도 이벤트 루프는 돈다
  EXPECT_FALSE(verify->isEnabled());
  release = true;
  ASSERT_TRUE(waitFor([&] { return verify->isEnabled(); }));
  EXPECT_FALSE(on_gui.load());
  EXPECT_TRUE(textOf(dlg).contains(QStringLiteral("무결성 구성 ✕ 설치 파일이 변조되어 시작하지 않습니다: modified: nvr-client.exe")))
      << textOf(dlg).toStdString();
}

// 실제 형상 — 실행 중인 exe 의 해시(64자 hex)와 빌드 정보, kc_module_info 가 채워진다
TEST(AboutDialog, ClientIdentityFromThisProcess) {
  ASSERT_EQ(kc_init(), KC_OK);  // 운영에서는 시동 자체시험이 먼저 돈다 — 해시는 APPROVED 뒤에만
  const Identity& id = app::clientIdentity();
  EXPECT_TRUE(QRegularExpression(QStringLiteral("^b\\d{4,}$")).match(id.build).hasMatch()) << id.build.toStdString();
  EXPECT_FALSE(id.commit.isEmpty());
  EXPECT_FALSE(id.build_time_utc.isEmpty());
  EXPECT_FALSE(id.preset.isEmpty());
  EXPECT_TRUE(id.kcrypto_module_info.startsWith(QStringLiteral("kcrypto"))) << id.kcrypto_module_info.toStdString();
  ASSERT_FALSE(id.binaries.empty());
  EXPECT_EQ(id.binaries.front().name, QFileInfo(QCoreApplication::applicationFilePath()).fileName());
  for (const auto& b : id.binaries)
    EXPECT_TRUE(QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(b.sha256).hasMatch())
        << b.name.toStdString() << " " << b.sha256.toStdString();
}

// 창이 사라질 때 아직 도는 검증 스레드가 끝날 때까지 기다린다 — 앱 종료 중에 부모 없는 스레드를 남기지 않는다(리뷰 184c MINOR)
TEST(AboutDialog, DestroyWaitsForWorker) {
  std::atomic<bool> release{false};
  std::atomic<bool> finished{false};
  AboutDialog::Deps d;
  d.identity = fakeIdentity;
  d.verify = [&] {
    while (!release) QThread::msleep(5);
    QThread::msleep(50);
    finished = true;
    return StartupCheck{};
  };
  d.last = std::nullopt;
  d.dev = false;
  d.can_verify = true;
  auto dlg = std::make_unique<AboutDialog>(d);
  ASSERT_TRUE(waitFor([&] { return textOf(*dlg).contains(QStringLiteral("빌드 b0042")); }));
  dlg->findChild<QPushButton*>(QStringLiteral("about-verify"))->click();
  std::thread releaser([&] {
    QThread::msleep(100);
    release = true;
  });
  dlg.reset();
  EXPECT_TRUE(finished.load());
  releaser.join();
}
