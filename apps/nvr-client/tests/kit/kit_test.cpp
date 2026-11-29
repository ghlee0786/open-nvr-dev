// ui/kit 공용 부품 시험 — ScreenState 전환 · featureProbe 판정(404/403/연결 실패) · Toast 되돌리기 · DangerConfirm 이름 일치
// · formatTime · requirePermission · 배지
#include <memory>
#include <optional>

#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/help_button.h"
#include "ui/kit/badge.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::ui::kit;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using State = ScreenState::State;

namespace {

class KitTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

net::ApiResult failed(int status) {
  net::ApiResult r;
  r.status = status;
  r.error = {status, status ? QStringLiteral("http_%1").arg(status) : QStringLiteral("network"), QStringLiteral("실패")};
  return r;
}

template <class T>
T* child(const QWidget& w, const char* name) {
  return w.findChild<T*>(QString::fromLatin1(name));
}

}  // namespace

TEST_F(KitTest, ScreenStateTransitions) {
  auto* content = new QLabel(QStringLiteral("목록"));
  ScreenState s(content);
  QSignalSpy changed(&s, &ScreenState::stateChanged);
  QSignalSpy retry(&s, &ScreenState::retryRequested);
  QSignalSpy action(&s, &ScreenState::actionRequested);
  EXPECT_EQ(s.state(), State::Loading);
  EXPECT_EQ(s.property("screenState").toString(), QStringLiteral("loading"));
  EXPECT_TRUE(child<QLabel>(s, "stateTitle")->text().contains(QStringLiteral("불러오는 중")));

  s.showReady();
  EXPECT_EQ(s.state(), State::Ready);
  EXPECT_FALSE(content->isHidden());
  EXPECT_TRUE(content->isEnabled());

  // 내용이 보이던 중의 오류 = 직전 내용을 흐리게 두고 띠 + [다시 시도]
  s.showError(QStringLiteral("검색하지 못했습니다"));
  EXPECT_EQ(s.state(), State::Error);
  EXPECT_FALSE(child<QWidget>(s, "stateBanner")->isHidden());
  EXPECT_EQ(child<QLabel>(s, "stateBannerText")->text(), QStringLiteral("검색하지 못했습니다"));
  EXPECT_FALSE(content->isEnabled());
  EXPECT_FALSE(content->isHidden());
  child<QPushButton>(s, "stateBannerRetry")->click();
  EXPECT_EQ(retry.count(), 1);

  s.showReady();
  EXPECT_TRUE(child<QWidget>(s, "stateBanner")->isHidden());
  EXPECT_TRUE(content->isEnabled());

  // 빈 상태 = 원인 + 다음 행동 버튼
  s.showEmpty(QStringLiteral("결과 없음"), QStringLiteral("기간을 넓혀 보세요"), QStringLiteral("이번 달로 넓히기"));
  EXPECT_EQ(s.state(), State::Empty);
  EXPECT_EQ(child<QLabel>(s, "stateTitle")->text(), QStringLiteral("결과 없음"));
  EXPECT_EQ(child<QLabel>(s, "stateBody")->text(), QStringLiteral("기간을 넓혀 보세요"));
  auto* act = child<QPushButton>(s, "stateAction");
  EXPECT_EQ(act->text(), QStringLiteral("이번 달로 넓히기"));
  act->click();
  EXPECT_EQ(action.count(), 1);
  EXPECT_EQ(retry.count(), 1);

  // 내용 없이 오류 = 카드 + [다시 시도]
  s.showError({});
  EXPECT_EQ(s.state(), State::Error);
  EXPECT_TRUE(child<QWidget>(s, "stateBanner")->isHidden());
  EXPECT_EQ(act->text(), QStringLiteral("다시 시도"));
  act->click();
  EXPECT_EQ(retry.count(), 2);
  EXPECT_EQ(action.count(), 1);

  s.showNoPermission(QStringLiteral("EXPORT"));
  EXPECT_EQ(s.state(), State::NoPermission);
  EXPECT_EQ(s.property("screenState").toString(), QStringLiteral("no_permission"));
  EXPECT_TRUE(child<QLabel>(s, "stateBody")->text().contains(QStringLiteral("권한: EXPORT 필요")));
  EXPECT_TRUE(act->isHidden());

  // 서버 준비 중 — 필요한 엔드포인트는 ? 도움말에
  const QStringList endpoints{QStringLiteral("POST /api/v1/exports"), QStringLiteral("GET /api/v1/exports/{id}")};
  s.showServerPending(endpoints);
  EXPECT_EQ(s.state(), State::ServerPending);
  EXPECT_EQ(s.property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_EQ(child<QLabel>(s, "stateTitle")->text(), QStringLiteral("서버 준비 중"));
  auto* help = child<ui::HelpButton>(s, "helpButton");
  ASSERT_NE(help, nullptr);
  EXPECT_EQ(help->property("endpoints").toStringList(), endpoints);
  help->click();
  ASSERT_NE(help->popup(), nullptr);
  EXPECT_TRUE(help->popup()->findChild<QLabel*>(QStringLiteral("helpBody"))->text().contains(QStringLiteral("POST /api/v1/exports")));
  help->popup()->close();
  // 다른 상태로 가면 ? 는 사라진다(하나만)
  s.showLoading();
  EXPECT_EQ(s.findChildren<ui::HelpButton*>().size(), 0);
  s.showServerPending(endpoints);
  s.showServerPending(endpoints);
  EXPECT_EQ(s.findChildren<ui::HelpButton*>().size(), 1);

  // ready error ready empty error no_permission server_pending loading server_pending(같은 상태는 다시 내지 않는다)
  EXPECT_EQ(changed.count(), 9);
}

TEST_F(KitTest, ProbeClassification) {
  net::ApiResult ok;
  ok.ok = true;
  ok.status = 200;
  EXPECT_EQ(classifyProbe(ok), Probe::Available);
  for (int s : {404, 405, 501}) EXPECT_EQ(classifyProbe(failed(s)), Probe::ServerPending) << s;
  EXPECT_EQ(classifyProbe(failed(403)), Probe::NoPermission);
  for (int s : {0, 400, 500, 503}) EXPECT_EQ(classifyProbe(failed(s)), Probe::Error) << s;

  ScreenState state(new QLabel);
  EXPECT_TRUE(applyProbe(&state, Probe::Available, ok, {}));
  EXPECT_EQ(state.state(), State::Loading);  // 내용은 호출자가 채운다
  EXPECT_FALSE(applyProbe(&state, Probe::ServerPending, failed(404), {QStringLiteral("GET /api/v1/bookmarks")}));
  EXPECT_EQ(state.state(), State::ServerPending);
  EXPECT_FALSE(applyProbe(&state, Probe::NoPermission, failed(403), {}, QStringLiteral("EXPORT")));
  EXPECT_EQ(state.state(), State::NoPermission);
  EXPECT_FALSE(applyProbe(&state, Probe::Error, failed(0), {}));
  EXPECT_EQ(state.state(), State::Error);
  EXPECT_TRUE(state.findChild<QLabel*>(QStringLiteral("stateTitle"))->text().contains(QStringLiteral("연결하지 못했습니다")));
}

// 빈 상태 제목은 좁을 때만 줄을 바꾼다(PTZ 도크 260 · U-046 MINOR) — 넓은 화면에선 긴 제목도 한 줄(t183 5535 MAJOR: 줄바꿈 QLabel 의
// sizeHint 가 글자 수 휴리스틱이라 stretch 사이에서 넓은 화면에도 접히면 모든 빈 · 오류 카드 모양이 바뀐다).
TEST_F(KitTest, ScreenStateTitleOneLineWhenWide) {
  ScreenState s(new QLabel);
  s.resize(1000, 600);
  s.show();
  const QString text = QStringLiteral("서버가 이 기능을 아직 제공하지 않아 지금은 쓸 수 없는 화면이다");
  s.showEmpty(text, QStringLiteral("서버를 올리면 이 화면을 쓸 수 있다"));
  QCoreApplication::processEvents();
  auto* title = s.findChild<QLabel*>(QStringLiteral("stateTitle"));
  ASSERT_NE(title, nullptr);
  const int need = title->fontMetrics().horizontalAdvance(text);
  ASSERT_LT(need, 900);  // 1000 폭이면 한 줄에 들어가는 글
  EXPECT_GE(title->contentsRect().width(), need) << "width " << title->contentsRect().width() << " need " << need;
  EXPECT_LT(title->height(), 2 * title->fontMetrics().lineSpacing()) << "height " << title->height();
}

TEST_F(KitTest, FeatureProbeAgainstServer) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  server.route("GET", "/api/v1/exports", [](const auto&) { return Response::json(200, json::array()); });
  server.route("GET", "/api/v1/audit", [](const auto&) {
    return Response::error(403, "forbidden", QStringLiteral("audit.view 권한이 없다"));
  });
  // /api/v1/bookmarks 는 경로가 없다 → 404
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  QObject context;

  auto probe = [&](net::RestClient& client, const QString& path) {
    std::optional<Probe> got;
    featureProbe(&client, path, &context, [&](Probe p, const net::ApiResult&) { got = p; });
    EXPECT_TRUE(waitFor([&] { return got.has_value(); }, 10000)) << path.toStdString();
    return got.value_or(Probe::Available);
  };
  EXPECT_EQ(probe(rest, QStringLiteral("/api/v1/exports")), Probe::Available);
  EXPECT_EQ(probe(rest, QStringLiteral("/api/v1/bookmarks")), Probe::ServerPending);
  EXPECT_EQ(probe(rest, QStringLiteral("/api/v1/audit")), Probe::NoPermission);

  // 연결 실패 — 서버를 닫는다
  server.close();
  rest.setTimeoutMs(3000);
  EXPECT_EQ(probe(rest, QStringLiteral("/api/v1/exports")), Probe::Error);

  // context 가 사라지면 부르지 않는다
  bool called = false;
  {
    QObject gone;
    featureProbe(&rest, QStringLiteral("/api/v1/exports"), &gone, [&](Probe, const net::ApiResult&) { called = true; });
  }
  QTest::qWait(200);
  EXPECT_FALSE(called);
}

TEST_F(KitTest, ToastUndoAndExpiry) {
  ui::MainWindow host;
  host.resize(1000, 700);
  int undone = 0;
  Toast* t = Toast::post(&host, QStringLiteral("'정문 감시' 닫힘"), [&] { ++undone; });
  QSignalSpy dismissed(t, &Toast::dismissed);
  auto* undo = t->findChild<QPushButton*>(QStringLiteral("toastUndo"));
  ASSERT_NE(undo, nullptr);
  EXPECT_EQ(undo->text(), QStringLiteral("되돌리기"));
  EXPECT_EQ(undo->focusPolicy(), Qt::NoFocus);  // 포커스를 빼앗지 않는다
  EXPECT_EQ(t->width(), 360);
  EXPECT_GT(t->x(), host.width() / 2);  // 오른쪽 아래
  undo->click();
  EXPECT_EQ(undone, 1);
  EXPECT_EQ(dismissed.count(), 1);
  EXPECT_TRUE(t->isDismissed());
  t->undo();  // 이미 닫혔으면 다시 되돌리지 않는다
  EXPECT_EQ(undone, 1);

  // 시간이 지나면 되돌리지 않고 사라진다
  int late = 0;
  Toast* expiring = Toast::post(&host, QStringLiteral("타일 비움"), [&] { ++late; });
  QPointer<Toast> alive(expiring);
  expiring->setDuration(50);
  EXPECT_TRUE(waitFor([&] { return alive.isNull(); }, 5000));
  EXPECT_EQ(late, 0);

  // 정보 토스트는 되돌리기 버튼이 없다 · 최대 3개(넘치면 오래된 것부터 닫음)
  QList<Toast*> shown;
  for (int i = 0; i < 4; ++i) shown << Toast::post(&host, QStringLiteral("알림 %1").arg(i));
  EXPECT_EQ(shown[0]->findChild<QPushButton*>(QStringLiteral("toastUndo")), nullptr);
  EXPECT_TRUE(shown[0]->isDismissed());
  for (int i = 1; i < 4; ++i) EXPECT_FALSE(shown[i]->isDismissed());
  // 새 것이 아래
  EXPECT_LT(shown[2]->y(), shown[3]->y());
  EXPECT_LT(shown[1]->y(), shown[2]->y());
}

TEST_F(KitTest, DangerConfirmNeedsExactName) {
  DangerConfirm d(QStringLiteral("녹화 끄기"), QStringLiteral("끄는 동안 녹화 공백이 생깁니다."), QStringLiteral("정문 PTZ-01"),
                  QStringLiteral("녹화 끄기"));
  EXPECT_TRUE(d.cancelButton()->isDefault());  // Enter 로 실행되지 않는다
  EXPECT_FALSE(d.executeButton()->isDefault());
  EXPECT_EQ(d.executeButton()->property("kind").toString(), QStringLiteral("danger"));
  EXPECT_FALSE(d.executeButton()->isEnabled());

  d.nameEdit()->setText(QStringLiteral("정문 PTZ-01"));
  EXPECT_FALSE(d.executeButton()->isEnabled());  // 사유가 없다
  d.reasonEdit()->setText(QStringLiteral("  "));
  EXPECT_FALSE(d.executeButton()->isEnabled());  // 공백만은 사유가 아니다
  d.reasonEdit()->setText(QStringLiteral("카메라 교체"));
  EXPECT_TRUE(d.executeButton()->isEnabled());
  EXPECT_EQ(d.reason(), QStringLiteral("카메라 교체"));

  for (const char* wrong : {"정문 PTZ-0", "정문 ptz-01", "정문 PTZ-01 ", "정문 PTZ-02"}) {
    d.nameEdit()->setText(QString::fromUtf8(wrong));
    EXPECT_FALSE(d.executeButton()->isEnabled()) << wrong;
  }
  d.nameEdit()->setText(QStringLiteral("정문 PTZ-01"));
  QSignalSpy accepted(&d, &QDialog::accepted);
  d.executeButton()->click();
  EXPECT_EQ(accepted.count(), 1);

  DangerConfirm no_reason(QStringLiteral("볼륨 제거"), QStringLiteral("이 볼륨의 녹화가 지워집니다."), QStringLiteral("vol-2"),
                          QStringLiteral("제거"));
  no_reason.setReasonRequired(false);
  no_reason.nameEdit()->setText(QStringLiteral("vol-2"));
  EXPECT_TRUE(no_reason.executeButton()->isEnabled());
}

TEST_F(KitTest, FormatTime) {
  const QDateTime t(QDate(2026, 10, 23), QTime(14, 32, 7, 118), QTimeZone::UTC);
  const qint64 us = t.toMSecsSinceEpoch() * 1000 + 456;
  const QTimeZone utc = QTimeZone::UTC;
  EXPECT_EQ(formatTime(us, TimeFormat::DateTime, utc), QStringLiteral("2026-10-23 14:32:07"));
  EXPECT_EQ(formatTime(us, TimeFormat::Date, utc), QStringLiteral("2026-10-23"));
  EXPECT_EQ(formatTime(us, TimeFormat::Time, utc), QStringLiteral("14:32:07"));
  EXPECT_EQ(formatTime(us, TimeFormat::TimeMillis, utc), QStringLiteral("14:32:07.118"));
  // 표준시를 따른다(UTC+9 면 날짜가 바뀔 수 있다)
  EXPECT_EQ(formatTime(us, TimeFormat::DateTime, QTimeZone(9 * 3600)), QStringLiteral("2026-10-23 23:32:07"));
  const qint64 late = QDateTime(QDate(2026, 10, 23), QTime(20, 0), QTimeZone::UTC).toMSecsSinceEpoch() * 1000;
  EXPECT_EQ(formatTime(late, TimeFormat::Date, QTimeZone(9 * 3600)), QStringLiteral("2026-10-24"));
  EXPECT_EQ(formatTime(0), QStringLiteral("—"));
  EXPECT_EQ(formatTime(-5), QStringLiteral("—"));
  EXPECT_EQ(formatTime(us).size(), 19);  // 고정 폭
}

TEST_F(KitTest, RequirePermissionDisablesWithReason) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  server.route("POST", "/api/v1/auth/login", [&](const FakeHttpServer::Request&) {
    return Response::json(200, {{"token", "tok"},
                                {"user", {{"id", "u1"}, {"username", "op"}}},
                                {"permissions", json::array({"export"})},
                                {"cluster", {{"nodes", json::array({{{"id", "A"}, {"url", ss(server.url().toString())},
                                                                     {"media", "nvr://127.0.0.1:1"}, {"role", "active"}}})}}}});
  });
  server.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  net::SessionManager session;
  QWidget panel;
  QPushButton export_button(QStringLiteral("내보내기"), &panel);
  export_button.setToolTip(QStringLiteral("구간을 파일로 내보내기"));
  QPushButton audit_button(QStringLiteral("감사"), &panel);
  requirePermission(&export_button, &session, QStringLiteral("export"), QStringLiteral("EXPORT"));
  requirePermission(&audit_button, &session, QStringLiteral("audit.view"));
  // 로그인 전에는 권한이 없다
  EXPECT_FALSE(export_button.isEnabled());
  EXPECT_EQ(export_button.toolTip(), QStringLiteral("권한: EXPORT 필요"));

  session.login({server.url().toString()}, QStringLiteral("op"), QStringLiteral("pw"));
  ASSERT_TRUE(waitFor([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
  EXPECT_TRUE(export_button.isEnabled());
  EXPECT_EQ(export_button.toolTip(), QStringLiteral("구간을 파일로 내보내기"));  // 원래 툴팁으로
  EXPECT_FALSE(audit_button.isEnabled());  // 숨기지 않고 비활성
  EXPECT_FALSE(audit_button.isHidden());
  EXPECT_EQ(audit_button.toolTip(), QStringLiteral("권한: audit.view 필요"));
}

TEST_F(KitTest, BadgesAndButtons) {
  Badge rec(BadgeKind::Recording, QStringLiteral("REC"));
  EXPECT_EQ(rec.text(), QStringLiteral("REC"));
  EXPECT_EQ(rec.height(), 20);
  EXPECT_EQ(rec.accessibleName(), QStringLiteral("REC"));
  EXPECT_TRUE(rec.styleSheet().contains(ui::ThemeManager::instance().color(u"bb").name()));
  // 빨강의 두 뜻은 모양으로 가른다
  EXPECT_NE(badgeIcon(BadgeKind::Recording), badgeIcon(BadgeKind::Error));
  EXPECT_NE(badgeIcon(BadgeKind::Event), badgeIcon(BadgeKind::Warning));
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  EXPECT_TRUE(rec.styleSheet().contains(ui::themeColor(ui::Theme::Light, u"bb").name()));

  EXPECT_EQ(std::unique_ptr<QPushButton>(primaryButton(QStringLiteral("적용")))->property("kind").toString(),
            QStringLiteral("primary"));
  EXPECT_EQ(std::unique_ptr<QPushButton>(ghostButton(QStringLiteral("닫기")))->property("kind").toString(),
            QStringLiteral("ghost"));
  EXPECT_FALSE(std::unique_ptr<QPushButton>(secondaryButton(QStringLiteral("취소")))->property("kind").isValid());
  std::unique_ptr<QToolButton> search(iconButton(QStringLiteral("magnifying-glass"), QStringLiteral("검색"), nullptr, IconSize::Small,
                                              QKeySequence(QStringLiteral("Ctrl+F"))));
  EXPECT_EQ(search->size(), QSize(24, 24));
  EXPECT_EQ(search->accessibleName(), QStringLiteral("검색"));
  EXPECT_TRUE(search->toolTip().startsWith(QStringLiteral("검색 (")));
  EXPECT_FALSE(search->icon().isNull());
}

// 서버 404 꼴(U-054 K1 ②): 라우트가 없으면 오류 처리기가 details 없이 「Not Found」(api_server.cpp set_error_handler), 항목이 없으면
// 핸들러가 details.reason 을 싣는다(routes_event_get.cpp no_snapshot). reason 이 있으면 그 항목만 없음(Error) — 서버 준비 중이 아니다.
TEST_F(KitTest, NotFoundWithReasonIsItemMissingNotServerPending) {
  net::ApiResult snap;
  snap.status = 404;
  snap.error = {404, QStringLiteral("not_found"), QStringLiteral("이 이벤트의 스냅샷이 없다")};
  snap.body = json::parse(R"({"error":{"code":"not_found","message":"이 이벤트의 스냅샷이 없다","details":{"reason":"no_snapshot"}}})");
  EXPECT_EQ(classifyProbe(snap), Probe::Error);
  net::ApiResult route;
  route.status = 404;
  route.error = {404, QStringLiteral("not_found"), QStringLiteral("Not Found")};
  route.body = json::parse(R"({"error":{"code":"not_found","message":"Not Found"}})");
  EXPECT_EQ(classifyProbe(route), Probe::ServerPending);

  // 본문 바이트만 있는 호출(썸네일 JPEG 등 RestClient 밖)도 같은 판정
  const QByteArray no_snapshot = R"({"error":{"code":"not_found","message":"x","details":{"reason":"no_snapshot"}}})";
  EXPECT_EQ(classifyStatus(404, no_snapshot), Probe::Error);
  EXPECT_EQ(classifyStatus(404, R"({"error":{"code":"not_found","message":"Not Found"}})"), Probe::ServerPending);
  EXPECT_EQ(classifyStatus(404, QByteArray()), Probe::ServerPending);
  EXPECT_EQ(classifyStatus(404, "<html>not found</html>"), Probe::ServerPending);
  EXPECT_EQ(classifyStatus(501, QByteArray()), Probe::ServerPending);
  EXPECT_EQ(classifyStatus(403, R"({"error":{"code":"forbidden","message":"x","details":{"reason":"outside_window"}}})"),
            Probe::NoPermission);
  EXPECT_EQ(classifyStatus(200, "jpeg"), Probe::Available);
  EXPECT_EQ(classifyStatus(0, QByteArray()), Probe::Error);
}
