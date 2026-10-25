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
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTest>
#include <QTextBrowser>
#include <QTimer>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "common/layout_remote.h"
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

class ShortcutsPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [this](const auto&) {
      if (cameras_status_ != 200) return Response::error(cameras_status_, QStringLiteral("x"), QStringLiteral("x"));
      return Response::json(200, json::array({{{"id", "c6"}, {"name", "주차 BulletCam6"}, {"ip", "10.0.0.6"}, {"region_id", "ra"}},
                                              {{"id", "c7"}, {"name", "주차 BulletCam7"}, {"ip", "10.0.0.7"}, {"region_id", "ra"}},
                                              {{"id", "c9"}, {"name", "정문 PTZ-09"}, {"ip", "10.0.0.9"}, {"region_id", ""}}}));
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

  std::unique_ptr<ShortcutsPage> page(bool full = false, layout::LayoutSync* sync = nullptr) {
    if (full)
      actions::registerDefaults(registry_);
    else
      registerSmall(registry_);
    auto p = std::make_unique<ShortcutsPage>(ShortcutsPage::Deps{&registry_, &model_, sync, &rest_, nullptr});
    p->setNow(QDateTime(QDate(2026, 10, 23), QTime(14, 33)));
    p->resize(1440, 860);
    p->show();
    EXPECT_TRUE(waitFor([&] { return p->preview()->sources().cameras.size() == 3; }));
    return p;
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
  int cameras_status_ = 200;
};

}  // namespace

TEST_F(ShortcutsPageTest, TableListsEveryActionWithScopePath) {
  auto p = page(true);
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
  // 위계 순서: 전역 → 라이브 → 그리드 → PTZ → 재생 → 알람
  EXPECT_EQ(p->rowIds().front(), QStringLiteral("app.palette"));
  const qsizetype live = p->rowIds().indexOf(QStringLiteral("live.snapshot")), grid = p->rowIds().indexOf(QStringLiteral("tab.new"));
  EXPECT_LT(live, grid);
  const int ptz_row = int(p->rowIds().indexOf(QStringLiteral("ptz.move")));
  EXPECT_EQ(table->item(ptz_row, 0)->text(), QStringLiteral("라이브 › 그리드 › PTZ"));
  EXPECT_EQ(table->item(ptz_row, 1)->text(), QStringLiteral("팬 · 틸트"));
  EXPECT_EQ(table->item(ptz_row, 3)->text(), QStringLiteral("ptz.move"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-ptz.move"))->text(), QStringLiteral("숫자패드 8 2 4 6"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-grid.layout"))->text(), QStringLiteral("Ctrl+1…8"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S15-02-key-tile.restore"))->text(), QStringLiteral("Esc · 단계별"));
  // 기본 키맵의 알려진 충돌(PTZ 프리셋 Ctrl+숫자 ↔ 그리드 분할) — 와이어프레임처럼 한 줄 "Ctrl+1…8" · 저장 꺼짐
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
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-5")), Qt::LeftButton);  // 재생
  EXPECT_EQ(p->scopeFilter(), QStringLiteral("재생"));
  EXPECT_EQ(p->rowIds(), (QStringList{QStringLiteral("playback.snapshot"), QStringLiteral("playback.goto_time")}));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-5"))->property("on").toBool());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-0"))->property("on").toBool());
  // 레지스트리에 아직 없는 범위 = 꺼짐 + 툴팁
  auto* settings = find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-8"));
  EXPECT_FALSE(settings->isEnabled());
  EXPECT_FALSE(settings->toolTip().isEmpty());
  p->setScopeFilter(QStringLiteral("PTZ"));
  EXPECT_EQ(p->rowIds(), QStringList{QStringLiteral("ptz.up")});
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S15-02-scope-0")), Qt::LeftButton);
  EXPECT_EQ(p->rowIds().size(), 10);
}

TEST_F(ShortcutsPageTest, ResetAsksThenUndoToast) {
  auto p = page();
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
  // 바꾼 키가 없으면 askReset 은 띠를 열지 않는다
  p->doReset();  // 확인 없이 부르면 아무것도 하지 않는다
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
  auto p = page(false, &sync);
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
  auto p = page();
  QDialog* dlg = p->showSummary();
  ASSERT_NE(dlg, nullptr);
  const QString plain = find<QTextBrowser>(dlg, QStringLiteral("S15-02-summary-text"))->toPlainText();
  EXPECT_TRUE(plain.contains(QStringLiteral("탭 순환 켜기 · 끄기")));
  EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S15-02-print"))->toolTip(), QStringLiteral("인쇄용 요약"));
  EXPECT_TRUE(plain.contains(QStringLiteral("라이브 › 그리드")));
  dlg->close();
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-0-name")), QStringLiteral("USB 조이스틱"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-0-status")), QStringLiteral("○ 연결 안 됨"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S15-04-row-1-use")), QStringLiteral("카메라 번호 + MON"));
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

// 와이어프레임 대조용 — 주 창(1440×900)에 설정 › 단축키를 열고 캔버스 처음 상태(라이브 스냅샷 = Ctrl+Shift+S)로 찍는다.
TEST_F(ShortcutsPageTest, GrabForWireframeCompare) {
  actions::registerDefaults(registry_);
  ui::MainWindow window;
  screens::ScreenHost host(&window, &registry_);
  screens::installShortcuts({nullptr, &rest_, &model_, nullptr, &registry_, &window, nullptr, nullptr, &host});
  window.resize(1440, 900);
  window.show();
  host.invoke(QStringLiteral("shortcuts.open"));
  auto* page = window.findChild<ShortcutsPage*>(QStringLiteral("S15"));
  ASSERT_NE(page, nullptr);
  ASSERT_TRUE(waitFor([&] { return page->preview()->sources().cameras.size() == 3; }));
  page->setNow(QDateTime(QDate(2026, 10, 23), QTime(14, 33)));
  page->preview()->setExamples({QStringLiteral("주차 재생"), QStringLiteral("어제 14:30"), QStringLiteral("순환"), QStringLiteral("정문 PTZ-09")});
  page->preview()->pickExample(0);
  page->setDraftKey(QStringLiteral("live.snapshot"), ks("Ctrl+Shift+S"));
  QApplication::processEvents();
  const QImage shot = window.grab().toImage();
  ASSERT_FALSE(shot.isNull());
  const QString dir = QStringLiteral(NVR_SOURCE_DIR "/data/e2e/s15");
  QDir().mkpath(dir);
  EXPECT_TRUE(shot.save(dir + QStringLiteral("/shortcuts.png")));
}
