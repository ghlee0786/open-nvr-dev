// 지역 · 그룹(S11) 화면 시험 — 서버처럼 상태를 갖는 가짜 REST 로 트리 · 그룹 · 미배치 · 상세 채움, 지역 추가 · 이름 바꾸기 ·
// 끌어 옮기기(트리에 놓기) · 카메라 이동 확인 · 지역 삭제 위험 확인(안에 있는 것을 먼저 옮김) · 그룹 추가 · 배정 · 순서 · 삭제 ·
// 저장 실패 띠(다시 시도 · 버리기) · 충돌 · 서버 준비 중 · 읽기 전용 · 설치를 본다.
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/region_group/drop_tree.h"
#include "screens/region_group/region_group_page.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::region_group;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

class RegionGroupTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    regions_ = {
        {"main", {{"id", "main"}, {"parent_id", nullptr}, {"name", "본관동"}, {"sort", 0}}},
        {"gate", {{"id", "gate"}, {"parent_id", "main"}, {"name", "정문"}, {"sort", 0}}},
        {"r101", {{"id", "r101"}, {"parent_id", "gate"}, {"name", "101호"}, {"sort", 0}}},
        {"annex", {{"id", "annex"}, {"parent_id", nullptr}, {"name", "별관동"}, {"sort", 1}}},
    };
    cams_ = {
        {"ptz", {{"id", "ptz"}, {"name", "정문 PTZ-01"}, {"host", "10.0.0.21"}, {"region_id", "gate"}}},
        {"bc1", {{"id", "bc1"}, {"name", "BulletCam1"}, {"host", "10.0.0.22"}, {"region_id", "r101"}}},
        {"un1", {{"id", "un1"}, {"name", "주차 XNO-8082R"}, {"host", "10.0.30.13"}, {"region_id", nullptr}}},
        {"un2", {{"id", "un2"}, {"name", "Hikvision"}, {"host", "10.0.40.2"}, {"region_id", nullptr}, {"probe_state", "failed"}}},
    };
    groups_ = {
        {"g1", {{"id", "g1"}, {"name", "Group1"}, {"sort", 0}, {"members", {"ptz"}}}},
        {"g2", {{"id", "g2"}, {"name", "Group2"}, {"sort", 1}, {"members", json::array()}}},
    };
    auto list = [](const std::map<std::string, json>& m) {
      json a = json::array();
      for (const auto& [k, v] : m) a.push_back(v);
      return a;
    };
    http_.route("GET", "/api/v1/regions", [this, list](const auto&) {
      if (regions_status_ != 200) return Response::error(regions_status_, QStringLiteral("not_found"), QStringLiteral("없음"));
      return Response::json(200, list(regions_));
    });
    http_.route("GET", "/api/v1/groups", [this, list](const auto&) { return Response::json(200, list(groups_)); });
    http_.route("GET", "/api/v1/cameras", [this, list](const auto&) { return Response::json(200, list(cams_)); });
    http_.route("GET", "/api/v1/roles", [](const auto&) {
      return Response::json(200, json::array({{{"id", "op"}, {"camera_rules", {{{"scope", "region"}, {"target", "gate"}}}}}}));
    });
    http_.route("POST", "/api/v1/regions", [this](const FakeHttpServer::Request& req) {
      json r = req.json();
      r["id"] = "new" + std::to_string(++next_id_);
      regions_[r["id"].get<std::string>()] = r;
      return Response::json(201, r);
    });
    http_.route("POST", "/api/v1/groups", [this](const FakeHttpServer::Request& req) {
      json g = req.json();
      g["id"] = "ng" + std::to_string(++next_id_);
      groups_[g["id"].get<std::string>()] = g;
      return Response::json(201, g);
    });
    // 경로 끝 id 로 고르는 PUT · DELETE
    auto tail = [](const QString& path) { return path.section(QLatin1Char('/'), -1).toStdString(); };
    http_.route("PUT", "/api/v1/regions/", [this, tail](const FakeHttpServer::Request& req) {
      if (put_status_ != 200) return Response::error(put_status_, QStringLiteral("internal"), QStringLiteral("NODE-A 응답 없음"));
      json& r = regions_[tail(req.path)];
      r.update(req.json());
      return Response::json(200, r);
    }, true);
    http_.route("DELETE", "/api/v1/regions/", [this, tail](const FakeHttpServer::Request& req) {
      const std::string id = tail(req.path);
      for (const auto& [k, v] : regions_)
        if (v["parent_id"] == id) return Response::error(409, QStringLiteral("conflict"), QStringLiteral("하위 지역이 있다"));
      for (const auto& [k, v] : cams_)
        if (v["region_id"] == id) return Response::error(409, QStringLiteral("conflict"), QStringLiteral("카메라가 있다"));
      regions_.erase(id);
      return Response::json(200, {{"ok", true}});
    }, true);
    http_.route("PUT", "/api/v1/cameras/", [this, tail](const FakeHttpServer::Request& req) {
      if (put_status_ != 200) return Response::error(put_status_, QStringLiteral("internal"), QStringLiteral("NODE-A 응답 없음"));
      json& c = cams_[tail(req.path)];
      c.update(req.json());
      return Response::json(200, c);
    }, true);
    http_.route("PUT", "/api/v1/groups/", [this, tail](const FakeHttpServer::Request& req) {
      const bool members = req.path.endsWith(QStringLiteral("/members"));
      const std::string id = members ? req.path.section(QLatin1Char('/'), -2, -2).toStdString() : tail(req.path);
      json& g = groups_[id];
      if (members) g["members"] = req.json()["members"];
      else g.update(req.json());
      return Response::json(200, g);
    }, true);
    http_.route("DELETE", "/api/v1/groups/", [this, tail](const FakeHttpServer::Request& req) {
      groups_.erase(tail(req.path));
      return Response::json(200, {{"ok", true}});
    }, true);
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<RegionGroupPage> page(net::SessionManager* session = nullptr) {
    auto p = std::make_unique<RegionGroupPage>(RegionGroupPage::Deps{&rest_, session});
    p->resize(1440, 860);
    p->show();
    auto* state = p->findChild<ui::kit::ScreenState*>(QStringLiteral("S11-state"));
    // 첫 불러오기는 가짜 REST 왕복 세 번 — 병렬 ctest · 동시 검사 부하에서 5초(waitFor 기본)를 넘을 수 있다
    EXPECT_TRUE(test::waitUntil([&] { return state->state() != SState::Loading; }, 15000));
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static QString saveState(QWidget* p) { return find<QLabel>(p, QStringLiteral("S11-status"))->property("saveState").toString(); }
  // 보낸 변경이 끝나고 다시 불러온 뒤까지
  static bool settled(RegionGroupPage* p) {
    return waitFor([p] { return !p->busy() && saveState(p) != QLatin1String("saving"); });
  }
  int writes() const {
    int n = 0;
    for (const auto& r : http_.requests())
      if (r.method != "GET") ++n;
    return n;
  }
  // 트리에 놓기 — dropEvent 와 같은 길(DropTree::dropAt). 가짜 QDropEvent 는 진행 중인 끌기가 없어 트리에 닿지 않는다.
  static void dropOn(DropTree* tree, QTreeWidgetItem* target, QChar kind, const QString& id, DropTree::Where where = DropTree::Where::On) {
    QRect r = target ? tree->visualItemRect(target) : QRect(0, tree->viewport()->height() - 4, 10, 2);
    QPoint pos = r.center();
    if (where == DropTree::Where::Before) pos.setY(r.top() + 1);
    if (where == DropTree::Where::After) pos.setY(r.bottom() - 1);
    tree->dropAt({kind, id}, pos);
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  std::map<std::string, json> regions_, cams_, groups_;
  int regions_status_ = 200;
  int put_status_ = 200;
  int next_id_ = 0;
};

}  // namespace

TEST_F(RegionGroupTest, LoadsTreeGroupsUnassignedAndDetail) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S11"));
  EXPECT_EQ(find<ui::kit::ScreenState>(p.get(), QStringLiteral("S11-state"))->state(), SState::Ready);
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  ASSERT_EQ(tree->topLevelItemCount(), 2);
  QTreeWidgetItem* main = tree->topLevelItem(0);
  EXPECT_EQ(main->text(0), QStringLiteral("본관동"));
  EXPECT_EQ(main->text(1), QStringLiteral("2"));  // 하위 포함 카메라 수
  QTreeWidgetItem* gate = tree->findItem(QLatin1Char('r'), "gate");
  ASSERT_NE(gate, nullptr);
  // 정문: 카메라(정문 PTZ-01) 먼저, 그다음 하위 지역 101호
  ASSERT_EQ(gate->childCount(), 2);
  EXPECT_EQ(gate->child(0)->data(0, kKindRole).toChar(), QLatin1Char('c'));
  EXPECT_EQ(gate->child(1)->text(0), QStringLiteral("101호"));

  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  ASSERT_EQ(groups->topLevelItemCount(), 2);
  EXPECT_EQ(groups->topLevelItem(0)->text(0), QStringLiteral("Group1"));
  EXPECT_EQ(groups->topLevelItem(0)->child(0)->text(0), QStringLiteral("정문 PTZ-01"));

  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-03-count"))->text(), QStringLiteral("2"));
  auto* un = find<DropTree>(p.get(), QStringLiteral("S11-03-list"));
  ASSERT_EQ(un->topLevelItemCount(), 2);
  EXPECT_EQ(un->topLevelItem(0)->text(1), QStringLiteral("✕ 조사 실패"));  // Hikvision(이름 순)

  // 첫 최상위 지역이 골라져 있다
  EXPECT_EQ(p->selectedRegion(), QStringLiteral("main"));
  p->selectRegion("gate");
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-title"))->text(), QStringLiteral("정문"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-path"))->text(), QStringLiteral("본관동"));
  EXPECT_EQ(find<QLineEdit>(p.get(), QStringLiteral("S11-04-edit"))->text(), QStringLiteral("정문"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-count"))->text(), QStringLiteral("직접 1 · 하위 포함 2대"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-rules"))->text(), QStringLiteral("1개"));
  EXPECT_FALSE(find<QComboBox>(p.get(), QStringLiteral("S11-04-type"))->isEnabled());  // 서버 준비 중
  EXPECT_NE(find<QPushButton>(p.get(), QStringLiteral("S11-04-move-0")), nullptr);
  EXPECT_NE(find<QPushButton>(p.get(), QStringLiteral("S11-04-move-1")), nullptr);  // 101호의 BulletCam1 도
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S11-failed"))->isVisible());
}

TEST_F(RegionGroupTest, AddRegionUnderSelectedAndRename) {
  auto p = page();
  p->selectRegion("annex");
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-01-add")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return p->selectedRegion().startsWith(QStringLiteral("new")); }));
  const auto posts = http_.requests("POST", "/api/v1/regions");
  ASSERT_EQ(posts.size(), 1);
  EXPECT_EQ(posts[0].json()["parent_id"], "annex");
  EXPECT_EQ(posts[0].json()["name"], "새 지역");
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S11-status"))->text().startsWith(QStringLiteral("✓ 저장됨")));

  // 상세의 이름 칸 — Enter 로 저장(한글은 setText 로 넣는다: keyClicks 는 Latin-1 로 보낸다)
  const QString id = p->selectedRegion();
  auto* edit = find<QLineEdit>(p.get(), QStringLiteral("S11-04-edit"));
  edit->setFocus();
  edit->setText(QStringLiteral("주차 관제실"));
  QTest::keyClick(edit, Qt::Key_Return);
  ASSERT_TRUE(waitFor([&] { return regions_[id.toStdString()]["name"] == "주차 관제실"; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_TRUE(waitFor([&] { return find<QLabel>(p.get(), QStringLiteral("S11-04-title"))->text() == QStringLiteral("주차 관제실"); }));

  // 트리에서 이름 바꾸기(F2 편집과 같은 신호)
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  tree->findItem(QLatin1Char('r'), "annex")->setText(0, QStringLiteral("별관"));
  EXPECT_TRUE(waitFor([&] { return regions_["annex"]["name"] == "별관"; }));
}

TEST_F(RegionGroupTest, NameFieldFollowsSelectionEvenWithFocus) {
  auto p = page();
  p->activateWindow();
  p->selectRegion("gate");
  auto* edit = find<QLineEdit>(p.get(), QStringLiteral("S11-04-edit"));
  edit->setFocus();
  // 포커스가 남은 채 다른 지역을 고르면 칸은 새 지역 이름이고, 칸을 떠나도 아무 지역 이름도 바뀌지 않는다
  p->selectRegion("annex");
  EXPECT_EQ(edit->text(), QStringLiteral("별관동"));
  emit edit->editingFinished();
  QTest::qWait(100);
  EXPECT_EQ(writes(), 0);
  EXPECT_EQ(regions_["gate"]["name"], "정문");
}

TEST_F(RegionGroupTest, DropRegionReparentsAndReorders) {
  auto p = page();
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  tree->expandAll();
  // 101호를 별관동 안으로
  dropOn(tree, tree->findItem(QLatin1Char('r'), "annex"), QLatin1Char('r'), "r101");
  ASSERT_TRUE(waitFor([&] { return regions_["r101"]["parent_id"] == "annex"; }));
  ASSERT_TRUE(settled(p.get()));
  // 별관동을 본관동 앞으로(최상위 순서)
  ASSERT_TRUE(waitFor([&] { return tree->findItem(QLatin1Char('r'), "main") != nullptr; }));
  dropOn(tree, tree->findItem(QLatin1Char('r'), "main"), QLatin1Char('r'), "annex", DropTree::Where::Before);
  ASSERT_TRUE(waitFor([&] { return regions_["annex"]["sort"] == 0 && regions_["main"]["sort"] == 1; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_TRUE(waitFor([&] { return tree->topLevelItem(0)->data(0, kIdRole).toString() == QStringLiteral("annex"); }));
  // 자기 하위에는 놓을 수 없다 — 요청 없음
  http_.clearRequests();
  tree->expandAll();
  dropOn(tree, tree->findItem(QLatin1Char('r'), "gate"), QLatin1Char('r'), "main");
  QTest::qWait(100);
  EXPECT_EQ(writes(), 0);
}

TEST_F(RegionGroupTest, MoveCameraAsksAndSendsOnePut) {
  auto p = page();
  // 미배치 카메라를 지역에 놓으면 확인 창
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  dropOn(tree, tree->findItem(QLatin1Char('r'), "annex"), QLatin1Char('c'), "un1");
  QDialog* dlg = nullptr;
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-04-dialog"))) != nullptr; }));
  auto* target = find<QComboBox>(dlg, QStringLiteral("S11-04-target"));
  EXPECT_EQ(target->currentData().toString(), QStringLiteral("annex"));
  EXPECT_NE(dlg->findChild<QWidget*>(QStringLiteral("S11-04-impact")), nullptr);  // 볼 수 있는 사람 변화(서버 준비 중)
  EXPECT_EQ(writes(), 0);  // 확인 전에는 보내지 않는다
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-ok")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return cams_["un1"]["region_id"] == "annex"; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(http_.requests("PUT", "/api/v1/cameras/un1").size(), 1);
  EXPECT_TRUE(waitFor([&] { return find<QLabel>(p.get(), QStringLiteral("S11-03-count"))->text() == QStringLiteral("1"); }));

  // 상세 [다른 지역으로] → 미배치로 되돌리기
  p->selectRegion("annex");
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-04-move-0")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-04-dialog"))) != nullptr; }));
  target = find<QComboBox>(dlg, QStringLiteral("S11-04-target"));
  auto* ok = find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-ok"));
  target->setCurrentIndex(target->findData("annex"));
  EXPECT_FALSE(ok->isEnabled());  // 지금 지역 그대로면 옮기기 꺼짐
  target->setCurrentIndex(0);     // 미배치
  QTest::mouseClick(ok, Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return cams_["un1"]["region_id"] == ""; }));
}

TEST_F(RegionGroupTest, DeleteRegionNeedsNameAndMovesContentsFirst) {
  auto p = page();
  p->selectRegion("gate");
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-05")), Qt::LeftButton);
  ui::kit::DangerConfirm* dlg = nullptr;
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<ui::kit::DangerConfirm*>(QStringLiteral("S11-05-dialog"))) != nullptr; }));
  const QString impact = find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text();
  EXPECT_TRUE(impact.contains(QStringLiteral("하위 지역 1 · 카메라 2대"))) << impact.toStdString();
  EXPECT_TRUE(impact.contains(QStringLiteral("옮길 곳: 본관동 (상위 지역)")));
  EXPECT_TRUE(impact.contains(QStringLiteral("⚠ 1개")));
  EXPECT_EQ(dlg->executeButton()->text(), QStringLiteral("옮기고 삭제"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->nameEdit()->setText(QStringLiteral("정문"));
  ASSERT_TRUE(dlg->executeButton()->isEnabled());  // 사유는 받지 않는다(서버 DELETE 에 본문 없음)
  QTest::mouseClick(dlg->executeButton(), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return !regions_.count("gate"); }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(regions_["r101"]["parent_id"], "main");
  EXPECT_EQ(cams_["ptz"]["region_id"], "main");
  // 차례: 하위 지역 옮기기 → 카메라 옮기기 → 삭제
  QStringList order;
  for (const auto& r : http_.requests())
    if (r.method != "GET") order << QString::fromLatin1(r.method) + QLatin1Char(' ') + r.path;
  EXPECT_EQ(order, (QStringList{"PUT /api/v1/regions/r101", "PUT /api/v1/cameras/ptz", "DELETE /api/v1/regions/gate"}));
  EXPECT_TRUE(waitFor([&] { return p->selectedRegion() == QStringLiteral("main"); }));
}

TEST_F(RegionGroupTest, SaveFailureKeepsChangeUntilRetryOrDiscard) {
  auto p = page();
  put_status_ = 500;
  p->moveRegion("annex", "main", QString());
  ASSERT_TRUE(waitFor([&] { return saveState(p.get()) == QStringLiteral("failed"); }));
  EXPECT_TRUE(p->saveFailed());
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S11-failed"))->isVisible());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-failed-what"))->text(), QStringLiteral("별관동 → 본관동"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S11-failed-text"))->text().startsWith(QStringLiteral("NODE-A 응답 없음 · ")));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-status"))->text(), QStringLiteral("✕ 저장 안 됨 1건"));
  // 실패한 변경이 남아 있는 동안 다른 변경은 막는다
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S11-01-add"))->isEnabled());
  // 다시 시도
  put_status_ = 200;
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-retry")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return regions_["annex"]["parent_id"] == "main"; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S11-failed"))->isVisible());
  // 버리기
  put_status_ = 500;
  p->renameRegion("gate", QStringLiteral("정문2"));
  ASSERT_TRUE(waitFor([&] { return p->saveFailed() && !p->busy(); }));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-discard")), Qt::LeftButton);
  EXPECT_FALSE(p->saveFailed());
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(regions_["gate"]["name"], "정문");
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
}

TEST_F(RegionGroupTest, ConflictReloadsLatest) {
  auto p = page();
  put_status_ = 409;
  QSignalSpy notices(p.get(), &RegionGroupPage::notice);
  p->renameRegion("gate", QStringLiteral("정문2"));
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }));
  EXPECT_FALSE(p->saveFailed());  // 남기지 않고 최신을 다시 받는다
  ASSERT_TRUE(settled(p.get()));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S11-failed"))->isVisible());
}

TEST_F(RegionGroupTest, GroupsAddAssignReorderAndDelete) {
  auto p = page();
  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  // 미배치 카메라를 Group2 에 끌어 놓기
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g2"), QLatin1Char('c'), "un1");
  ASSERT_TRUE(waitFor([&] { return groups_["g2"]["members"] == json::array({"un1"}); }));
  ASSERT_TRUE(settled(p.get()));
  // 이미 든 카메라는 다시 놓을 수 없다
  http_.clearRequests();
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g1"), QLatin1Char('c'), "ptz");
  QTest::qWait(100);
  EXPECT_EQ(writes(), 0);
  // Group2 를 Group1 앞으로
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g1"), QLatin1Char('g'), "g2", DropTree::Where::Before);
  ASSERT_TRUE(waitFor([&] { return groups_["g2"]["sort"] == 0 && groups_["g1"]["sort"] == 1; }));
  ASSERT_TRUE(settled(p.get()));
  // [+ 그룹] → 새 그룹이 골라진다
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-02-add")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return p->selectedGroup().startsWith(QStringLiteral("ng")); }));
  const QString ng = p->selectedGroup();
  EXPECT_EQ(groups_[ng.toStdString()]["name"], "새 그룹");
  ASSERT_TRUE(settled(p.get()));
  // 이름 바꾸기
  groups->findItem(QLatin1Char('g'), ng)->setText(0, QStringLiteral("야간 순찰"));
  ASSERT_TRUE(waitFor([&] { return groups_[ng.toStdString()]["name"] == "야간 순찰"; }));
  ASSERT_TRUE(settled(p.get()));
  // [카메라 배정…] — 체크한 카메라로 members 를 바꾼다(이름 순: BulletCam1 · Hikvision · 정문 PTZ-01 · 주차 …)
  QDialog* dlg = p->askGroupMembers();
  ASSERT_NE(dlg, nullptr);
  find<QCheckBox>(dlg, QStringLiteral("S11-02-dialog-0"))->setChecked(true);
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-02-dialog-ok")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return groups_[ng.toStdString()]["members"] == json::array({"bc1"}); }));
  ASSERT_TRUE(settled(p.get()));
  // Delete 키 = 그룹에서 빼기(다시 불러온 그룹에 bc1 이 들어온 뒤)
  ASSERT_TRUE(waitFor([&] {
    return std::any_of(p->groups().begin(), p->groups().end(), [&](const Group& g) { return g.id == ng && g.members.contains("bc1"); });
  }));
  p->removeFromGroup(ng, "bc1");
  ASSERT_TRUE(waitFor([&] { return groups_[ng.toStdString()]["members"] == json::array(); }));
  ASSERT_TRUE(settled(p.get()));
  // 그룹 삭제 = 위험 확인
  p->selectGroup(ng);
  ui::kit::DangerConfirm* del = p->askDeleteGroup();
  ASSERT_NE(del, nullptr);
  EXPECT_FALSE(del->executeButton()->isEnabled());
  del->nameEdit()->setText(QStringLiteral("야간 순찰"));
  QTest::mouseClick(del->executeButton(), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return !groups_.count(ng.toStdString()); }));
}

TEST_F(RegionGroupTest, ServerPendingWhenRegionsMissing) {
  regions_status_ = 404;
  auto p = page();
  EXPECT_EQ(find<ui::kit::ScreenState>(p.get(), QStringLiteral("S11-state"))->state(), SState::ServerPending);
}

TEST_F(RegionGroupTest, EmptyRegionsOffersAdd) {
  regions_.clear();
  auto p = page();
  auto* detail = find<ui::kit::ScreenState>(p.get(), QStringLiteral("S11-04-state"));
  EXPECT_EQ(detail->state(), SState::Empty);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-03-count"))->text(), QStringLiteral("4"));
  emit detail->actionRequested();
  ASSERT_TRUE(waitFor([&] { return regions_.size() == 1; }));
  EXPECT_EQ(regions_.begin()->second["parent_id"], "");
}

TEST_F(RegionGroupTest, ReadOnlyWithoutPermission) {
  net::SessionManager session;  // 로그인 전 = 권한 없음
  auto p = page(&session);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("readonly"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S11-01-add"))->isEnabled());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S11-02-add"))->isEnabled());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S11-05"))->isEnabled());
  EXPECT_TRUE(find<QLineEdit>(p.get(), QStringLiteral("S11-04-edit"))->isReadOnly());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S11-03"))->isVisible());  // 미배치는 관리자만
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  dropOn(tree, tree->findItem(QLatin1Char('r'), "annex"), QLatin1Char('r'), "gate");
  QTest::qWait(100);
  EXPECT_EQ(writes(), 0);
  EXPECT_EQ(p->askDeleteRegion(), nullptr);
}

TEST(RegionGroupInstall, RegistersSettingsPage) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installRegionGroup(ctx);
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("region_group")));
  EXPECT_EQ(window.settingsPage(QStringLiteral("region_group")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
  QWidget* page = window.settingsPage(QStringLiteral("region_group"));
  ASSERT_NE(page, nullptr);
  EXPECT_EQ(page->objectName(), QStringLiteral("S11"));
  EXPECT_FALSE(qobject_cast<RegionGroupPage*>(page)->canEditRegions());
}
