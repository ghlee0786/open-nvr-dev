// S15 단축키 화면 시험(offscreen) — 와이어프레임 DCLogic 핸들러마다 상태 전환을 확인한다.
//   k.edit(키 칸 → 바꾸기 띠 · 행 sel) · 키 누르기(하나짜리 · 숫자 묶음 · 방향 묶음은 고르기만) · op.pick(고르기 · 대안 키)
//   · stopEdit([닫기] · Esc) · cf.fix([바꾸기] → 더 깊은 쪽) · 저장 꺼짐 + 툴팁 · sb.pick(범위 필터) · askReset / cancelReset
//   / doReset(2차 확인 띠 · 되돌리기 토스트) · save(레지스트리 · 화면 구성 · LayoutSync 저장됨 · 실패 띠 · 다시 시도 · 버리기)
//   · 서버 전환 중 잠금 · qq.pick(예시) · 팔레트 화살표 · Enter → 의도 · 동작 실행 · 화면 진입 · 범위 밖 흐림 · 결과 없음
//   · 불러오는 중 자리표시 · 카메라 목록 오류 + 다시 시도 · 인쇄용 요약 · 테마 · 설치(F1)
//   · 와이어프레임 대조용 1440×900 그림(data/e2e/s15/shortcuts.png).
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QDockWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QToolButton>
#include <QTableWidget>
#include <QTest>
#include <QTextBrowser>
#include <QTimer>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "common/layout_remote.h"
#include "common/resource_types.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/shortcuts/palette_preview.h"
#include "screens/shortcuts/shortcuts_page.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "screens/shortcuts/input_devices.h"
#include "ui/app_bar.h"
#include "ui/icons.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::shortcuts;
using nlohmann::json;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using Response = FakeHttpServer::Response;
using Save = ShortcutsPage::SaveState;

namespace {

QKeySequence ks(const char* s) { return QKeySequence::fromString(QLatin1StringView(s), QKeySequence::PortableText); }

class FakeRemote : public ILayoutRemote {
 public:
  json server = json{{"version", 0}};
  bool is_online = true;
  int puts = 0;

  void fetch(std::function<void(LayoutRemoteResult)> done) override {
    QTimer::singleShot(0, this, [this, done] {
      LayoutRemoteResult r;
      r.status = is_online ? LayoutRemoteResult::Status::Ok : LayoutRemoteResult::Status::Offline;
      if (is_online) r.layout = server;
      done(r);
    });
  }
  void put(const json& layout, int64_t, std::function<void(LayoutRemoteResult)> done) override {
    ++puts;
    QTimer::singleShot(0, this, [this, layout, done] {
      LayoutRemoteResult r;
      if (!is_online) {
        r.status = LayoutRemoteResult::Status::Offline;
      } else {
        const int64_t next = server.value("version", int64_t{0}) + 1;
        server = layout;
        server["version"] = next;
        r.status = LayoutRemoteResult::Status::Ok;
        r.layout = server;
      }
      done(r);
    });
  }
  bool online() const override { return is_online; }
  void setOnline(bool on) {
    is_online = on;
    emit onlineChanged(on);
  }
};

// 충돌 없는 작은 키맵(저장 흐름용) — 와이어프레임의 예와 같은 짝
void registerSmall(actions::ActionRegistry& r) {
  r.add({QStringLiteral("app.palette"), QStringLiteral("명령 팔레트"), ks("Ctrl+K"), actions::Scope::Global});
  r.add({QStringLiteral("workspace.playback"), QStringLiteral("작업 공간: 재생"), ks("Ctrl+Shift+P"), actions::Scope::Global});
  r.add({QStringLiteral("workspace.settings"), QStringLiteral("작업 공간: 설정"), ks("Ctrl+Shift+S"), actions::Scope::Global});
  r.add({QStringLiteral("tab.rotation.toggle"), QStringLiteral("탭 순환 켜기/끄기"), ks("Ctrl+R"), actions::Scope::Grid});
  r.add({QStringLiteral("tile.restore"), QStringLiteral("타일 복원"), ks("Esc"), actions::Scope::Grid});
  r.add({QStringLiteral("live.snapshot"), QStringLiteral("스냅샷"), ks("S"), actions::Scope::Live});
  r.add({QStringLiteral("playback.snapshot"), QStringLiteral("재생 스냅샷"), ks("S"), actions::Scope::Playback});
  r.add({QStringLiteral("playback.goto_time"), QStringLiteral("시각으로 이동"), ks("Ctrl+G"), actions::Scope::Playback});
  r.add({QStringLiteral("ptz.up"), QStringLiteral("PTZ 위로"), QKeySequence(Qt::KeypadModifier | Qt::Key_8), actions::Scope::Ptz});
  r.add({QStringLiteral("alarm.ack"), QStringLiteral("알람 확인"), {}, actions::Scope::Alarm});
}

// 조립된 앱의 레지스트리 — registerDefaults + 다른 화면 모듈이 설치 때 등록하는 동작(client-batch 의 discovery · export ·
// multimonitor · live · alarm install 과 같은 id · 이름 · 키 · 범위). old_ptz = PTZ 프리셋을 옛 기본 키(Ctrl+1…9)로 먼저 등록해
// 위계 충돌이 있는 키맵을 만든다(add 는 이미 있는 id 를 덮지 않는다).
void registerApp(actions::ActionRegistry& r, bool old_ptz = false) {
  using actions::Scope;
  if (old_ptz)
    for (int n = 1; n <= 9; ++n)
      r.add({QStringLiteral("ptz.preset.%1").arg(n), QStringLiteral("PTZ 프리셋 %1").arg(n), QKeySequence(Qt::CTRL | Qt::Key(Qt::Key_0 + n)),
             Scope::Ptz});
  actions::registerDefaults(r);
  r.add({QStringLiteral("camera.add"), QStringLiteral("카메라 추가"), ks("Ctrl+Shift+D"), Scope::Global});
  r.add({QStringLiteral("export.open"), QStringLiteral("내보내기…"), {}, Scope::Global});
  r.add({QStringLiteral("download.open"), QStringLiteral("녹화 다운로드…"), ks("Ctrl+Shift+X"), Scope::Global});
  r.add({QStringLiteral("export.requests"), QStringLiteral("반출 요청…"), {}, Scope::Global});
  r.add({QStringLiteral("window.detach.new"), QStringLiteral("현재 탭을 새 창으로 분리"), ks("Ctrl+Shift+N"), Scope::Grid});
  for (int n = 1; n <= 2; ++n)
    r.add({QStringLiteral("window.send.%1").arg(n), QStringLiteral("현재 탭을 모니터 %1 로 보내기").arg(n), {}, Scope::Grid});
  r.add({QStringLiteral("window.send.fullscreen"), QStringLiteral("보낸 뒤 전체 화면"), {}, Scope::Global});
  r.add({QStringLiteral("monitors.arrange"), QStringLiteral("창 배치"), ks("Ctrl+Shift+W"), Scope::Global});
  r.add({QStringLiteral("live.undo"), QStringLiteral("되돌리기(탭 닫기)"), ks("Ctrl+Z"), Scope::Grid});
  r.add({QStringLiteral("live.events.toggle"), QStringLiteral("실시간 이벤트 패널"), ks("Ctrl+E"), Scope::Live});
  r.add({QStringLiteral("alarm.done"), QStringLiteral("알람 조치 완료(메모 필수)"), ks("F9"), Scope::Alarm});
  r.add({QStringLiteral("alarm.false_alarm"), QStringLiteral("알람 오경보로 닫기"), ks("F10"), Scope::Alarm});
  r.add({QStringLiteral("alarm.next"), QStringLiteral("다음 알람"), ks("F12"), Scope::Alarm});
}

class FakeProbe : public InputProbe {
 public:
  JoystickState joy;
  bool keyboard = false, wheel = true;
  JoystickState joystick() override { return joy; }
  bool cctvKeyboard() override { return keyboard; }
  bool mouse() override { return wheel; }
};

class ShortcutsPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [this](const auto&) {
      if (cameras_status_ != 200) return Response::error(cameras_status_, QStringLiteral("x"), QStringLiteral("x"));
      json cams = json::array({{{"id", "c6"}, {"name", "주차 BulletCam6"}, {"ip", "10.0.0.6"}, {"region_id", "ra"}},
                               {{"id", "c7"}, {"name", "주차 BulletCam7"}, {"ip", "10.0.0.7"}, {"region_id", "ra"}}});
      // 권한이 없으면 서버가 거른다(와이어프레임 4번째 예시 "정문 PTZ-09" → 결과 없음)
      if (!hide_c9_) cams.push_back({{"id", "c9"}, {"name", "정문 PTZ-09"}, {"ip", "10.0.0.9"}, {"region_id", ""}});
      return Response::json(200, cams);
    });
    http_.route("GET", "/api/v1/groups", [](const auto&) {
      return Response::json(200, json::array({{{"id", "g1"}, {"name", "주차 관제"}, {"members", {"c6", "c7", "c9"}}}}));
    });
    http_.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "rp"}, {"parent_id", ""}, {"name", "주차장"}},
                                              {{"id", "ra"}, {"parent_id", "rp"}, {"name", "지상 A구역"}}}));
    });
    rest_.setBaseUrl(http_.url());
    const QString t1 = model_.addTab(QStringLiteral("정문 감시"));
    model_.setGridSize(t1, 2, 2);
    model_.setCellCamera(t1, 0, 0, QStringLiteral("c9"));
    const QString t2 = model_.addTab(QStringLiteral("주차장"));
    model_.setTabDwell(t2, 15);
    const QString t3 = model_.addTab(QStringLiteral("야간 순찰"));
    model_.setTabDwell(t3, 30);
    model_.setTabInRotation(t1, false);
  }

  enum class Reg { Small, App, AppOldPtz };
  std::unique_ptr<ShortcutsPage> page(Reg reg = Reg::Small, layout::LayoutSync* sync = nullptr) {
    if (reg == Reg::Small)
      registerSmall(registry_);
    else
      registerApp(registry_, reg == Reg::AppOldPtz);
    auto p = std::make_unique<ShortcutsPage>(ShortcutsPage::Deps{&registry_, &model_, sync, &rest_, nullptr, &probe_});
    p->setNow(QDateTime(QDate(2026, 10, 23), QTime(14, 33)));
    p->resize(1440, 860);
    p->show();
    const qsizetype cams = hide_c9_ ? 2 : 3;
    EXPECT_TRUE(waitFor([&] { return p->preview()->sources().cameras.size() == cams; }));
    return p;
  }

  // 주 창(1440×900)에 설정 › 단축키를 연다 — 다른 화면이 채울 빈 도크는 숨기고 AppBar 자원 배지에 가짜 값
  ShortcutsPage* openInWindow(ui::MainWindow& window, screens::ScreenHost& host) {
    screens::installShortcuts({nullptr, &rest_, &model_, nullptr, &registry_, &window, nullptr, nullptr, &host});
    window.resize(1440, 900);
    for (QDockWidget* d : {window.leftDock(), window.rightDock()})
      if (d && !d->widget()) d->hide();
    ResourceSnapshot snap;
    snap.taken_us = 1;
    for (const auto& [kind, pct] : {std::pair{ResourceKind::Cpu, 18.0}, std::pair{ResourceKind::Gpu, 31.0}, std::pair{ResourceKind::Ram, 39.0},
                                    std::pair{ResourceKind::Disk, 62.0}, std::pair{ResourceKind::Net, 12.0}}) {
      ResourceMetric m;
      m.kind = kind;
      m.percent = pct;
      snap.metrics << m;
    }
    window.appBar()->setResources(snap);
    window.show();
    host.invoke(QStringLiteral("shortcuts.open"));
    return window.findChild<ShortcutsPage*>(QStringLiteral("S15"));
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static QString text(QWidget* root, const QString& name) { return find<QLabel>(root, name)->text(); }
  static bool shown(QWidget* root, const QString& name) {
    QWidget* w = root->findChild<QWidget*>(name);
    return w && w->isVisible();
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  actions::ActionRegistry registry_;
  layout::LayoutModel model_;
  FakeProbe probe_;
  int cameras_status_ = 200;
  bool hide_c9_ = false;
};

}  // namespace

// 조립된 앱의 동작으로 — 와이어프레임처럼 기본 키맵은 충돌 없음, 처음 상태(스냅샷 = Ctrl+Shift+S)는 1건
TEST_F(ShortcutsPageTest, TableListsEveryActionWithScopePath) {
  auto p = page(Reg::App);
  EXPECT_EQ(p->objectName(), QStringLiteral("S15"));
  EXPECT_EQ(find<ui::kit::ScreenState>(p.get(), QStringLiteral("S15-state"))->state(), ui::kit::ScreenState::State::Ready);
  auto* table = find<QTableWidget>(p.get(), QStringLiteral("S15-02-table"));
  // 표의 한 줄 = 와이어프레임 defs 한 줄(묶음). 모든 동작이 어느 줄엔가 든다.
  const qsizetype n = p->entries().size();
  EXPECT_LT(n, registry_.all().size());
  EXPECT_EQ(table->rowCount(), n);
  EXPECT_EQ(p->rowIds().size(), n);
  for (const actions::ActionDef& d : registry_.all()) EXPECT_FALSE(p->entryOf(d.id).isEmpty()) << d.id.toStdString();
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-count")), QStringLiteral("동작 %1 · 바꾼 키 0").arg(n));
  // 순서 = 범위 → 와이어프레임 defs 순서(전역: 팔레트 · 작업 공간 4 · 창 배치 · 카메라 검색 · 녹화 다운로드 · 트리 검색 · 전체 화면 · 도움말 · 잠금)
  EXPECT_EQ(p->rowIds().mid(0, 12),
            (QStringList{"app.palette", "workspace.live", "workspace.playback", "workspace.events", "workspace.settings", "monitors.arrange",
                         "camera.add", "download.open", "tree.search", "app.fullscreen", "help.shortcuts", "app.lock"}));
  EXPECT_EQ(table->item(6, 1)->text(), QStringLiteral("카메라 검색"));
  EXPECT_EQ(table->item(7, 1)->text(), QStringLiteral("녹화 다운로드"));
  const qsizetype live = p->rowIds().indexOf(QStringLiteral("live.snapshot")), grid = p->rowIds().indexOf(QStringLiteral("tab.new"));
  EXPECT_LT(live, grid);
  EXPECT_LT(p->rowIds().indexOf(QStringLiteral("alarm.done")), p->rowIds().indexOf(QStringLiteral("alarm.ack")));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-alarm.done"))->text(), QStringLiteral("F9"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-live.latency_overlay"))->text(), QStringLiteral("Ctrl+Shift+I"));
  const int ptz_row = int(p->rowIds().indexOf(QStringLiteral("ptz.move")));
  EXPECT_EQ(table->item(ptz_row, 0)->text(), QStringLiteral("라이브 › 그리드 › PTZ"));
  EXPECT_EQ(table->item(ptz_row, 1)->text(), QStringLiteral("팬 · 틸트"));
  EXPECT_EQ(table->item(ptz_row, 3)->text(), QStringLiteral("ptz.move"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-ptz.move"))->text(), QStringLiteral("숫자패드 8 2 4 6"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-grid.layout"))->text(), QStringLiteral("Ctrl+1…8"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-ptz.preset"))->text(), QStringLiteral("P 다음 숫자"));
  // S15: Esc 는 「닫기 · 한 단계 뒤로」(app.back, 전역)가 단계별로 갖고, 타일 복원은 키가 없다. 설정 저장은 설정 범위의 Ctrl+S.
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-app.back"))->text(), QStringLiteral("Esc · 단계별"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-tile.restore"))->text(), keyLabel(QKeySequence()));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-settings.save"))->text(), QStringLiteral("Ctrl+S"));
  EXPECT_EQ(table->item(int(p->rowIds().indexOf(QStringLiteral("settings.save"))), 0)->text(), QStringLiteral("설정"));
  // id 칸은 잘리지 않는다(내용 폭) — 가장 긴 id 도 다 보인다
  const QFontMetrics fm(table->item(0, 3)->font());
  for (int r = 0; r < table->rowCount(); ++r)
    EXPECT_GE(table->columnWidth(3), fm.horizontalAdvance(table->item(r, 3)->text())) << table->item(r, 3)->text().toStdString();

  // 기본 키맵 = 충돌 없음 · 저장 켜짐
  EXPECT_TRUE(p->conflicts().isEmpty());
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-03-ok")));
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-03-conflicts")));
  auto* save = find<QPushButton>(p.get(), QStringLiteral("S15-02-save"));
  EXPECT_TRUE(save->isEnabled());
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-status")), QStringLiteral("저장 전"));

  // 와이어프레임 처음 상태 — 스냅샷 op.pick(Ctrl+Shift+S) → 충돌 1건 · 저장 꺼짐 · 행 bb
  p->startEdit(QStringLiteral("live.snapshot"));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-opt-1")), Qt::LeftButton);
  p->stopEdit();
  ASSERT_EQ(p->conflicts().size(), 1);
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-head")), QStringLiteral("충돌 1건 · 저장할 수 없음"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-key-0")), QStringLiteral("Ctrl+Shift+S"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-a-0")), QStringLiteral("전역 · 설정 작업 공간"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-b-0")), QStringLiteral("라이브 · 스냅샷"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-count")), QStringLiteral("동작 %1 · 바꾼 키 1").arg(n));
  EXPECT_FALSE(save->isEnabled());
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-status")), QStringLiteral("저장 안 됨"));
  EXPECT_EQ(table->item(int(p->rowIds().indexOf(QStringLiteral("live.snapshot"))), 1)->background().color(),
            ui::themeColor(ui::Theme::Dark, u"bb"));
  // cf.fix → 더 깊은 쪽(라이브 · 스냅샷) 바꾸기 띠 → 기본 S 고르기 → 풀림
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-03-fix-0")), Qt::LeftButton);
  EXPECT_EQ(p->editing(), QStringLiteral("live.snapshot"));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-opt-0")), Qt::LeftButton);
  EXPECT_TRUE(p->conflicts().isEmpty());
  EXPECT_TRUE(save->isEnabled());
}

// PTZ 프리셋이 옛 기본 키(Ctrl+1…9)인 키맵 — 위계 충돌 1건을 사실대로 보이고 [바꾸기] 로 푼다.
TEST_F(ShortcutsPageTest, RegistryPtzPresetConflictCanBeFixed) {
  auto p = page(Reg::AppOldPtz);
  auto* table = find<QTableWidget>(p.get(), QStringLiteral("S15-02-table"));
  const qsizetype n = p->entries().size();
  ASSERT_EQ(p->conflicts().size(), 1);
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-03-conflicts")));
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-03-ok")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-head")), QStringLiteral("충돌 1건 · 저장할 수 없음"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-key-0")), QStringLiteral("Ctrl+1…8"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-a-0")), QStringLiteral("그리드 · 분할 프리셋 1~8번째"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-b-0")), QStringLiteral("PTZ · 프리셋 이동"));
  auto* save = find<QPushButton>(p.get(), QStringLiteral("S15-02-save"));
  EXPECT_FALSE(save->isEnabled());
  EXPECT_EQ(save->toolTip(), QStringLiteral("충돌을 먼저 풀어야 저장할 수 있음"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-status")), QStringLiteral("저장 안 됨"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-ptz.preset"))->property("keyState").toString(),
            QStringLiteral("conflict"));
  EXPECT_EQ(table->item(int(p->rowIds().indexOf(QStringLiteral("ptz.preset"))), 1)->background().color(),
            ui::themeColor(ui::Theme::Dark, u"bb"));

  // cf.fix [바꾸기] → 더 깊은 쪽(PTZ 프리셋) 키 바꾸기 띠 — 고르기: 기본(충돌) · P 다음 숫자 · 키 없음
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-03-fix-0")), Qt::LeftButton);
  EXPECT_EQ(p->editing(), QStringLiteral("ptz.preset"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-edit-name")), QStringLiteral("프리셋 이동"));
  const auto opts = p->editOptions();
  ASSERT_EQ(opts.size(), 3);
  EXPECT_EQ(opts[0].label, QStringLiteral("Ctrl+1…9 · 기본 · 충돌"));
  EXPECT_TRUE(opts[0].conflict);
  EXPECT_TRUE(opts[0].on);
  EXPECT_EQ(opts[1].label, QStringLiteral("P 다음 숫자"));
  EXPECT_EQ(opts[2].label, QStringLiteral("키 없음"));
  // op.pick → 충돌이 풀리고 저장이 켜진다(바꾼 키 1 — 묶음은 한 줄)
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-opt-1")), Qt::LeftButton);
  EXPECT_TRUE(p->conflicts().isEmpty());
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-03-ok")));
  EXPECT_TRUE(save->isEnabled());
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-count")), QStringLiteral("동작 %1 · 바꾼 키 1").arg(n));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-ptz.preset"))->text(), QStringLiteral("P 다음 숫자"));
  EXPECT_EQ(p->draftKey(QStringLiteral("ptz.preset.3")), QKeySequence(Qt::Key_P, Qt::Key_3));
  // 저장 → 레지스트리도 받아들인다
  QTest::mouseClick(save, Qt::LeftButton);
  EXPECT_EQ(p->saveState(), Save::Saved);
  EXPECT_EQ(registry_.key(QStringLiteral("ptz.preset.3")), QKeySequence(Qt::Key_P, Qt::Key_3));
  EXPECT_TRUE(p->editing().isEmpty());

  // 방향 묶음은 눌러서 바꾸지 않고 고르기만
  p->startEdit(QStringLiteral("ptz.up"));
  EXPECT_EQ(p->editing(), QStringLiteral("ptz.move"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-edit-hint")), QStringLiteral("묶음 키 · 고르기"));
  QTest::keyClick(find<QWidget>(p.get(), QStringLiteral("S15-02-edit")), Qt::Key_W);
  EXPECT_EQ(p->draftKey(QStringLiteral("ptz.up")), QKeySequence(Qt::KeypadModifier | Qt::Key_8));
  // 숫자 묶음은 같은 수식 키 + 1…n
  p->startEdit(QStringLiteral("grid.layout"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-edit-hint")), QStringLiteral("키를 누르세요 · 또는 고르기"));
  QTest::keyClick(find<QWidget>(p.get(), QStringLiteral("S15-02-edit")), Qt::Key_1, Qt::ControlModifier | Qt::ShiftModifier);
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-grid.layout"))->text(), QStringLiteral("Ctrl+Shift+1…8"));
}

TEST_F(ShortcutsPageTest, EditBandCapturesKeysAndOptions) {
  auto p = page();
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-03-ok")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-ok")), QStringLiteral("✓ 충돌 없음"));
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-02-edit")));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S15-02-status"))->property("saveState").toString(), QStringLiteral("clean"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S15-02-reset"))->isEnabled());

  // 키 칸 → 바꾸기 띠
  auto* key = find<QPushButton>(p.get(), QStringLiteral("S15-02-key-live.snapshot"));
  QTest::mouseClick(key, Qt::LeftButton);
  EXPECT_EQ(p->editing(), QStringLiteral("live.snapshot"));
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-02-edit")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-edit-name")), QStringLiteral("스냅샷"));
  EXPECT_EQ(key->property("keyState").toString(), QStringLiteral("editing"));
  // 바꾸는 줄 바탕 = sel
  auto* table = find<QTableWidget>(p.get(), QStringLiteral("S15-02-table"));
  const int snap_row = int(p->rowIds().indexOf(QStringLiteral("live.snapshot")));
  EXPECT_EQ(table->item(snap_row, 1)->background().color(), ui::themeColor(ui::Theme::Dark, u"sel"));
  // 고르기 = 기본 · 설계한 대안 키(와이어프레임 opts: S / Ctrl+Shift+S, 대안은 전역과 충돌) · 키 없음
  ASSERT_EQ(p->editOptions().size(), 3);
  EXPECT_EQ(p->editOptions()[0].label, QStringLiteral("S · 기본"));
  EXPECT_TRUE(p->editOptions()[0].on);
  EXPECT_EQ(p->editOptions()[1].label, QStringLiteral("Ctrl+Shift+S · 충돌"));
  EXPECT_TRUE(p->editOptions()[1].conflict);
  EXPECT_FALSE(p->editOptions()[1].on);
  EXPECT_EQ(p->editOptions()[2].label, QStringLiteral("키 없음"));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S15-02-opt-0"))->property("on").toBool());

  // 키 누르기 — 전역 Ctrl+Shift+S 와 충돌(라이브는 전역 안)
  auto* band = find<QWidget>(p.get(), QStringLiteral("S15-02-edit"));
  QTest::keyClick(band, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
  EXPECT_EQ(p->draftKey(QStringLiteral("live.snapshot")), ks("Ctrl+Shift+S"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-count")), QStringLiteral("동작 10 · 바꾼 키 1"));
  ASSERT_EQ(p->conflicts().size(), 1);
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-03-conflicts")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-head")), QStringLiteral("충돌 1건 · 저장할 수 없음"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-key-0")), QStringLiteral("Ctrl+Shift+S"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-a-0")), QStringLiteral("전역 · 설정 작업 공간"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-b-0")), QStringLiteral("라이브 · 스냅샷"));
  auto* save = find<QPushButton>(p.get(), QStringLiteral("S15-02-save"));
  EXPECT_FALSE(save->isEnabled());
  EXPECT_EQ(save->toolTip(), QStringLiteral("충돌을 먼저 풀어야 저장할 수 있음"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S15-02-status"))->text(), QStringLiteral("저장 안 됨"));
  EXPECT_EQ(key->property("keyState").toString(), QStringLiteral("conflict"));
  EXPECT_TRUE(key->accessibleName().contains(QStringLiteral("충돌")));
  // 고르기: 지금 키(충돌 표시) · 기본 · 키 없음
  ASSERT_EQ(p->editOptions().size(), 3);
  EXPECT_EQ(p->editOptions()[1].label, QStringLiteral("Ctrl+Shift+S · 충돌"));
  EXPECT_TRUE(p->editOptions()[1].on);

  // 나란한 범위의 같은 키는 허용 — 재생 스냅샷 S 와 라이브 S
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-opt-0")), Qt::LeftButton);
  EXPECT_EQ(p->draftKey(QStringLiteral("live.snapshot")), ks("S"));
  EXPECT_TRUE(p->conflicts().isEmpty());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S15-02-status"))->property("saveState").toString(), QStringLiteral("clean"));

  // 수식 키만 누르면 무시, Ctrl+K(앱 단축키)도 새 키로 잡는다
  QTest::keyClick(band, Qt::Key_Control, Qt::ControlModifier);
  EXPECT_EQ(p->draftKey(QStringLiteral("live.snapshot")), ks("S"));
  QTest::keyClick(band, Qt::Key_I, Qt::ShiftModifier);
  EXPECT_EQ(p->draftKey(QStringLiteral("live.snapshot")), ks("Shift+I"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S15-02-status"))->text(), QStringLiteral("저장 전"));
  EXPECT_TRUE(save->isEnabled());

  // Esc = 띠 닫기(키는 그대로)
  QTest::keyClick(band, Qt::Key_Escape);
  EXPECT_TRUE(p->editing().isEmpty());
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-02-edit")));
  EXPECT_EQ(p->draftKey(QStringLiteral("live.snapshot")), ks("Shift+I"));
  // 닫기 단추
  p->startEdit(QStringLiteral("alarm.ack"));
  ASSERT_EQ(p->editOptions().size(), 1);  // 기본이 키 없음
  EXPECT_EQ(p->editOptions()[0].label, QStringLiteral("키 없음 · 기본"));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-edit-close")), Qt::LeftButton);
  EXPECT_TRUE(p->editing().isEmpty());
}

TEST_F(ShortcutsPageTest, ScopeFilter) {
  auto p = page();
  // sb.pick — 단추 9개를 모두 눌러 scope = v 를 본다(그 범위 줄만 · 그 단추만 on)
  const QHash<QString, QStringList> expect = {
      {QStringLiteral("전체"), {}},
      {QStringLiteral("전역"), {"app.palette", "workspace.playback", "workspace.settings"}},
      {QStringLiteral("라이브"), {"live.snapshot"}},
      {QStringLiteral("그리드"), {"tab.rotation.toggle", "tile.restore"}},
      {QStringLiteral("PTZ"), {"ptz.up"}},
      {QStringLiteral("재생"), {"playback.goto_time", "playback.snapshot"}},
      {QStringLiteral("그리드 편집"), {}},
      {QStringLiteral("알람"), {"alarm.ack"}},
      {QStringLiteral("설정"), {}},
  };
  const QStringList names = scopeFilterNames();
  ASSERT_EQ(names.size(), 9);
  for (int i = 0; i < names.size(); ++i) {
    auto* b = find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-%1").arg(i));
    ASSERT_TRUE(b->isEnabled()) << i;
    QTest::mouseClick(b, Qt::LeftButton);
    EXPECT_EQ(p->scopeFilter(), names[i]);
    for (int j = 0; j < names.size(); ++j)
      EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-%1").arg(j))->property("on").toBool(), i == j) << i << "/" << j;
    if (i == 0) {
      EXPECT_EQ(p->rowIds().size(), 10);
    } else {
      QStringList rows = p->rowIds();
      rows.sort();
      EXPECT_EQ(rows, expect.value(names[i])) << names[i].toStdString();
    }
    // 줄이 없는 범위 = 머리줄 + 안내(레지스트리에 없는 범위면 설계의 동작)
    EXPECT_EQ(shown(p.get(), QStringLiteral("S15-02-empty")), p->rowIds().isEmpty()) << names[i].toStdString();
  }
  // 그리드 편집은 이제 레지스트리 범위다(결정 G) — 이 시험 레지스트리에 그 동작이 없으면 「등록된 동작 없음」 만
  p->setScopeFilter(QStringLiteral("그리드 편집"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-empty")), QStringLiteral("이 범위에 등록된 동작 없음"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-6"))->toolTip().contains(QStringLiteral("아직 등록되지 않음")));
  // 설정도 이제 레지스트리 범위다(S15) — 이 시험 레지스트리에 설정 동작이 없으면 「등록된 동작 없음」 만, 단추에 미등록 이유 없음
  p->setScopeFilter(QStringLiteral("설정"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-02-empty")), QStringLiteral("이 범위에 등록된 동작 없음"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-8"))->toolTip().contains(QStringLiteral("아직 등록되지 않음")));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-0")), Qt::LeftButton);
  EXPECT_EQ(p->rowIds().size(), 10);
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-02-empty")));
}

TEST_F(ShortcutsPageTest, ResetAsksThenUndoToast) {
  auto p = page();
  // 바꾼 키가 없으면 askReset 은 띠를 열지 않는다(단추도 꺼짐)
  ASSERT_EQ(p->changedCount(), 0);
  p->askReset();
  EXPECT_FALSE(p->resetAsked());
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-03-reset")));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S15-02-reset"))->isEnabled());
  p->setDraftKey(QStringLiteral("tab.rotation.toggle"), ks("Ctrl+Alt+R"));
  p->setDraftKey(QStringLiteral("ptz.up"), QKeySequence());
  auto* reset = find<QPushButton>(p.get(), QStringLiteral("S15-02-reset"));
  ASSERT_TRUE(reset->isEnabled());
  QTest::mouseClick(reset, Qt::LeftButton);
  EXPECT_TRUE(p->resetAsked());
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-03-reset")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-03-reset-text")), QStringLiteral("바꾼 키 2개를 기본값으로 되돌릴까요?"));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-03-reset-cancel")), Qt::LeftButton);
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-03-reset")));
  EXPECT_EQ(p->changedCount(), 2);

  QTest::mouseClick(reset, Qt::LeftButton);
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-03-reset-apply")), Qt::LeftButton);
  EXPECT_FALSE(p->resetAsked());
  EXPECT_EQ(p->changedCount(), 0);
  EXPECT_EQ(p->draftKey(QStringLiteral("ptz.up")), QKeySequence(Qt::KeypadModifier | Qt::Key_8));
  EXPECT_FALSE(reset->isEnabled());
  // 10초 되돌리기 토스트
  auto* toast = p->findChild<ui::kit::Toast*>();
  ASSERT_NE(toast, nullptr);
  toast->undo();
  EXPECT_EQ(p->changedCount(), 2);
  EXPECT_EQ(p->draftKey(QStringLiteral("tab.rotation.toggle")), ks("Ctrl+Alt+R"));
  p->doReset();  // 확인(askReset) 없이 부르면 아무것도 하지 않는다
  EXPECT_EQ(p->changedCount(), 2);
}

TEST_F(ShortcutsPageTest, SaveWithoutSyncAppliesRegistryAndLayout) {
  auto p = page();
  p->setDraftKey(QStringLiteral("tab.rotation.toggle"), ks("Ctrl+Alt+R"));
  EXPECT_EQ(registry_.key(QStringLiteral("tab.rotation.toggle")), ks("Ctrl+R"));  // 저장 전에는 초안뿐
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-save")), Qt::LeftButton);
  EXPECT_EQ(registry_.key(QStringLiteral("tab.rotation.toggle")), ks("Ctrl+Alt+R"));
  EXPECT_EQ(model_.layout().shortcuts, (std::map<std::string, std::string>{{"tab.rotation.toggle", "Ctrl+Alt+R"}}));
  EXPECT_EQ(p->saveState(), Save::Saved);
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S15-02-status"))->text().startsWith(QStringLiteral("✓ 저장됨 ")));
  EXPECT_FALSE(p->dirty());
  // 다른 곳(다른 PC 병합)에서 레지스트리가 바뀌면 초안도 따른다
  registry_.setUserKey(QStringLiteral("alarm.ack"), ks("F9"));
  EXPECT_EQ(p->draftKey(QStringLiteral("alarm.ack")), ks("F9"));
  EXPECT_FALSE(p->dirty());
}

TEST_F(ShortcutsPageTest, SaveThroughLayoutSyncFailRetryDiscard) {
  FakeRemote remote;
  layout::LayoutSync sync(&model_, &remote, QDir(test::tempDataDir()).filePath(QStringLiteral("layout.json")));
  remote.server = layout::toJson(model_.layout());
  remote.server["version"] = 1;
  sync.setDebounceMs(0);
  sync.start();
  ASSERT_TRUE(waitFor([&] { return !sync.dirty() && model_.layout().version == 1; }));
  ASSERT_EQ(model_.layout().tabs.size(), 3u);
  auto p = page(Reg::Small, &sync);
  p->setSaveTimeoutMs(200);

  // 온라인 저장 → 서버에 shortcuts
  p->setDraftKey(QStringLiteral("tab.rotation.toggle"), ks("Ctrl+Alt+R"));
  p->save();
  ASSERT_TRUE(waitFor([&] { return p->saveState() == Save::Saved; }));
  EXPECT_EQ(remote.server["shortcuts"].value("tab.rotation.toggle", ""), "Ctrl+Alt+R");
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-02-failed")));

  // 오프라인 → 시간 안에 못 올림 → 실패 띠(이 PC 에만 적용)
  remote.setOnline(false);
  p->setDraftKey(QStringLiteral("ptz.up"), QKeySequence());
  p->save();
  EXPECT_EQ(registry_.key(QStringLiteral("ptz.up")), QKeySequence());  // 이 PC 에는 적용
  ASSERT_TRUE(waitFor([&] { return p->saveState() == Save::Failed; }));
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S15-02-failed")));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S15-02-status"))->text(), QStringLiteral("✕ 저장 실패 · 이 PC 에만 적용"));

  // 버리기 → 마지막으로 서버에 저장된 키맵
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-discard")), Qt::LeftButton);
  EXPECT_EQ(registry_.key(QStringLiteral("ptz.up")), QKeySequence(Qt::KeypadModifier | Qt::Key_8));
  EXPECT_EQ(registry_.key(QStringLiteral("tab.rotation.toggle")), ks("Ctrl+Alt+R"));
  EXPECT_EQ(p->saveState(), Save::Clean);
  EXPECT_FALSE(shown(p.get(), QStringLiteral("S15-02-failed")));

  // 다시 실패 → 다시 시도(온라인)
  p->setDraftKey(QStringLiteral("alarm.ack"), ks("F9"));
  p->save();
  ASSERT_TRUE(waitFor([&] { return p->saveState() == Save::Failed; }));
  remote.setOnline(true);
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-retry")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return p->saveState() == Save::Saved; }));
  EXPECT_EQ(remote.server["shortcuts"].value("alarm.ack", ""), "F9");
}

TEST_F(ShortcutsPageTest, PalettePreviewSearchAndActivate) {
  auto p = page();
  PalettePreview* pv = p->preview();
  EXPECT_EQ(pv->examples().size(), 4);
  EXPECT_EQ(pv->examples(), (QStringList{QStringLiteral("주차 재생"), QStringLiteral("어제 14:30"), QStringLiteral("순환"),
                                         QStringLiteral("정문 PTZ-09")}));  // 와이어프레임 qdefs
  EXPECT_EQ(pv->currentExample(), 0);
  EXPECT_TRUE(find<QPushButton>(pv, QStringLiteral("S15-01-example-0"))->property("on").toBool());
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-source")));

  QSignalSpy intents(p.get(), &ShortcutsPage::intentRequested);
  auto* input = find<QLineEdit>(pv, QStringLiteral("S15-01-input"));
  input->setText(QStringLiteral("주차 재생"));
  ASSERT_GE(pv->groups().size(), 2);
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-group-0")), QStringLiteral("카메라"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-0-label")), QStringLiteral("주차 BulletCam6 · 재생 (오늘)"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-0-meta")), QStringLiteral("주차장 › 지상 A구역"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-0-key")), QStringLiteral("Enter"));  // 고른 항목
  EXPECT_TRUE(find<QWidget>(pv, QStringLiteral("S15-01-row-0"))->property("sel").toBool());
  EXPECT_EQ(pv->currentExample(), 0);  // 검색어가 예시 0 과 같으면 그 칩이 on
  input->setText(QStringLiteral("주차 재생 "));
  EXPECT_EQ(pv->currentExample(), -1);  // 손으로 고치면 칩 on 이 풀린다
  input->setText(QStringLiteral("주차 재생"));
  // 아래 화살표 → 두 번째, Enter → 재생 의도
  QTest::keyClick(input, Qt::Key_Down);
  EXPECT_EQ(pv->selected(), 1);
  EXPECT_FALSE(find<QWidget>(pv, QStringLiteral("S15-01-row-0"))->property("sel").toBool());
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-1-label")), QStringLiteral("주차 BulletCam7 · 재생"));
  // 동작 무리: "재생 작업 공간으로"(키 Ctrl+Shift+P) · "탭 주차장으로 이동"(Alt+2)
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-group-1")), QStringLiteral("동작"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-3-label")), QStringLiteral("재생 작업 공간으로"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-3-key")), QStringLiteral("Ctrl+Shift+P"));
  QTest::keyClick(input, Qt::Key_Up);
  QTest::keyClick(input, Qt::Key_Up);  // 맨 위에서 멈춘다
  EXPECT_EQ(pv->selected(), 0);
  QTest::keyClick(input, Qt::Key_Down);
  QTest::keyClick(input, Qt::Key_Return);
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("playback.open"));
  EXPECT_EQ(intents[0][1].toMap().value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c7")});

  // 시각 예시 → 이벤트 검색 의도(누르기)
  QTest::mouseClick(find<QPushButton>(pv, QStringLiteral("S15-01-example-1")), Qt::LeftButton);
  EXPECT_EQ(pv->query(), QStringLiteral("어제 14:30"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-0-label")), QStringLiteral("2026-10-22 14:30:00 재생"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-0-meta")), QStringLiteral("그리드 카메라 1대"));
  QTest::mouseClick(find<QWidget>(pv, QStringLiteral("S15-01-row-1")), Qt::LeftButton);
  ASSERT_EQ(intents.size(), 2);
  EXPECT_EQ(intents[1][0].toString(), QStringLiteral("events.search"));

  // 순환 → 동작(키 표시) + 탭 무리, Enter = 동작 실행
  registry_.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});
  QApplication::processEvents();  // 동작 활성 변화 → 미리보기 다시 계산(묶어서 한 번)
  pv->pickExample(2);
  EXPECT_TRUE(find<QPushButton>(pv, QStringLiteral("S15-01-example-2"))->property("on").toBool());
  EXPECT_FALSE(find<QPushButton>(pv, QStringLiteral("S15-01-example-1"))->property("on").toBool());
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-0-label")), QStringLiteral("탭 순환 켜기 · 끄기"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-0-key")), QStringLiteral("Ctrl+R"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-1-label")), QStringLiteral("순환 규칙 편집"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-1-meta")), QStringLiteral("그리드 편집"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-group-1")), QStringLiteral("탭"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-3-label")), QStringLiteral("야간 순찰"));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-row-3-meta")), QStringLiteral("순환 · 30초"));
  QSignalSpy triggered(registry_.action(QStringLiteral("tab.rotation.toggle")), &QAction::triggered);
  QTest::keyClick(input, Qt::Key_Return);
  EXPECT_EQ(triggered.size(), 1);
  // 화면 진입 항목 → 그리드 편집 의도
  pv->select(1);
  pv->activate();
  ASSERT_EQ(intents.size(), 3);
  EXPECT_EQ(intents[2][0].toString(), QStringLiteral("grid.edit"));
  // 탭 항목 → tabChosen
  QSignalSpy tabs(p.get(), &ShortcutsPage::tabChosen);
  pv->select(2);
  pv->activate();
  ASSERT_EQ(tabs.size(), 1);

  // 범위 밖(비활성) 동작은 흐리게 + 툴팁
  ASSERT_FALSE(find<QWidget>(pv, QStringLiteral("S15-01-row-0"))->property("off").toBool());
  registry_.setActiveScopes({actions::Scope::Live});
  ASSERT_TRUE(waitFor([&] {
    QWidget* r = pv->findChild<QWidget*>(QStringLiteral("S15-01-row-0"));
    return r && r->property("off").toBool();
  }));
  EXPECT_TRUE(find<QWidget>(pv, QStringLiteral("S15-01-row-0"))->toolTip().contains(QStringLiteral("쓸 수 없음")));

  // 결과 없음 · ✕ = 검색어 비움(자주 쓰는 동작)
  input->setText(QStringLiteral("없는것zz"));
  EXPECT_TRUE(shown(pv, QStringLiteral("S15-01-empty")));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-empty-hint")), QStringLiteral("이름 · IP · 시각으로 찾아 보세요"));
  EXPECT_EQ(pv->selected(), -1);
  QTest::mouseClick(find<QWidget>(pv, QStringLiteral("S15-01-close")), Qt::LeftButton);
  EXPECT_TRUE(pv->query().isEmpty());
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-empty")));
}

TEST_F(ShortcutsPageTest, PaletteSourceErrorAndRetry) {
  cameras_status_ = 500;
  registerSmall(registry_);
  ShortcutsPage p({&registry_, &model_, nullptr, &rest_, nullptr});
  p.show();
  PalettePreview* pv = p.preview();
  // 받는 중 = 결과 자리에 자리표시 막대(결과 · 결과 없음은 숨김)
  EXPECT_EQ(pv->sourceState(), QStringLiteral("loading"));
  EXPECT_TRUE(shown(pv, QStringLiteral("S15-01-loading")));
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-results")));
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-empty")));
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(pv, QStringLiteral("S15-01-source"))->property("sourceState") == QStringLiteral("error"); }));
  EXPECT_TRUE(shown(pv, QStringLiteral("S15-01-source")));
  EXPECT_TRUE(shown(pv, QStringLiteral("S15-01-retry")));
  cameras_status_ = 200;
  QTest::mouseClick(find<QPushButton>(pv, QStringLiteral("S15-01-retry")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return pv->sources().cameras.size() == 3; }));
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-source")));
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-loading")));
  // 지역 경로(바깥 › 안)와 지역 무리
  ASSERT_EQ(pv->sources().regions.size(), 2);
  EXPECT_EQ(pv->sources().cameras[0].region, QStringLiteral("주차장 › 지상 A구역"));
}

// 서버 전환 중(세션 Reconnecting) — 변경 잠김(키 칸 · 기본값 · 저장 꺼짐 + 툴팁), 띠 닫힘, 전환 뒤 풀림
TEST_F(ShortcutsPageTest, SwitchingLocksChanges) {
  net::SessionManager session;
  registerSmall(registry_);
  ShortcutsPage p({&registry_, &model_, nullptr, &rest_, &session});
  p.show();
  p.setDraftKey(QStringLiteral("tab.rotation.toggle"), ks("Ctrl+Alt+R"));
  p.startEdit(QStringLiteral("live.snapshot"));
  p.askReset();
  ASSERT_TRUE(p.resetAsked());

  emit session.stateChanged(net::SessionManager::State::Reconnecting);
  EXPECT_TRUE(p.locked());
  EXPECT_EQ(p.saveState(), Save::Switching);
  EXPECT_TRUE(p.editing().isEmpty());
  EXPECT_FALSE(p.resetAsked());
  EXPECT_EQ(find<QLabel>(&p, QStringLiteral("S15-02-status"))->property("saveState").toString(), QStringLiteral("switching"));
  EXPECT_TRUE(text(&p, QStringLiteral("S15-02-status")).startsWith(QStringLiteral("서버 전환 중")));
  EXPECT_TRUE(shown(&p, QStringLiteral("S15-02-status-icon")));
  for (const char* name : {"S15-02-save", "S15-02-reset", "S15-02-key-live.snapshot"}) {
    auto* b = find<QPushButton>(&p, QString::fromLatin1(name));
    EXPECT_FALSE(b->isEnabled()) << name;
    EXPECT_TRUE(b->toolTip().contains(QStringLiteral("서버 전환 중"))) << name;
  }
  p.setDraftKey(QStringLiteral("live.snapshot"), ks("Q"));  // 잠김
  EXPECT_EQ(p.draftKey(QStringLiteral("live.snapshot")), ks("S"));
  p.startEdit(QStringLiteral("live.snapshot"));
  EXPECT_TRUE(p.editing().isEmpty());

  emit session.stateChanged(net::SessionManager::State::Online);
  EXPECT_FALSE(p.locked());
  EXPECT_EQ(p.saveState(), Save::Dirty);  // 고치던 초안은 그대로
  EXPECT_EQ(p.draftKey(QStringLiteral("tab.rotation.toggle")), ks("Ctrl+Alt+R"));
  EXPECT_TRUE(find<QPushButton>(&p, QStringLiteral("S15-02-save"))->isEnabled());
  EXPECT_FALSE(shown(&p, QStringLiteral("S15-02-status-icon")));
}

TEST_F(ShortcutsPageTest, SummaryAndDevices) {
  probe_.joy.connected = true;
  auto p = page();
  // 인쇄 아이콘(printer) 누르기 → 인쇄용 요약 대화 상자
  auto* print = find<QToolButton>(p.get(), QStringLiteral("S15-02-print"));
  EXPECT_EQ(print->toolTip(), QStringLiteral("인쇄용 요약"));
  EXPECT_EQ(print->property("iconName").toString(), QStringLiteral("printer"));
  EXPECT_FALSE(print->icon().isNull());
  // 아이콘이 공용 "list" 가 아니라 프린터 그림인가 — 두 그림의 픽셀이 다르다
  EXPECT_NE(print->icon().pixmap(16).toImage(), ui::themedIcon(QStringLiteral("list")).pixmap(16).toImage());
  QTest::mouseClick(print, Qt::LeftButton);
  auto* dlg = p->findChild<QDialog*>(QStringLiteral("S15-02-summary"));
  ASSERT_NE(dlg, nullptr);
  EXPECT_TRUE(dlg->isVisible());
  const QString plain = find<QTextBrowser>(dlg, QStringLiteral("S15-02-summary-text"))->toPlainText();
  EXPECT_TRUE(plain.contains(QStringLiteral("탭 순환 켜기 · 끄기")));
  EXPECT_TRUE(plain.contains(QStringLiteral("라이브 › 그리드")));
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S15-02-summary-close")), Qt::LeftButton);
  EXPECT_TRUE(waitFor([&] {
    auto* d = p->findChild<QDialog*>(QStringLiteral("S15-02-summary"));
    return !d || !d->isVisible();
  }));

  // S15-04 장치 — 설계의 상태 글만(● 연결됨 · ○ 연결 안 됨 · ● 사용)
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-0-name")), QStringLiteral("USB 조이스틱"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-0-status")), QStringLiteral("● 연결됨"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S15-04-row-0-status"))->property("tone").toString(), QStringLiteral("ok"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-1-use")), QStringLiteral("카메라 번호 + MON"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-1-status")), QStringLiteral("○ 연결 안 됨"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-2-status")), QStringLiteral("● 사용"));
  // 빼면 다시 읽을 때 "연결 안 됨"(마우스가 없어도 설계에 없는 "찾지 못함" 대신 "연결 안 됨")
  probe_.joy.connected = false;
  probe_.wheel = false;
  p->refreshDevices();
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-0-status")), QStringLiteral("○ 연결 안 됨"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-2-status")), QStringLiteral("○ 연결 안 됨"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S15-04-row-0-status"))->property("tone").toString(), QStringLiteral("muted"));
  // 테마를 바꿔도 다시 칠한다(충돌 행 바탕 = bb)
  p->setDraftKey(QStringLiteral("live.snapshot"), ks("Ctrl+Shift+S"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  auto* table = find<QTableWidget>(p.get(), QStringLiteral("S15-02-table"));
  const int row = int(p->rowIds().indexOf(QStringLiteral("live.snapshot")));
  EXPECT_EQ(table->item(row, 1)->background().color(), ui::themeColor(ui::Theme::Light, u"bb"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  EXPECT_EQ(table->item(row, 1)->background().color(), ui::themeColor(ui::Theme::Dark, u"bb"));
  // 실제로 칠해졌나(앱 QSS 가 칸 바탕을 덮지 않게 표 칸은 대리자가 그린다)
  table->scrollToItem(table->item(row, 1));
  const QRect cell = table->visualItemRect(table->item(row, 1));
  const QImage shot = table->viewport()->grab().toImage();
  EXPECT_EQ(shot.pixelColor(cell.topLeft() + QPoint(3, 3)), ui::themeColor(ui::Theme::Dark, u"bb"));
  const int ok_row = int(p->rowIds().indexOf(QStringLiteral("playback.goto_time")));
  const QRect ok_cell = table->visualItemRect(table->item(ok_row, 1));
  EXPECT_NE(shot.pixelColor(ok_cell.topLeft() + QPoint(3, 3)), ui::themeColor(ui::Theme::Dark, u"bb"));
}

TEST_F(ShortcutsPageTest, InstallOpensSettingsPageAndF1) {
  actions::registerDefaults(registry_);
  ui::MainWindow window;
  screens::ScreenHost host(&window, &registry_);
  screens::installShortcuts({nullptr, &rest_, &model_, nullptr, &registry_, &window, nullptr, nullptr, &host});
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("shortcuts")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("shortcuts.open")));
  EXPECT_EQ(window.settingsPage(QStringLiteral("shortcuts")), nullptr);  // 처음 열 때 만든다
  registry_.action(QStringLiteral("help.shortcuts"))->trigger();
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("shortcuts"));
  auto* page = window.findChild<ShortcutsPage*>(QStringLiteral("S15"));
  ASSERT_NE(page, nullptr);
  // 팔레트 탭 → 라이브 작업 공간 + 활성 탭
  window.setWorkspace(Workspace::Settings);
  const QString tab = qs(model_.layout().tabs[1].id);
  emit page->tabChosen(tab);
  EXPECT_EQ(window.workspace(), Workspace::Live);
  EXPECT_EQ(qs(model_.layout().active_tab), tab);
}

// qq.pick 4번째 예시 "정문 PTZ-09" — 권한이 없는 카메라는 서버가 걸러 결과 없음(와이어프레임 noResults)
TEST_F(ShortcutsPageTest, FourthExampleShowsNoResults) {
  hide_c9_ = true;
  auto p = page(Reg::App);
  PalettePreview* pv = p->preview();
  QTest::mouseClick(find<QPushButton>(pv, QStringLiteral("S15-01-example-3")), Qt::LeftButton);
  EXPECT_EQ(pv->currentExample(), 3);
  EXPECT_EQ(pv->query(), QStringLiteral("정문 PTZ-09"));
  EXPECT_TRUE(find<QPushButton>(pv, QStringLiteral("S15-01-example-3"))->property("on").toBool());
  EXPECT_TRUE(pv->groups().isEmpty());
  EXPECT_TRUE(shown(pv, QStringLiteral("S15-01-empty")));
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-results")));
  EXPECT_EQ(text(pv, QStringLiteral("S15-01-empty-hint")), QStringLiteral("이름 · IP · 시각으로 찾아 보세요"));
  // 다른 예시로 돌아가면 결과가 다시 나온다
  QTest::mouseClick(find<QPushButton>(pv, QStringLiteral("S15-01-example-0")), Qt::LeftButton);
  EXPECT_FALSE(shown(pv, QStringLiteral("S15-01-empty")));
  EXPECT_FALSE(pv->groups().isEmpty());
}

// setTheme — 공용 AppBar 의 테마 단추가 이 화면까지 닿는다(충돌 행 바탕 bb 가 라이트 값으로)
TEST_F(ShortcutsPageTest, AppBarThemeToggleRepaintsScreen) {
  registerApp(registry_);
  ui::MainWindow window;
  screens::ScreenHost host(&window, &registry_);
  ShortcutsPage* p = openInWindow(window, host);
  ASSERT_NE(p, nullptr);
  p->setDraftKey(QStringLiteral("live.snapshot"), ks("Ctrl+Shift+S"));
  auto* table = find<QTableWidget>(p, QStringLiteral("S15-02-table"));
  const int row = int(p->rowIds().indexOf(QStringLiteral("live.snapshot")));
  ASSERT_EQ(table->item(row, 1)->background().color(), ui::themeColor(ui::Theme::Dark, u"bb"));
  auto* toggle = window.appBar()->findChild<QToolButton*>(QStringLiteral("themeToggle"));
  ASSERT_NE(toggle, nullptr);
  QTest::mouseClick(toggle, Qt::LeftButton);
  EXPECT_EQ(ui::ThemeManager::instance().theme(), ui::Theme::Light);
  EXPECT_EQ(table->item(row, 1)->background().color(), ui::themeColor(ui::Theme::Light, u"bb"));
  QTest::mouseClick(toggle, Qt::LeftButton);
  EXPECT_EQ(table->item(row, 1)->background().color(), ui::themeColor(ui::Theme::Dark, u"bb"));
}

// Esc 는 한 단계씩 — 이 화면 안에서는 팔레트(검색어 비움) · 키 바꾸기 띠(닫기)가 각자 한 단계. 키맵에서는 "Esc · 단계별" 로
// 보이고 충돌 검사에서 빠진다(타일 복원 Esc ↔ 다른 Esc 동작).
TEST_F(ShortcutsPageTest, EscClosesOneStepAndIsStepwise) {
  registry_.add({QStringLiteral("app.back"), QStringLiteral("닫기 · 한 단계 뒤로"), ks("Esc"), actions::Scope::Global});
  auto p = page();
  EXPECT_TRUE(p->conflicts().isEmpty());  // 전역 Esc ↔ 그리드 Esc(타일 복원) — 단계별이라 충돌 아님
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-app.back"))->text(), QStringLiteral("Esc · 단계별"));
  PalettePreview* pv = p->preview();
  auto* input = find<QLineEdit>(pv, QStringLiteral("S15-01-input"));
  p->startEdit(QStringLiteral("live.snapshot"));
  ASSERT_FALSE(pv->query().isEmpty());
  // 1단계: 팔레트에서 Esc → 검색어만 비움(키 바꾸기 띠는 그대로)
  QTest::keyClick(input, Qt::Key_Escape);
  EXPECT_TRUE(pv->query().isEmpty());
  EXPECT_EQ(p->editing(), QStringLiteral("live.snapshot"));
  // 2단계: 띠에서 Esc → 띠 닫기(키는 그대로 · 포커스는 키 단추로)
  QTest::keyClick(find<QWidget>(p.get(), QStringLiteral("S15-02-edit")), Qt::Key_Escape);
  EXPECT_TRUE(p->editing().isEmpty());
  EXPECT_EQ(p->draftKey(QStringLiteral("live.snapshot")), ks("S"));
}

// S15-04 조이스틱 → 같은 동작 목록(PTZ). 버튼 = 프리셋, 스틱 = 팬 · 틸트, 비틀기 = 줌 — 눌리는 순간 한 번, 범위 밖이면 무시.
TEST_F(ShortcutsPageTest, JoystickTriggersPtzActions) {
  registerApp(registry_);
  auto owned = std::make_unique<FakeProbe>();
  FakeProbe* fake = owned.get();
  JoystickInput joy(&registry_, std::move(owned));
  QSignalSpy fired(&joy, &JoystickInput::triggered);
  QSignalSpy plugged(&joy, &JoystickInput::connectedChanged);
  QSignalSpy preset3(registry_.action(QStringLiteral("ptz.preset.3")), &QAction::triggered);
  registry_.setActiveScopes({actions::Scope::Live, actions::Scope::Grid, actions::Scope::Ptz});

  joy.poll();  // 꽂히지 않음
  EXPECT_FALSE(joy.connected());
  EXPECT_TRUE(fired.isEmpty());
  fake->joy.connected = true;
  fake->joy.buttons = 1u << 2;  // 버튼 3
  joy.poll();
  EXPECT_TRUE(joy.connected());
  ASSERT_EQ(plugged.size(), 1);
  EXPECT_EQ(preset3.size(), 1);
  joy.poll();  // 누른 채 — 다시 실행하지 않음
  EXPECT_EQ(preset3.size(), 1);
  fake->joy.buttons = 0;
  fake->joy.x = 0.9;  // 오른쪽
  fake->joy.y = -0.8; // 위
  fake->joy.twist = 0.7;
  joy.poll();
  QStringList ids;
  for (const auto& args : fired) ids << args[0].toString();
  EXPECT_EQ(ids, (QStringList{"ptz.preset.3", "ptz.right", "ptz.up", "ptz.zoom_in"}));
  joy.poll();  // 그대로 기울인 채 — 다시 실행하지 않음
  EXPECT_EQ(fired.size(), 4);
  fake->joy.x = 0;
  joy.poll();
  fake->joy.x = -0.9;  // 가운데로 돌아왔다가 왼쪽
  joy.poll();
  EXPECT_EQ(fired.last()[0].toString(), QStringLiteral("ptz.left"));
  // 범위 밖(PTZ 타일 아님) — 실행하지 않음
  registry_.setActiveScopes({actions::Scope::Live});
  fake->joy.buttons = 1u;
  joy.poll();
  EXPECT_EQ(fired.last()[0].toString(), QStringLiteral("ptz.left"));
  fake->joy.connected = false;
  joy.poll();
  EXPECT_FALSE(joy.connected());
  EXPECT_EQ(plugged.size(), 2);
}

namespace {

// 대조 그림을 찍고 내용을 확인한다 — 캔버스 처음 상태(예시 "주차 재생" · 스냅샷 = Ctrl+Shift+S · 조이스틱 연결)
void grabCanvasState(ShortcutsPage* page, ui::MainWindow& window, const QString& file) {
  ASSERT_TRUE(waitFor([&] { return page->preview()->sources().cameras.size() == 3; }));
  page->setNow(QDateTime(QDate(2026, 10, 23), QTime(14, 33)));
  page->preview()->pickExample(0);
  page->setDraftKey(QStringLiteral("live.snapshot"), ks("Ctrl+Shift+S"));
  // 미뤄 둔 배치(LayoutRequest)가 끝나 충돌 줄 · 팔레트 결과가 자리를 잡을 때까지
  ASSERT_TRUE(waitFor([&] {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    auto* fix = page->findChild<QWidget*>(QStringLiteral("S15-03-fix-0"));
    auto* row = page->preview()->findChild<QWidget*>(QStringLiteral("S15-01-row-0"));
    auto* band = page->findChild<QWidget*>(QStringLiteral("S15-03-conflicts"));
    return fix && row && band && fix->isVisible() && row->isVisible() && row->height() > 0 &&
           band->rect().contains(QRect(fix->mapTo(band, QPoint(0, 0)), fix->size()));
  }));
  QApplication::processEvents();
  const QImage shot = window.grab().toImage();
  ASSERT_FALSE(shot.isNull());
  EXPECT_EQ(shot.width(), 1440);
  const QString dir = QStringLiteral(NVR_SOURCE_DIR "/data/e2e/s15");
  QDir().mkpath(dir);
  EXPECT_TRUE(shot.save(dir + u'/' + file));
}

}  // namespace

// 와이어프레임 대조용 — 지금 기본 키맵.
// 캔버스와 같은 "충돌 1건"(Ctrl+Shift+S) 이어야 한다.
TEST_F(ShortcutsPageTest, GrabForWireframeCompare) {
  registerApp(registry_);
  probe_.joy.connected = true;
  ui::MainWindow window;
  screens::ScreenHost host(&window, &registry_);
  ShortcutsPage* page = openInWindow(window, host);
  ASSERT_NE(page, nullptr);
  page->setInputProbe(&probe_);
  grabCanvasState(page, window, QStringLiteral("shortcuts.png"));
  // 그림의 내용 — 머리 · 충돌 띠 · 표 · 장치 · 팔레트
  EXPECT_EQ(text(page, QStringLiteral("S15-02-count")), QStringLiteral("동작 %1 · 바꾼 키 1").arg(page->entries().size()));
  EXPECT_EQ(text(page, QStringLiteral("S15-03-head")), QStringLiteral("충돌 1건 · 저장할 수 없음"));
  EXPECT_EQ(text(page, QStringLiteral("S15-03-key-0")), QStringLiteral("Ctrl+Shift+S"));
  EXPECT_EQ(text(page, QStringLiteral("S15-02-status")), QStringLiteral("저장 안 됨"));
  EXPECT_FALSE(find<QPushButton>(page, QStringLiteral("S15-02-save"))->isEnabled());
  EXPECT_EQ(text(page, QStringLiteral("S15-04-row-0-status")), QStringLiteral("● 연결됨"));
  EXPECT_EQ(text(page, QStringLiteral("S15-04-row-2-status")), QStringLiteral("● 사용"));
  EXPECT_EQ(text(page->preview(), QStringLiteral("S15-01-row-0-label")), QStringLiteral("주차 BulletCam6 · 재생 (오늘)"));
  EXPECT_EQ(find<QToolButton>(page, QStringLiteral("S15-02-print"))->property("iconName").toString(), QStringLiteral("printer"));
  for (int i = 0; i < 9; ++i) EXPECT_TRUE(find<QPushButton>(page, QStringLiteral("S15-02-scope-%1").arg(i))->isEnabled()) << i;
  auto* table = find<QTableWidget>(page, QStringLiteral("S15-02-table"));
  const QFontMetrics fm(table->item(0, 3)->font());
  for (int r = 0; r < table->rowCount(); ++r)
    EXPECT_GE(table->columnWidth(3), fm.horizontalAdvance(table->item(r, 3)->text())) << table->item(r, 3)->text().toStdString();
}

// 같은 그림을 PTZ 프리셋이 옛 기본 키(Ctrl+1…9)인 키맵으로 — 충돌 2건(Ctrl+Shift+S · Ctrl+1…8)
TEST_F(ShortcutsPageTest, GrabForWireframeCompareOldPtzKeys) {
  registerApp(registry_, true);
  probe_.joy.connected = true;
  ui::MainWindow window;
  screens::ScreenHost host(&window, &registry_);
  ShortcutsPage* page = openInWindow(window, host);
  ASSERT_NE(page, nullptr);
  page->setInputProbe(&probe_);
  grabCanvasState(page, window, QStringLiteral("shortcuts-old-ptz-keys.png"));
  EXPECT_EQ(page->conflicts().size(), 2);
}
