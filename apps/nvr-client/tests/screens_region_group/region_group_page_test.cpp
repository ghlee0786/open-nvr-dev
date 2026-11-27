// 지역 · 그룹(S11) 화면 시험 — 서버처럼 상태를 갖는 가짜 REST 로 트리 · 그룹 · 미배치 · 상세 채움, 지역 추가 · 이름 바꾸기 ·
// 끌어 옮기기(트리에 놓기) · 카메라 이동 확인 · 지역 삭제 위험 확인(안에 있는 것을 먼저 옮김) · 그룹 추가 · 배정 · 순서 · 삭제 ·
// 저장 실패 띠(다시 시도 · 버리기 · 실패 중에도 편집) · 충돌 · 불러오는 중 · 오류 · 권한 없음 · 서버 준비 중 · 읽기 전용 ·
// 상태 점 · 끌기 태그 · 하위 그룹 · 설치(마법사 입구)를 본다.
// "보내지 않았다" 는 고정 대기 없이 본다: 화면은 변경을 보내는 그 자리에서 busy() 가 켜지므로, 동작 직후 busy() 가 꺼져 있고
// 쓰기 요청이 0 이면 보낸 것이 없다.
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTest>
#include <QToolTip>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/discovery/discovery_wizard.h"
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
using nvr::client::screens::region_group::Group;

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
      if (delete_status_ != 200) return Response::error(delete_status_, QStringLiteral("internal"), QStringLiteral("NODE-A 응답 없음"));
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

  std::unique_ptr<RegionGroupPage> page(net::SessionManager* session = nullptr, SState* first_state = nullptr) {
    auto p = std::make_unique<RegionGroupPage>(RegionGroupPage::Deps{&rest_, session});
    p->resize(1440, 860);
    p->show();
    auto* state = p->findChild<ui::kit::ScreenState*>(QStringLiteral("S11-state"));
    if (first_state) *first_state = state->state();  // 보이자마자(응답 전)
    // 첫 불러오기는 가짜 REST 왕복 세 번 — 병렬 ctest · 동시 검사 부하에서 5초(waitFor 기본)를 넘을 수 있다
    EXPECT_TRUE(test::waitUntil([&] { return state->state() != SState::Loading; }, 15000));
    return p;
  }
  // 보이는 상태 카드의 동작 버튼(바깥 S11-state 의 [다시 시도] 등)
  static QPushButton* visibleStateAction(QWidget* root) {
    for (QPushButton* b : root->findChildren<QPushButton*>(QStringLiteral("stateAction")))
      if (b->isVisible()) return b;
    return nullptr;
  }
  // 그 ScreenState 의 카드 글(stateTitle · stateBody) — 안에 든 다른 ScreenState(S11-04-state)의 것은 건너뛴다
  static QString stateText(ui::kit::ScreenState* state, const QString& name) {
    for (QLabel* l : state->findChildren<QLabel*>(name)) {
      QObject* o = l->parent();
      while (o && !qobject_cast<ui::kit::ScreenState*>(o)) o = o->parent();
      if (o == state) return l->text();
    }
    return {};
  }
  // 위젯 가운데 화소
  static QColor centerPixel(QWidget* w) {
    const QImage img = w->grab().toImage();
    return img.pixelColor(img.width() / 2, img.height() / 2);
  }
  static bool near(const QColor& a, const QColor& b) {
    return std::abs(a.red() - b.red()) < 24 && std::abs(a.green() - b.green()) < 24 && std::abs(a.blue() - b.blue()) < 24;
  }
  static QColor token(const char* t) { return ui::ThemeManager::instance().color(QString::fromLatin1(t)); }
  // 사각형 안에 그 색에 가까운 화소가 있는가 · 가장 밝은 화소의 밝기
  static int countNear(const QImage& img, const QRect& r, const QColor& c) {
    int n = 0;
    for (int y = std::max(0, r.top()); y <= std::min(img.height() - 1, r.bottom()); ++y)
      for (int x = std::max(0, r.left()); x <= std::min(img.width() - 1, r.right()); ++x)
        if (near(img.pixelColor(x, y), c)) ++n;
    return n;
  }
  // 파란 기가 도는 화소(--ac 글자 — 흐리게 그려도 남는다)
  static int countBluish(const QImage& img, const QRect& r) {
    int n = 0;
    for (int y = std::max(0, r.top()); y <= std::min(img.height() - 1, r.bottom()); ++y)
      for (int x = std::max(0, r.left()); x <= std::min(img.width() - 1, r.right()); ++x) {
        const QColor c = img.pixelColor(x, y);
        if (c.blue() - c.red() > 50 && c.blue() - c.green() > 20) ++n;
      }
    return n;
  }
  static int maxLightness(const QImage& img, const QRect& r) {
    int m = 0;
    for (int y = std::max(0, r.top()); y <= std::min(img.height() - 1, r.bottom()); ++y)
      for (int x = std::max(0, r.left()); x <= std::min(img.width() - 1, r.right()); ++x)
        m = std::max(m, img.pixelColor(x, y).lightness());
    return m;
  }
  // 맥락 메뉴의 동작(이름으로)
  static QAction* menuAction(QMenu* menu, const QString& name) {
    for (QAction* a : menu->actions())
      if (a->objectName() == name) return a;
    ADD_FAILURE() << name.toStdString();
    return nullptr;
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
  int delete_status_ = 200;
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
  // 카드: 서버 목록 순서(이름 순 아님) · 조사 실패는 ✕ + 글자(색만으로 가르지 않게) · 나머지는 IP
  EXPECT_EQ(un->topLevelItem(0)->data(0, kSubRole).toString(), QStringLiteral("10.0.30.13"));  // 주차 XNO-8082R(서버 순서 첫째)
  EXPECT_EQ(un->topLevelItem(1)->data(0, kSubRole).toString(), QStringLiteral("✕ 조사 실패 · 배치만"));  // Hikvision
  EXPECT_EQ(un->topLevelItem(1)->data(0, kSubToneRole).toString(), QStringLiteral("rect"));
  EXPECT_TRUE(un->topLevelItem(0)->data(0, kCardRole).toBool());
  EXPECT_EQ(un->currentItem(), un->topLevelItem(0));  // 첫 카드가 골라져 있다(캔버스의 강조 카드)

  // 첫 최상위 지역이 골라져 있다
  EXPECT_EQ(p->selectedRegion(), QStringLiteral("main"));
  p->selectRegion("gate");
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-title"))->text(), QStringLiteral("정문"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-path"))->text(), QStringLiteral("본관동"));
  EXPECT_EQ(find<QLineEdit>(p.get(), QStringLiteral("S11-04-edit"))->text(), QStringLiteral("정문"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-count"))->text(), QStringLiteral("직접 1 · 하위 포함 2대"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-rules"))->text(), QStringLiteral("1개 ·"));
  // 서버가 type · map_name 을 주지 않는다 — 유형은 꺼짐 + 이유, 배지 없음, 평면도는 서버 준비 중
  auto* type = find<QComboBox>(p.get(), QStringLiteral("S11-04-type"));
  EXPECT_FALSE(type->isEnabled());
  EXPECT_TRUE(type->toolTip().contains(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S11-04-badge"))->isVisible());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-map"))->text(), QStringLiteral("서버 준비 중"));
  EXPECT_TRUE(tree->findItem(QLatin1Char('r'), "gate")->data(0, kBadgeRole).toString().isEmpty());
  EXPECT_EQ(tree->findItem(QLatin1Char('c'), "ptz")->data(0, kBadgeRole).toString(), QStringLiteral("카메라"));
  EXPECT_NE(find<QPushButton>(p.get(), QStringLiteral("S11-04-move-0")), nullptr);
  EXPECT_NE(find<QPushButton>(p.get(), QStringLiteral("S11-04-move-1")), nullptr);  // 101호의 BulletCam1 도
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  // 저장한 것이 없어도 서버와 맞춘 시각(캔버스 "✓ 저장됨 14:31")
  EXPECT_TRUE(QRegularExpression(QStringLiteral("^✓ 저장됨 \\d\\d:\\d\\d$"))
                  .match(find<QLabel>(p.get(), QStringLiteral("S11-status"))->text())
                  .hasMatch());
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
  EXPECT_FALSE(p->busy());  // 보냈다면 이 자리에서 켜진다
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
  EXPECT_FALSE(p->busy());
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
  EXPECT_FALSE(target->isVisible());  // 끌어 놓은 곳이 정해져 있다 — 굵은 이름
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-04-target-name"))->text(), QStringLiteral("별관동"));
  // 볼 수 있는 사람 변화 — access-preview 가 없는 서버(404)면 서버 준비 중 카드
  EXPECT_TRUE(waitFor([&] { return dlg->findChild<QWidget*>(QStringLiteral("S11-04-impact")) != nullptr; }));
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

TEST_F(RegionGroupTest, DeleteRegionNeedsCheckAndMovesContentsFirst) {
  auto p = page();
  p->selectRegion("gate");
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-05")), Qt::LeftButton);
  QDialog* dlg = nullptr;
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-05-dialog"))) != nullptr; }));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-title"))->text(), QStringLiteral("지역 삭제 · 정문"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-inside"))->text(), QStringLiteral("하위 지역 1 · 카메라 2대"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-target"))->text(), QStringLiteral("본관동"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-rules"))->text(), QStringLiteral("⚠ 1개 함께 삭제"));
  // 볼 수 있는 사람 — access-preview 가 없는 서버면 서버 준비 중
  EXPECT_TRUE(waitFor([&] { return find<QLabel>(dlg, QStringLiteral("S11-05-lose"))->text() == QStringLiteral("서버 준비 중"); }));
  auto* execute = find<QPushButton>(dlg, QStringLiteral("S11-05-execute"));
  auto* check = find<QCheckBox>(dlg, QStringLiteral("S11-05-ok"));
  EXPECT_EQ(execute->text(), QStringLiteral("옮기고 삭제"));
  // toggleDelOk — 체크 전에는 꺼짐 + 이유, 체크하면 켜짐, 다시 풀면 꺼짐
  EXPECT_FALSE(execute->isEnabled());
  EXPECT_EQ(execute->toolTip(), QStringLiteral("확인란을 먼저 체크하세요"));
  // 꺼진 버튼 위에 올리면 그 이유가 툴팁으로 뜬다
  QHelpEvent hover(QEvent::ToolTip, execute->rect().center(), execute->mapToGlobal(execute->rect().center()));
  QApplication::sendEvent(execute, &hover);
  EXPECT_EQ(QToolTip::text(), QStringLiteral("확인란을 먼저 체크하세요"));
  QToolTip::hideText();
  EXPECT_TRUE(find<QPushButton>(dlg, QStringLiteral("S11-05-cancel"))->isDefault());  // Enter 는 취소
  // 사용자처럼 체크 상자를 눌러 켜고 · 끄고 · 켠다 — 사유가 없으면 체크해도 꺼짐(공통 규칙 위험 동작: 사유 + 2차 확인)
  QTest::mouseClick(check, Qt::LeftButton, {}, QPoint(8, check->height() / 2));
  EXPECT_TRUE(check->isChecked());
  EXPECT_FALSE(execute->isEnabled());
  EXPECT_EQ(execute->toolTip(), QStringLiteral("사유를 적으세요 — 감사 기록에 남습니다"));
  find<QLineEdit>(dlg, QStringLiteral("S11-05-reason"))->setText(QStringLiteral("정문 구역 통합"));
  EXPECT_TRUE(execute->isEnabled());
  EXPECT_TRUE(execute->toolTip().isEmpty());
  QTest::mouseClick(check, Qt::LeftButton, {}, QPoint(48, check->height() / 2));  // 글자 쪽을 눌러도
  EXPECT_FALSE(check->isChecked());
  EXPECT_FALSE(execute->isEnabled());
  QTest::keyClick(check, Qt::Key_Space);  // 키보드로도
  EXPECT_TRUE(check->isChecked());
  EXPECT_EQ(writes(), 0);
  QTest::mouseClick(execute, Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return !regions_.count("gate"); }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(regions_["r101"]["parent_id"], "main");
  EXPECT_EQ(cams_["ptz"]["region_id"], "main");
  // 차례: 하위 지역 옮기기 → 카메라 옮기기 → 삭제
  QStringList order;
  for (const auto& r : http_.requests())
    if (r.method != "GET") order << QString::fromLatin1(r.method) + QLatin1Char(' ') + r.path;
  EXPECT_EQ(order, (QStringList{"PUT /api/v1/regions/r101", "PUT /api/v1/cameras/ptz", "DELETE /api/v1/regions/gate"}));
  // 사유는 DELETE 본문으로(서버가 감사에 남긴다)
  EXPECT_EQ(http_.requests("DELETE", "/api/v1/regions/gate").last().json()["reason"], "정문 구역 통합");
  EXPECT_TRUE(waitFor([&] { return p->selectedRegion() == QStringLiteral("main"); }));
}

// confirmDelete 의 sel = 상위 는 모두 성공했을 때만 — 옮기기는 되고 DELETE 가 실패하면 지역이 남아 그대로 고른다
TEST_F(RegionGroupTest, DeleteFailureKeepsRegionSelected) {
  auto p = page();
  p->selectRegion("gate");
  delete_status_ = 500;
  QDialog* dlg = p->askDeleteRegion();
  ASSERT_NE(dlg, nullptr);
  find<QLineEdit>(dlg, QStringLiteral("S11-05-reason"))->setText(QStringLiteral("정리"));
  find<QCheckBox>(dlg, QStringLiteral("S11-05-ok"))->setChecked(true);
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-05-execute")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return p->saveFailed() && !p->busy(); }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(regions_["r101"]["parent_id"], "main");  // 앞의 옮기기는 됐다
  EXPECT_TRUE(regions_.count("gate"));
  EXPECT_EQ(p->selectedRegion(), QStringLiteral("gate"));
  // 다시 시도 — 남은 DELETE 만 보내고, 성공하면 상위를 고른다
  delete_status_ = 200;
  http_.clearRequests();
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-retry")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return !regions_.count("gate"); }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(writes(), 1);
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
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-failed-what"))->toolTip(), QStringLiteral("별관동 → 본관동"));
  // 변경 유지 — 트리는 실패한 변경을 보인다(별관동이 본관동 아래). 서버는 그대로.
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  QTreeWidgetItem* annex = tree->findItem(QLatin1Char('r'), "annex");
  ASSERT_NE(annex, nullptr);
  ASSERT_NE(annex->parent(), nullptr);
  EXPECT_EQ(annex->parent()->data(0, kIdRole).toString(), QStringLiteral("main"));
  EXPECT_EQ(regions_["annex"]["parent_id"], nullptr);
  // 캔버스 저장 실패 상태처럼 다른 편집은 그대로 된다(띠는 남는다)
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S11-01-add"))->isEnabled());
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S11-04-move-0"))->isEnabled());
  // 다시 시도
  put_status_ = 200;
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-retry")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return regions_["annex"]["parent_id"] == "main"; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S11-failed"))->isVisible());
  // 버리기 — 실패한 카메라 이동은 미배치 열에서 빠져 보이다가, 버리면 곧바로 서버 값(미배치)으로 돌아온다
  put_status_ = 500;
  p->acceptSuggestion("un1");  // 제안이 없어 보내지 않는다
  EXPECT_FALSE(p->busy());
  QDialog* dlg = p->askMoveCamera("un1", "annex");
  ASSERT_NE(dlg, nullptr);
  dlg->accept();
  ASSERT_TRUE(waitFor([&] { return p->saveFailed() && !p->busy(); }));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-03-count"))->text(), QStringLiteral("1"));
  EXPECT_EQ(find<DropTree>(p.get(), QStringLiteral("S11-03-list"))->findItem(QLatin1Char('c'), "un1"), nullptr);
  EXPECT_NE(tree->findItem(QLatin1Char('c'), "un1"), nullptr);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-failed-what"))->text(), QStringLiteral("주차 XNO-8082R → 별관동"));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-discard")), Qt::LeftButton);
  EXPECT_FALSE(p->saveFailed());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-03-count"))->text(), QStringLiteral("2"));
  EXPECT_EQ(tree->findItem(QLatin1Char('c'), "un1"), nullptr);
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(cams_["un1"]["region_id"], nullptr);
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
  EXPECT_FALSE(p->busy());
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
  // 꺼진 까닭은 툴팁 "권한: … 필요"(공통 규칙)
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S11-01-add"))->toolTip(), QStringLiteral("권한: region.manage 필요"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S11-02-add"))->toolTip(), QStringLiteral("권한: group.manage 필요"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S11-05"))->toolTip(), QStringLiteral("권한: region.manage 필요"));
  // 맥락 메뉴도 같은 규칙
  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  QMenu* menu = p->contextMenu(groups, groups->findItem(QLatin1Char('g'), "g1"));
  ASSERT_NE(menu, nullptr);
  QAction* members = menuAction(menu, QStringLiteral("S11-menu-members"));
  ASSERT_NE(members, nullptr);
  EXPECT_FALSE(members->isEnabled());
  EXPECT_EQ(members->toolTip(), QStringLiteral("권한: group.manage 필요"));
  delete menu;
  EXPECT_TRUE(find<QLineEdit>(p.get(), QStringLiteral("S11-04-edit"))->isReadOnly());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S11-03"))->isVisible());  // 미배치는 관리자만
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  dropOn(tree, tree->findItem(QLatin1Char('r'), "annex"), QLatin1Char('r'), "gate");
  EXPECT_FALSE(p->busy());
  EXPECT_EQ(writes(), 0);
  EXPECT_EQ(p->askDeleteRegion(), nullptr);
}

// ---------------------------------------------------------------- 와이어프레임 핸들러(RegionGroup.dc.html DCLogic)

// region[n].pick — 지역을 누르면 상세가 그 지역으로(카메라 행은 고르지 않는다). 서버가 type 을 주면 배지 · 유형 칸.
TEST_F(RegionGroupTest, PickRegionShowsTypeBadgeAndSavesType) {
  regions_["main"]["type"] = "building";
  regions_["gate"]["type"] = "zone";
  regions_["r101"]["type"] = "room";
  regions_["annex"]["type"] = nullptr;
  regions_["main"]["map_name"] = "본관동_1F.png";
  auto p = page();
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  tree->expandAll();
  QTreeWidgetItem* gate = tree->findItem(QLatin1Char('r'), "gate");
  EXPECT_EQ(gate->data(0, kBadgeRole).toString(), QStringLiteral("구역"));
  EXPECT_EQ(gate->data(0, kBadgeToneRole).toString(), QStringLiteral("evt"));
  EXPECT_EQ(tree->findItem(QLatin1Char('r'), "main")->data(0, kBadgeToneRole).toString(), QStringLiteral("ac"));
  // 누르기
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualItemRect(gate).center());
  ASSERT_EQ(p->selectedRegion(), QStringLiteral("gate"));
  auto* badge = find<QLabel>(p.get(), QStringLiteral("S11-04-badge"));
  EXPECT_TRUE(badge->isVisible());
  EXPECT_EQ(badge->text(), QStringLiteral("구역"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-title"))->text(), QStringLiteral("정문"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-04-map"))->text(), QStringLiteral("없음"));
  auto* type = find<QComboBox>(p.get(), QStringLiteral("S11-04-type"));
  EXPECT_TRUE(type->isEnabled());
  EXPECT_EQ(type->currentText(), QStringLiteral("구역"));
  // 카메라 행을 눌러도 고른 지역은 그대로 — 강조(--sel)와 왼쪽 2px 막대도 지역 행에 남는다
  QTreeWidgetItem* ptz = tree->findItem(QLatin1Char('c'), "ptz");
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualItemRect(ptz).center());
  EXPECT_EQ(p->selectedRegion(), QStringLiteral("gate"));
  EXPECT_EQ(tree->currentItem(), ptz);  // 현재 항목(끌기 · 메뉴 대상)만 옮긴다
  EXPECT_TRUE(gate->isSelected());
  EXPECT_FALSE(ptz->isSelected());
  QApplication::processEvents();
  const QImage shot = tree->viewport()->grab().toImage();
  const QRect gate_row = tree->visualItemRect(gate), ptz_row = tree->visualItemRect(ptz);
  EXPECT_TRUE(near(shot.pixelColor(0, gate_row.center().y()), token("ac"))) << "고른 지역 행의 2px 막대";
  EXPECT_FALSE(near(shot.pixelColor(0, ptz_row.center().y()), token("ac"))) << "카메라 행에는 막대 없음";
  EXPECT_TRUE(near(shot.pixelColor(shot.width() / 2, gate_row.top() + 2), token("sel")));
  EXPECT_FALSE(near(shot.pixelColor(shot.width() / 2, ptz_row.top() + 2), token("sel")));
  // 유형 바꾸기 → PUT {type}
  p->setRegionType("gate", "floor");
  ASSERT_TRUE(waitFor([&] { return regions_["gate"]["type"] == "floor"; }));
  ASSERT_TRUE(settled(p.get()));
  p->selectRegion("main");
  // 연결된 평면도는 링크(캔버스 "본관동_1F.png") → E-map 으로
  auto* map_open = find<QPushButton>(p.get(), QStringLiteral("S11-04-map-open"));
  EXPECT_TRUE(map_open->isVisible());
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S11-04-map"))->isVisible());
  EXPECT_EQ(map_open->text(), QStringLiteral("본관동_1F.png"));
  QSignalSpy intents(p.get(), &RegionGroupPage::intentRequested);
  QTest::mouseClick(map_open, Qt::LeftButton);
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("emap.open"));
  EXPECT_EQ(intents[0][1].toMap().value(QStringLiteral("region_id")).toString(), QStringLiteral("main"));
}

// c.move → 이동 확인(볼 수 있는 사람 변화) · closeDialog(✕ · 취소) · confirmMove
TEST_F(RegionGroupTest, MoveDialogShowsAccessChangeAndClosesWithoutWrite) {
  http_.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& req) {
    if (!req.path.endsWith(QStringLiteral("/access-preview"))) return Response::error(404, QStringLiteral("not_found"), QString());
    const bool annex = req.query.queryItemValue(QStringLiteral("region_id")) == QStringLiteral("annex");
    return Response::json(200, {{"lose", annex ? json::array({{{"user", "이관제"}, {"role", "관제요원"}, {"rule", "본관동 규칙"}},
                                                            {{"user", "박야간"}, {"role", "관제요원"}, {"rule", "본관동 규칙"}}})
                                               : json::array()},
                                {"gain", json::array({{{"user", "최별관"}, {"role", "관제요원"}, {"rule", "별관동 규칙"}}})},
                                {"same", 5},
                                {"same_note", "관리자 · 감사자 · Group1 규칙"}});
  }, true);
  auto p = page();
  p->selectRegion("gate");
  // [다른 지역으로] — 캔버스처럼 옮길 곳이 정해진 채(굵은 이름) − · + · = 상자가 곧바로 보인다
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-04-move-1")), Qt::LeftButton);  // BulletCam1(101호)
  QDialog* dlg = nullptr;
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-04-dialog"))) != nullptr; }));
  auto* target = find<QComboBox>(dlg, QStringLiteral("S11-04-target"));
  auto* target_name = find<QLabel>(dlg, QStringLiteral("S11-04-target-name"));
  EXPECT_FALSE(target->isVisible());
  EXPECT_TRUE(target_name->isVisible());
  EXPECT_EQ(target_name->text(), QStringLiteral("별관동"));  // 본관동 › 정문 › 101호 → 옆 건물
  EXPECT_TRUE(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-ok"))->isEnabled());
  QWidget* lose = nullptr;
  ASSERT_TRUE(waitFor([&] { return (lose = dlg->findChild<QWidget*>(QStringLiteral("S11-04-lose"))) != nullptr; }));
  EXPECT_EQ(lose->findChildren<QLabel*>().first()->text(), QStringLiteral("− 볼 수 없게 됨 2"));
  EXPECT_EQ(lose->findChildren<QLabel*>().at(1)->textFormat(), Qt::PlainText);  // 이름은 서버 글 — 서식 해석 안 함
  auto* gain = find<QWidget>(dlg, QStringLiteral("S11-04-gain"));
  EXPECT_EQ(gain->findChildren<QLabel*>().first()->text(), QStringLiteral("+ 새로 볼 수 있음 1"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-04-same"))->text(), QStringLiteral("= 그대로 5명 (관리자 · 감사자 · Group1 규칙)"));
  const auto previews = http_.requests("GET", "/api/v1/cameras/bc1/access-preview");
  ASSERT_FALSE(previews.isEmpty());
  EXPECT_EQ(previews.last().query.queryItemValue(QStringLiteral("region_id")), QStringLiteral("annex"));
  // [바꾸기] — 목록을 열어 다른 곳을 고른다. 지금 지역 그대로면 [옮기기] 꺼짐
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-04-target-change")), Qt::LeftButton);
  EXPECT_TRUE(target->isVisible());
  EXPECT_FALSE(target_name->isVisible());
  target->setCurrentIndex(target->findData("r101"));
  EXPECT_FALSE(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-ok"))->isEnabled());
  EXPECT_TRUE(waitFor([&] { return dlg->findChild<QWidget*>(QStringLiteral("S11-04-lose")) == nullptr; }));
  target->setCurrentIndex(target->findData("annex"));
  EXPECT_TRUE(waitFor([&] { return dlg->findChild<QWidget*>(QStringLiteral("S11-04-lose")) != nullptr; }));
  // ✕ 닫기 = 보내지 않음
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-close")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  EXPECT_EQ(writes(), 0);
  // 다시 열어 [취소] — 보내지 않음, [취소] 가 기본 버튼
  dlg = p->askMoveCamera("bc1", "annex");
  ASSERT_NE(dlg, nullptr);
  EXPECT_TRUE(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-cancel"))->isDefault());
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-cancel")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  EXPECT_EQ(writes(), 0);
  // Esc = 닫기(보내지 않음)
  dlg = p->askMoveCamera("bc1", "annex");
  ASSERT_NE(dlg, nullptr);
  QTest::keyClick(dlg, Qt::Key_Escape);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  EXPECT_EQ(writes(), 0);
  // confirmMove
  dlg = p->askMoveCamera("bc1", "annex");
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-ok")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return cams_["bc1"]["region_id"] == "annex"; }));
}

// spare 14 · 401e: 이름을 볼 권한이 없으면(names_hidden) 목록 대신 수(lose_count · gain_count)와 안내 — 이동 · 삭제 둘 다
TEST_F(RegionGroupTest, AccessPreviewNamesHiddenShowsCounts) {
  const json hidden = {{"lose_count", 3}, {"gain_count", 1}, {"same", 4}, {"names_hidden", true},
                       {"lose", json::array()}, {"gain", json::array()}};
  for (const char* prefix : {"/api/v1/cameras/", "/api/v1/regions/"})
    http_.route("GET", prefix, [hidden](const FakeHttpServer::Request& req) {
      if (!req.path.endsWith(QStringLiteral("/access-preview"))) return Response::error(404, QStringLiteral("not_found"), QString());
      return Response::json(200, hidden);
    }, true);
  auto p = page();
  p->selectRegion("gate");
  QDialog* dlg = p->askMoveCamera("bc1", "annex");
  ASSERT_NE(dlg, nullptr);
  QWidget* lose = nullptr;
  ASSERT_TRUE(waitFor([&] { return (lose = dlg->findChild<QWidget*>(QStringLiteral("S11-04-lose"))) != nullptr; }));
  EXPECT_EQ(lose->findChildren<QLabel*>().first()->text(), QStringLiteral("− 볼 수 없게 됨 3"));
  EXPECT_EQ(find<QWidget>(dlg, QStringLiteral("S11-04-gain"))->findChildren<QLabel*>().first()->text(),
            QStringLiteral("+ 새로 볼 수 있음 1"));
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("S11-04-names-hidden"))->text().contains(QStringLiteral("이름")));
  QTest::keyClick(dlg, Qt::Key_Escape);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  dlg = p->askDeleteRegion();
  ASSERT_NE(dlg, nullptr);
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(dlg, QStringLiteral("S11-05-lose"))->text() == QStringLiteral("− 3"); }));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-lose"))->property("tone").toString(), QStringLiteral("bad"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-gain"))->text(), QStringLiteral("+ 1"));
  EXPECT_EQ(writes(), 0);
}

// openDelete → 삭제 확인: 볼 수 있는 사람 "− n · + n" · closeDialog(✕)
TEST_F(RegionGroupTest, DeleteDialogShowsPeopleChangeAndCloses) {
  http_.route("GET", "/api/v1/regions/", [](const FakeHttpServer::Request& req) {
    if (!req.path.endsWith(QStringLiteral("/access-preview"))) return Response::error(404, QStringLiteral("not_found"), QString());
    return Response::json(200, {{"lose", json::array({"u1", "u2"})}, {"gain", json::array()}, {"same", 6}});
  }, true);
  auto p = page();
  p->selectRegion("gate");
  QDialog* dlg = p->askDeleteRegion();
  ASSERT_NE(dlg, nullptr);
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(dlg, QStringLiteral("S11-05-lose"))->text() == QStringLiteral("− 2"); }));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-lose"))->property("tone").toString(), QStringLiteral("bad"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-gain"))->text(), QStringLiteral("+ 0"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-05-map"))->text(), QStringLiteral("서버 준비 중"));
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-05-close")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-05-dialog")) == nullptr; }));
  EXPECT_EQ(writes(), 0);
  EXPECT_EQ(p->selectedRegion(), QStringLiteral("gate"));
  // Esc = 닫기(체크 · 사유가 있어도 보내지 않음)
  dlg = p->askDeleteRegion();
  ASSERT_NE(dlg, nullptr);
  find<QLineEdit>(dlg, QStringLiteral("S11-05-reason"))->setText(QStringLiteral("정리"));
  find<QCheckBox>(dlg, QStringLiteral("S11-05-ok"))->setChecked(true);
  QTest::keyClick(dlg, Qt::Key_Escape);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-05-dialog")) == nullptr; }));
  EXPECT_EQ(writes(), 0);
  EXPECT_EQ(p->selectedRegion(), QStringLiteral("gate"));
}

// acceptAxis — 미배치 카드의 [제안대로] 를 누르면 제안된 지역으로 바로(카드가 빠지고 수가 준다)
TEST_F(RegionGroupTest, AcceptSuggestionMovesUnassignedCamera) {
  cams_["un1"]["suggested_region_id"] = "annex";
  auto p = page();
  auto* un = find<DropTree>(p.get(), QStringLiteral("S11-03-list"));
  QTreeWidgetItem* card = un->findItem(QLatin1Char('c'), "un1");
  ASSERT_NE(card, nullptr);
  EXPECT_EQ(card->data(0, kSuggestRole).toString(), QStringLiteral("제안 · 별관동"));
  EXPECT_TRUE(un->findItem(QLatin1Char('c'), "un2")->data(0, kSuggestRole).toString().isEmpty());
  const QModelIndex index = un->model()->index(un->indexOfTopLevelItem(card), 0);
  const QRect button = RowDelegate::suggestButtonRect(un->visualItemRect(card), index);
  ASSERT_TRUE(button.isValid());
  ASSERT_TRUE(un->viewport()->rect().contains(button));
  QTest::mouseClick(un->viewport(), Qt::LeftButton, {}, button.center());
  ASSERT_TRUE(waitFor([&] { return cams_["un1"]["region_id"] == "annex"; }));
  EXPECT_EQ(http_.requests("PUT", "/api/v1/cameras/un1").size(), 1);
  ASSERT_TRUE(settled(p.get()));
  EXPECT_TRUE(waitFor([&] { return find<QLabel>(p.get(), QStringLiteral("S11-03-count"))->text() == QStringLiteral("1"); }));
  EXPECT_EQ(un->findItem(QLatin1Char('c'), "un1"), nullptr);
  EXPECT_EQ(find<DropTree>(p.get(), QStringLiteral("S11-01-tree"))->findItem(QLatin1Char('r'), "annex")->text(1), QStringLiteral("1"));
}

// 서버 전환 중 — 변경 잠김 · 응답 없음으로 실패한 변경은 전환이 끝나면 한 번 자동으로 다시 보낸다
TEST_F(RegionGroupTest, SwitchingLocksAndResendsAfterFailover) {
  auto p = page();
  http_.close();  // 노드 장애 — 응답 없음
  p->renameRegion("gate", QStringLiteral("정문2"));
  ASSERT_TRUE(waitFor([&] { return p->saveFailed() && !p->busy(); }, 15000));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S11-failed-text"))->text().startsWith(QStringLiteral("서버 응답 없음")));
  p->setSwitching(true);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("switching"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S11-status"))->text().startsWith(QStringLiteral("⟳ 서버 전환 중")));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S11-01-add"))->isEnabled());
  EXPECT_EQ(p->askDeleteRegion(), nullptr);
  ASSERT_TRUE(http_.restart());
  p->setSwitching(false);
  ASSERT_TRUE(waitFor([&] { return regions_["gate"]["name"] == "정문2"; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
}

// 마법사 3/5 — 단계 칩 · [이전] · [다음: 녹화 설정]
TEST_F(RegionGroupTest, WizardStepShowsNavigation) {
  auto p = page();
  auto* chip = find<QLabel>(p.get(), QStringLiteral("S11-wizard"));
  auto* next = find<QPushButton>(p.get(), QStringLiteral("S11-next"));
  EXPECT_FALSE(chip->isVisible());
  EXPECT_FALSE(next->isVisible());
  p->setWizard(true);
  EXPECT_TRUE(chip->isVisible());
  EXPECT_EQ(chip->text(), QStringLiteral("카메라 추가 3/5"));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S11-prev"))->isVisible());
  QSignalSpy intents(p.get(), &RegionGroupPage::intentRequested);
  QTest::mouseClick(next, Qt::LeftButton);
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("settings.open"));
  EXPECT_EQ(intents[0][1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("camera"));
  EXPECT_FALSE(p->wizard());
  // [이전] = 2/5 기능 조사로
  p->setWizard(true);
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-prev")), Qt::LeftButton);
  ASSERT_EQ(intents.size(), 2);
  EXPECT_EQ(intents[1][0].toString(), QStringLiteral("settings.open"));
  EXPECT_EQ(intents[1][1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("discovery"));
  EXPECT_FALSE(p->wizard());
  EXPECT_FALSE(chip->isVisible());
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
  // 카메라 추가 마법사 3/5 로 열기 → 단계 표시, 설정 목록으로 다시 열면 꺼짐
  EXPECT_TRUE(host.hasIntent(QStringLiteral("region_group.wizard")));
  host.invoke(QStringLiteral("region_group.wizard"));
  EXPECT_TRUE(qobject_cast<RegionGroupPage*>(page)->wizard());
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
  EXPECT_FALSE(qobject_cast<RegionGroupPage*>(page)->wizard());
}

// 카메라 추가 마법사의 실제 입구 — 마법사(discovery)가 등록을 마치고 settings.open {page: region_group} 을 보내면 3/5 로 연다
TEST(RegionGroupInstall, DiscoveryWizardOpensStepThree) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installDiscovery(ctx);
  screens::installRegionGroup(ctx);
  host.invoke(QStringLiteral("camera.add"));
  auto* wizard = qobject_cast<screens::discovery::DiscoveryWizard*>(window.settingsPage(QStringLiteral("discovery")));
  ASSERT_NE(wizard, nullptr);
  // 등록을 마친 마법사가 보내는 것과 같은 신호(discovery_wizard.cpp registerNext)
  emit wizard->intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
  auto* page = qobject_cast<RegionGroupPage*>(window.settingsPage(QStringLiteral("region_group")));
  ASSERT_NE(page, nullptr);
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("region_group"));
  EXPECT_TRUE(page->wizard());
  // 다른 의도(예: 다른 페이지)는 켜지 않는다 · 설정 목록으로 다시 열면 꺼진다
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
  EXPECT_FALSE(page->wizard());
  emit wizard->intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}});
  EXPECT_FALSE(page->wizard());
  // [이전] → 마법사(discovery) 페이지로
  host.invoke(QStringLiteral("camera.add"));
  emit wizard->intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
  ASSERT_TRUE(page->wizard());
  QTest::mouseClick(page->findChild<QPushButton*>(QStringLiteral("S11-prev")), Qt::LeftButton);
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("discovery"));
  EXPECT_FALSE(page->wizard());
}

// 화면 상태 — 불러오는 중(보이자마자) · 오류(카메라 목록 실패 → 원인 + [다시 시도])
TEST_F(RegionGroupTest, LoadingThenErrorOffersRetry) {
  int cameras_status = 500;
  http_.route("GET", "/api/v1/cameras", [this, &cameras_status](const auto&) {
    if (cameras_status != 200) return Response::error(cameras_status, QStringLiteral("internal"), QStringLiteral("DB 잠김"));
    json a = json::array();
    for (const auto& [k, v] : cams_) a.push_back(v);
    return Response::json(200, a);
  });
  SState first = SState::Ready;
  auto p = page(nullptr, &first);
  EXPECT_EQ(first, SState::Loading);
  auto* state = find<ui::kit::ScreenState>(p.get(), QStringLiteral("S11-state"));
  ASSERT_EQ(state->state(), SState::Error);
  const QString title = stateText(state, QStringLiteral("stateTitle"));
  EXPECT_TRUE(title.contains(QStringLiteral("카메라 목록을 받지 못했습니다"))) << title.toStdString();
  EXPECT_TRUE(title.contains(QStringLiteral("DB 잠김"))) << title.toStdString();
  QPushButton* retry = visibleStateAction(p.get());
  ASSERT_NE(retry, nullptr);
  EXPECT_EQ(retry->text(), QStringLiteral("다시 시도"));
  cameras_status = 200;
  QTest::mouseClick(retry, Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready; }));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-03-count"))->text(), QStringLiteral("2"));
}

// 권한 없음 — 카메라 목록이 403 이면 권한 없음 카드(무엇이 필요한지)
TEST_F(RegionGroupTest, CameraListForbiddenShowsNoPermission) {
  http_.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::error(403, QStringLiteral("forbidden"), QStringLiteral("camera.view 필요"));
  });
  auto p = page();
  auto* state = find<ui::kit::ScreenState>(p.get(), QStringLiteral("S11-state"));
  ASSERT_EQ(state->state(), SState::NoPermission);
  EXPECT_TRUE(stateText(state, QStringLiteral("stateBody")).contains(QStringLiteral("카메라 보기")));
}

// S11-04 이 지역의 카메라 — 상태 점이 실제로 칠해진다(연결 = --ok 채움, 끊김 = 빈 점)
TEST_F(RegionGroupTest, DetailCameraRowShowsStatusDot) {
  cams_["ptz"]["state"] = "streaming";
  cams_["bc1"]["state"] = "offline";
  auto p = page();
  p->selectRegion("gate");
  QApplication::processEvents();
  QList<QLabel*> dots;
  for (QLabel* l : find<QWidget>(p.get(), QStringLiteral("S11-04-cams"))->findChildren<QLabel*>())
    if (l->property("dot").isValid()) dots << l;
  ASSERT_EQ(dots.size(), 2);
  QLabel* on = dots[0]->property("dot") == QStringLiteral("on") ? dots[0] : dots[1];
  QLabel* off = on == dots[0] ? dots[1] : dots[0];
  EXPECT_TRUE(on->isVisible());
  EXPECT_EQ(on->size(), QSize(7, 7));
  EXPECT_EQ(on->toolTip(), QStringLiteral("● 연결됨"));
  EXPECT_EQ(off->toolTip(), QStringLiteral("○ 끊김 · offline"));
  const QColor ok = ui::ThemeManager::instance().color(QStringLiteral("ok"));
  EXPECT_TRUE(near(centerPixel(on), ok)) << centerPixel(on).name().toStdString();  // 투명으로 덮이면 줄 바탕(pn)이 보인다
  EXPECT_FALSE(near(centerPixel(off), ok));
}

// S11-04 상세는 좁은 열(설정 목록 · 도크 옆 약 1000px)에서도 열 안에 든다 — 가로 막대 없음, 카메라 줄 · [다른 지역으로] 가 잘리지 않음
TEST_F(RegionGroupTest, DetailFitsNarrowColumn) {
  auto p = page();
  p->resize(1000, 860);
  p->selectRegion("gate");
  QApplication::processEvents();
  auto* body = find<QWidget>(p.get(), QStringLiteral("S11-04"));
  auto* scroll = qobject_cast<QScrollArea*>(body->parentWidget()->parentWidget());
  ASSERT_NE(scroll, nullptr);
  ASSERT_TRUE(waitFor([&] { return body->width() <= scroll->viewport()->width(); }))
      << body->width() << " > " << scroll->viewport()->width();
  EXPECT_FALSE(scroll->horizontalScrollBar()->isVisible());
  auto* move = find<QPushButton>(p.get(), QStringLiteral("S11-04-move-0"));
  const QPoint right = move->mapTo(scroll->viewport(), QPoint(move->width(), 0));
  EXPECT_LE(right.x(), scroll->viewport()->width());
  // 긴 경로는 말줄임(…)으로 줄고 전체는 툴팁 — 말줄임 없이 잘리지 않는다
  regions_["main"]["name"] = "관제센터 A 캠퍼스 본관동 동쪽 별채 지상층";
  p->reload();
  auto* path = find<QLabel>(p.get(), QStringLiteral("S11-04-path"));
  ASSERT_TRUE(waitFor([&] { return path->toolTip() == QStringLiteral("관제센터 A 캠퍼스 본관동 동쪽 별채 지상층"); }));
  QApplication::processEvents();
  EXPECT_TRUE(path->text().endsWith(QChar(0x2026))) << path->text().toStdString();
  EXPECT_LE(path->fontMetrics().horizontalAdvance(path->text()), path->contentsRect().width());
  EXPECT_LE(path->mapTo(scroll->viewport(), QPoint(path->width(), 0)).x(), scroll->viewport()->width());
  // 줄어든 카메라 이름은 말줄임, 전체 이름은 툴팁
  for (QLabel* name : find<QWidget>(p.get(), QStringLiteral("S11-04-cams"))->findChildren<QLabel*>(QStringLiteral("S11-04-cam-name")))
    EXPECT_TRUE(name->text() == name->toolTip() || name->text().endsWith(QChar(0x2026)))
        << name->text().toStdString() << " / " << name->toolTip().toStdString();
}

// 저장 실패 중에도 편집 — 다른 변경은 보내지고 띠는 남는다. 같은 칸을 다시 바꾸면 실패한 변경은 새 변경으로 갈음.
TEST_F(RegionGroupTest, SaveFailureKeepsEditingAndSupersedes) {
  auto p = page();
  put_status_ = 500;
  p->renameRegion("gate", QStringLiteral("정문2"));
  ASSERT_TRUE(waitFor([&] { return p->saveFailed() && !p->busy(); }));
  // 다른 변경(POST 는 성공)
  p->selectRegion("annex");
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-01-add")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return regions_.size() == 5; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(p->failedCount(), 1);
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S11-failed"))->isVisible());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-failed-what"))->text(), QStringLiteral("정문 → 이름 정문2"));
  // 다른 실패가 하나 더 — "저장 안 됨 2건" · 띠는 마지막 것 + 외 1건
  p->renameRegion("annex", QStringLiteral("별관"));
  ASSERT_TRUE(waitFor([&] { return p->failedCount() == 2 && !p->busy(); }));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-status"))->text(), QStringLiteral("✕ 저장 안 됨 2건"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S11-failed-what"))->text(), QStringLiteral("별관동 → 이름 별관 외 1건"));
  // 정문 이름을 다시 바꾸면 앞의 실패(정문 → 정문2)는 갈음된다
  put_status_ = 200;
  p->renameRegion("gate", QStringLiteral("정문3"));
  ASSERT_TRUE(waitFor([&] { return regions_["gate"]["name"] == "정문3"; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_EQ(p->failedCount(), 1);
  // 다시 시도 → 남은 것(별관)
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S11-retry")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return regions_["annex"]["name"] == "별관"; }));
  ASSERT_TRUE(settled(p.get()));
  EXPECT_FALSE(p->saveFailed());
  EXPECT_EQ(regions_["gate"]["name"], "정문3");  // 갈음된 옛 변경은 다시 보내지 않았다
}

// 끌기 태그 — 끄는 행 "끄는 중"(흐리게) · 안에 놓을 행 "여기 놓기" + --acb 바탕 · 카드는 아랫줄 "· 끄는 중"
TEST_F(RegionGroupTest, DragTagsMarkSourceAndDropTarget) {
  auto p = page();
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  tree->expandAll();
  QTreeWidgetItem* annex = tree->findItem(QLatin1Char('r'), "annex");
  QTreeWidgetItem* bc1 = tree->findItem(QLatin1Char('c'), "bc1");
  const QModelIndex annex_i = tree->model()->index(tree->indexOfTopLevelItem(annex), 0);
  QApplication::processEvents();  // 펼친 뒤 행 배치가 끝나야 행 사각형이 맞다
  const QRect src = tree->visualItemRect(bc1);
  // 뷰포트는 바탕이 투명이라 열 바탕(pn)까지 보이게 페이지에서 뷰포트 자리를 찍는다(좌표는 뷰포트와 같다)
  auto shot = [&] { return p->grab(QRect(tree->viewport()->mapTo(p.get(), QPoint(0, 0)), tree->viewport()->size())).toImage(); };
  const QImage before = shot();
  // 끄는 행(startDrag 가 두는 것과 같다): 흐려지고 오른쪽에 --ac "끄는 중" 태그
  tree->setDragSource(bc1);
  // 놓을 자리는 dragMoveEvent 와 같은 길(hoverAt)로 — 처리기가 받아 주는 자리만 표시한다
  EXPECT_TRUE(tree->hoverAt({QLatin1Char('c'), "bc1"}, tree->visualItemRect(annex).center()));
  EXPECT_TRUE(tree->isDropTarget(annex_i));
  EXPECT_FALSE(tree->isDragSource(annex_i));
  QApplication::processEvents();
  const QImage img = shot();
  const QRect row = tree->visualItemRect(annex);
  const QColor bg = img.pixelColor(img.width() / 2, row.top() + 4);
  EXPECT_TRUE(near(bg, token("acb"))) << bg.name().toStdString();
  EXPECT_GT(countNear(img, row.adjusted(row.width() / 2, 0, 0, 0), token("ac")), 4) << "여기 놓기 태그";
  EXPECT_EQ(countBluish(before, src.adjusted(src.width() / 2, 0, 0, 0)), 0);
  EXPECT_GT(countBluish(img, src.adjusted(src.width() / 2, 0, 0, 0)), 4) << "끄는 중 태그";
  const QRect name_area = src.adjusted(0, 0, -src.width() / 2, 0);
  EXPECT_LT(maxLightness(img, name_area), maxLightness(before, name_area) - 30) << "끄는 행은 흐리게";
  // 놓을 수 없는 자리(자기 지역 101호)는 표시하지 않는다
  EXPECT_FALSE(tree->hoverAt({QLatin1Char('c'), "bc1"}, tree->visualItemRect(tree->findItem(QLatin1Char('r'), "r101")).center()));
  EXPECT_FALSE(tree->isDropTarget(annex_i));
  // 앞 · 뒤 자리는 줄만(안에 놓기 아님)
  tree->setDropHint(annex, DropTree::Where::Before);
  EXPECT_FALSE(tree->isDropTarget(annex_i));
  tree->clearDropHint();
  tree->setDragSource(nullptr);
  // 다시 그려도(서버 반영 뒤 트리를 다시 채움) 옛 표시가 남지 않는다
  tree->setDropHint(annex, DropTree::Where::On);
  regions_["annex"]["name"] = "별관2";  // 다시 받은 것이 트리에 그려졌는지 이름으로 안다
  p->reload();
  ASSERT_TRUE(waitFor([&] {
    QTreeWidgetItem* it = tree->findItem(QLatin1Char('r'), "annex");
    return it && it->text(0) == QStringLiteral("별관2");
  }));
  for (int i = 0; i < tree->topLevelItemCount(); ++i)
    EXPECT_FALSE(tree->isDropTarget(tree->model()->index(i, 0))) << i;
  tree->clearDropHint();
  EXPECT_EQ(DropTree::dragTag(), QStringLiteral("끄는 중"));
  EXPECT_EQ(DropTree::dropTag(), QStringLiteral("여기 놓기"));
}

// 미배치 카드의 제안 줄 — 좁은 열에서는 [제안대로] 를 다음 줄로 내려 칩 글자를 줄이지 않는다
TEST_F(RegionGroupTest, SuggestionWrapsInNarrowColumn) {
  regions_["outer"] = {{"id", "outer"}, {"parent_id", nullptr}, {"name", "외곽"}, {"sort", 2}};
  regions_["back"] = {{"id", "back"}, {"parent_id", "outer"}, {"name", "후문"}, {"sort", 0}};
  cams_["un1"]["suggested_region_id"] = "back";
  auto p = page();
  auto* un = find<DropTree>(p.get(), QStringLiteral("S11-03-list"));
  QTreeWidgetItem* card = un->findItem(QLatin1Char('c'), "un1");
  ASSERT_NE(card, nullptr);
  EXPECT_EQ(card->data(0, kSuggestRole).toString(), QStringLiteral("제안 · 외곽 › 후문"));
  auto buttonRect = [&] {
    const QModelIndex index = un->model()->index(un->indexOfTopLevelItem(card), 0);
    return RowDelegate::suggestButtonRect(un->visualItemRect(card), index);
  };
  un->setFixedWidth(170);
  ASSERT_TRUE(waitFor([&] { return un->viewport()->width() < 180 && buttonRect().isValid(); }));
  QApplication::processEvents();
  const QRect narrow = buttonRect();
  const QRect item = un->visualItemRect(card);
  EXPECT_TRUE(item.contains(narrow)) << "카드 높이가 넘긴 줄을 담는다";
  EXPECT_GT(narrow.top(), item.top() + 60);  // 칩 아래 줄
  // 버튼을 누르면 그대로 동작한다
  QTest::mouseClick(un->viewport(), Qt::LeftButton, {}, narrow.center());
  EXPECT_TRUE(waitFor([&] { return cams_["un1"]["region_id"] == "back"; }));
}

// 그룹 안의 그룹(1단계) — 서버 그룹 JSON 에 parent_id 가 있으면 가운데에 놓아 넣고, 2단계는 막는다
TEST_F(RegionGroupTest, NestedGroupsOneLevel) {
  groups_["g1"]["parent_id"] = nullptr;
  groups_["g2"]["parent_id"] = nullptr;
  groups_["g3"] = {{"id", "g3"}, {"name", "야간"}, {"sort", 2}, {"parent_id", nullptr}, {"members", json::array()}};
  auto p = page();
  ASSERT_TRUE(p->groupNestingSupported());
  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  // Group2 를 Group1 가운데에 → 하위 그룹
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g1"), QLatin1Char('g'), "g2");
  ASSERT_TRUE(waitFor([&] { return groups_["g2"]["parent_id"] == "g1"; }));
  ASSERT_TRUE(settled(p.get()));
  ASSERT_TRUE(waitFor([&] {
    QTreeWidgetItem* g2 = groups->findItem(QLatin1Char('g'), "g2");
    return g2 && g2->parent() && g2->parent()->data(0, kIdRole).toString() == QStringLiteral("g1");
  }));
  // 하위 그룹은 상위의 카메라보다 먼저
  EXPECT_EQ(groups->findItem(QLatin1Char('g'), "g1")->child(0)->data(0, kIdRole).toString(), QStringLiteral("g2"));
  // 2단계 금지: 야간을 하위 그룹(Group2) 안에 · 하위가 있는 Group1 을 야간 안에
  http_.clearRequests();
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g2"), QLatin1Char('g'), "g3");
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g3"), QLatin1Char('g'), "g1");
  EXPECT_FALSE(p->busy());
  EXPECT_EQ(writes(), 0);
  // 하위 그룹을 최상위 가장자리에 놓으면 다시 최상위로
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g3"), QLatin1Char('g'), "g2", DropTree::Where::Before);
  ASSERT_TRUE(waitFor([&] { return groups_["g2"]["parent_id"] == ""; }));
  ASSERT_TRUE(settled(p.get()));
  // 상위 그룹 삭제 = 하위 그룹을 최상위로 올린 뒤 DELETE
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g1"), QLatin1Char('g'), "g3");
  ASSERT_TRUE(waitFor([&] { return groups_["g3"]["parent_id"] == "g1"; }));
  ASSERT_TRUE(settled(p.get()));
  ASSERT_TRUE(waitFor([&] { return groups->findItem(QLatin1Char('g'), "g3") && groups->findItem(QLatin1Char('g'), "g3")->parent(); }));
  p->selectGroup("g1");
  http_.clearRequests();
  ui::kit::DangerConfirm* del = p->askDeleteGroup();
  ASSERT_NE(del, nullptr);
  del->nameEdit()->setText(QStringLiteral("Group1"));
  QTest::mouseClick(del->executeButton(), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return !groups_.count("g1"); }));
  EXPECT_EQ(groups_["g3"]["parent_id"], "");
  QStringList order;
  for (const auto& r : http_.requests())
    if (r.method != "GET") order << QString::fromLatin1(r.method) + QLatin1Char(' ') + r.path;
  EXPECT_EQ(order, (QStringList{"PUT /api/v1/groups/g3", "DELETE /api/v1/groups/g1"}));
}

// 서버가 그룹 parent_id 를 주지 않으면 가운데에 놓아도 넣지 않는다(순서만)
TEST_F(RegionGroupTest, GroupNestingNeedsServerField) {
  auto p = page();
  EXPECT_FALSE(p->groupNestingSupported());
  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  dropOn(groups, groups->findItem(QLatin1Char('g'), "g1"), QLatin1Char('g'), "g2");
  EXPECT_FALSE(p->busy());
  EXPECT_EQ(writes(), 0);
}

// 그룹 열에 카메라를 끄는 동안 — 캔버스처럼 구성원 맨 아래에 "＋ 이름 놓는 중" 자리표시 줄(점선 · --ac 글자), 그룹 머리 행은 그대로
TEST_F(RegionGroupTest, GroupDropShowsPlaceholderRow) {
  auto p = page();
  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  QTreeWidgetItem* g1 = groups->findItem(QLatin1Char('g'), "g1");
  ASSERT_EQ(g1->childCount(), 1);
  // 접어 둔 그룹 위로 끌어도 펼쳐 자리표시를 보이고, 끝나면 다시 접는다
  g1->setExpanded(false);
  ASSERT_TRUE(groups->hoverAt({QLatin1Char('c'), "un1"}, groups->visualItemRect(g1).center()));
  QTreeWidgetItem* ph = groups->placeholderItem();
  ASSERT_NE(ph, nullptr);
  EXPECT_EQ(ph->parent(), g1);
  EXPECT_EQ(g1->indexOfChild(ph), g1->childCount() - 1);  // 맨 아래
  EXPECT_EQ(ph->text(0), QStringLiteral("＋ 주차 XNO-8082R 놓는 중"));
  EXPECT_TRUE(g1->isExpanded());
  const QModelIndex g1_i = groups->model()->index(groups->indexOfTopLevelItem(g1), 0);
  EXPECT_FALSE(groups->isDropTarget(g1_i));  // 머리 행은 꾸미지 않는다
  QApplication::processEvents();
  const QImage img = groups->viewport()->grab().toImage();
  const QRect ph_row = groups->visualItemRect(ph), head = groups->visualItemRect(g1);
  EXPECT_GT(countNear(img, ph_row, token("ac")), 8) << "점선 · --ac 글자";
  EXPECT_FALSE(near(img.pixelColor(img.width() / 2, head.top() + 3), token("acb")));
  // 자리표시 줄 위로 옮겨도 같은 그룹 안
  EXPECT_TRUE(groups->hoverAt({QLatin1Char('c'), "un1"}, ph_row.center()));
  EXPECT_EQ(groups->placeholderItem()->parent(), g1);
  // 이미 든 카메라(ptz)는 자리표시 없음, 접어 둔 그룹은 다시 접힌다
  EXPECT_FALSE(groups->hoverAt({QLatin1Char('c'), "ptz"}, groups->visualItemRect(g1).center()));
  EXPECT_EQ(groups->placeholderItem(), nullptr);
  EXPECT_FALSE(g1->isExpanded());
  // 자리표시 줄 위에 놓아도 그 그룹에 넣는다
  ASSERT_TRUE(groups->hoverAt({QLatin1Char('c'), "un1"}, groups->visualItemRect(g1).center()));
  EXPECT_TRUE(groups->dropAt({QLatin1Char('c'), "un1"}, groups->visualItemRect(groups->placeholderItem()).center()));
  EXPECT_EQ(groups->placeholderItem(), nullptr);
  ASSERT_TRUE(waitFor([&] { return groups_["g1"]["members"] == json::array({"ptz", "un1"}); }));
}

// 끌기의 대안(WCAG 2.5.7) — 캔버스에 없는 바닥 버튼 대신 각 열의 맥락 메뉴
TEST_F(RegionGroupTest, ContextMenusReplaceFooterButtons) {
  auto p = page();
  EXPECT_EQ(p->findChild<QPushButton*>(QStringLiteral("S11-02-members")), nullptr);
  EXPECT_EQ(p->findChild<QPushButton*>(QStringLiteral("S11-02-delete")), nullptr);
  EXPECT_EQ(p->findChild<QPushButton*>(QStringLiteral("S11-03-assign")), nullptr);
  // 미배치 카드(오른쪽 단추) → 고른 지역에 배치(굵은 이름으로 확인 창)
  p->selectRegion("annex");
  auto* un = find<DropTree>(p.get(), QStringLiteral("S11-03-list"));
  emit un->customContextMenuRequested(un->visualItemRect(un->findItem(QLatin1Char('c'), "un1")).center());
  QMenu* menu = nullptr;
  ASSERT_TRUE(waitFor([&] { return (menu = p->findChild<QMenu*>(QStringLiteral("S11-menu"))) != nullptr && menu->isVisible(); }));
  QAction* assign = menuAction(menu, QStringLiteral("S11-menu-assign"));
  ASSERT_NE(assign, nullptr);
  EXPECT_EQ(assign->text(), QStringLiteral("별관동에 배치…\tCtrl+Enter"));
  assign->trigger();
  menu->close();
  QDialog* dlg = nullptr;
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-04-dialog"))) != nullptr; }));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-04-target-name"))->text(), QStringLiteral("별관동"));
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S11-04-dialog-ok")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return cams_["un1"]["region_id"] == "annex"; }));
  ASSERT_TRUE(settled(p.get()));
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  // 지역 트리의 카메라 행 → 다른 지역으로([바꾸기] 가 있는 창)
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  tree->expandAll();
  menu = p->contextMenu(tree, tree->findItem(QLatin1Char('c'), "bc1"));
  ASSERT_NE(menu, nullptr);
  menuAction(menu, QStringLiteral("S11-menu-move"))->trigger();
  delete menu;
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-04-dialog"))) != nullptr; }));
  EXPECT_NE(dlg->findChild<QPushButton*>(QStringLiteral("S11-04-target-change")), nullptr);
  dlg->reject();
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  // 그룹 → 카메라 배정 · 그룹 삭제, 카메라 행 → 그룹에서 빼기
  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  menu = p->contextMenu(groups, groups->findItem(QLatin1Char('g'), "g2"));
  ASSERT_NE(menu, nullptr);
  EXPECT_EQ(p->selectedGroup(), QStringLiteral("g2"));
  menuAction(menu, QStringLiteral("S11-menu-members"))->trigger();
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-02-dialog")) != nullptr; }));
  p->findChild<QDialog*>(QStringLiteral("S11-02-dialog"))->reject();
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-02-dialog")) == nullptr; }));
  menuAction(menu, QStringLiteral("S11-menu-delete-group"))->trigger();
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-02-delete-dialog")) != nullptr; }));
  p->findChild<QDialog*>(QStringLiteral("S11-02-delete-dialog"))->reject();
  delete menu;
  menu = p->contextMenu(groups, groups->findItem(QLatin1Char('c'), "ptz"));
  ASSERT_NE(menu, nullptr);
  menuAction(menu, QStringLiteral("S11-menu-remove"))->trigger();
  delete menu;
  ASSERT_TRUE(waitFor([&] { return groups_["g1"]["members"] == json::array(); }));
}

// 오류 — 이미 불러온 뒤 다시 불러오기가 실패하면 직전 값을 흐리게 두고 띠로 알린다(화면을 덮지 않는다)
TEST_F(RegionGroupTest, ReloadFailureKeepsPreviousValuesDimmed) {
  int cameras_status = 200;
  http_.route("GET", "/api/v1/cameras", [this, &cameras_status](const auto&) {
    if (cameras_status != 200) return Response::error(cameras_status, QStringLiteral("internal"), QStringLiteral("DB 잠김"));
    json a = json::array();
    for (const auto& [k, v] : cams_) a.push_back(v);
    return Response::json(200, a);
  });
  auto p = page();
  auto* state = find<ui::kit::ScreenState>(p.get(), QStringLiteral("S11-state"));
  ASSERT_EQ(state->state(), SState::Ready);
  cameras_status = 500;
  p->reload();
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Error; }));
  auto* body = find<QWidget>(p.get(), QStringLiteral("S11-body"));
  EXPECT_TRUE(body->isVisible());   // 덮지 않는다
  EXPECT_FALSE(body->isEnabled());  // 흐리게
  EXPECT_EQ(find<DropTree>(p.get(), QStringLiteral("S11-01-tree"))->topLevelItemCount(), 2);  // 직전 값
  QLabel* banner = nullptr;
  for (QLabel* l : state->findChildren<QLabel*>(QStringLiteral("stateBannerText")))
    if (l->isVisible()) banner = l;
  ASSERT_NE(banner, nullptr);
  EXPECT_TRUE(banner->text().contains(QStringLiteral("DB 잠김"))) << banner->text().toStdString();
  cameras_status = 200;
  QPushButton* retry = nullptr;
  for (QPushButton* b : state->findChildren<QPushButton*>(QStringLiteral("stateBannerRetry")))
    if (b->isVisible()) retry = b;
  ASSERT_NE(retry, nullptr);
  QTest::mouseClick(retry, Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready; }));
  EXPECT_TRUE(body->isEnabled());
}

// 저장 실패 띠 — 캔버스 flex-wrap 처럼 좁으면 줄을 넘겨 넘치지 않는다. 무엇 → 어디는 짧은 이름(전체 경로는 툴팁)
TEST_F(RegionGroupTest, FailBandWrapsInNarrowWindow) {
  regions_["outer"] = {{"id", "outer"}, {"parent_id", nullptr}, {"name", "외곽"}, {"sort", 2}};
  regions_["back"] = {{"id", "back"}, {"parent_id", "outer"}, {"name", "후문"}, {"sort", 0}};
  cams_["un1"]["suggested_region_id"] = "back";
  auto p = page();
  put_status_ = 500;
  p->acceptSuggestion("un1");
  ASSERT_TRUE(waitFor([&] { return p->saveFailed() && !p->busy(); }));
  auto* band = find<QWidget>(p.get(), QStringLiteral("S11-failed"));
  auto* what = find<QLabel>(p.get(), QStringLiteral("S11-failed-what"));
  EXPECT_EQ(what->text(), QStringLiteral("주차 XNO-8082R → 후문"));
  EXPECT_EQ(what->toolTip(), QStringLiteral("주차 XNO-8082R → 외곽 › 후문"));
  QApplication::processEvents();
  const int wide_h = band->height();
  p->resize(560, 860);
  // 페이지는 열 최소 폭보다 좁아지지 않는다 — 그 폭에서 띠가 줄을 넘긴다
  ASSERT_TRUE(waitFor([&] { return band->height() > wide_h; })) << band->height() << " / " << wide_h << " @ " << band->width();
  QApplication::processEvents();
  for (QWidget* w : band->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
    if (!w->isVisible()) continue;
    EXPECT_LE(w->geometry().right(), band->width()) << w->objectName().toStdString();
    EXPECT_LE(w->geometry().bottom(), band->height()) << w->objectName().toStdString();
  }
  // 버튼은 줄의 오른쪽 끝(flex-grow 빈칸 뒤)
  EXPECT_GT(find<QPushButton>(p.get(), QStringLiteral("S11-discard"))->geometry().right(), band->width() - 40);
}

// 키보드 대안 — 맥락 메뉴의 주요 동작은 키로도: Ctrl+Enter(고른 지역에 배치 · 다른 지역으로 · 카메라 배정) · Delete · Enter(제안대로)
TEST_F(RegionGroupTest, KeyboardAlternativesToDrag) {
  cams_["un2"]["suggested_region_id"] = "annex";
  auto p = page();
  p->selectRegion("gate");
  auto* un = find<DropTree>(p.get(), QStringLiteral("S11-03-list"));
  un->setCurrentItem(un->findItem(QLatin1Char('c'), "un1"));
  QTest::keyClick(un, Qt::Key_Return, Qt::ControlModifier);
  QDialog* dlg = nullptr;
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-04-dialog"))) != nullptr; }));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S11-04-target-name"))->text(), QStringLiteral("정문"));
  QTest::keyClick(dlg, Qt::Key_Escape);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  // 지역 트리의 카메라 행 Ctrl+Enter = 다른 지역으로
  auto* tree = find<DropTree>(p.get(), QStringLiteral("S11-01-tree"));
  tree->expandAll();
  tree->setCurrentItem(tree->findItem(QLatin1Char('c'), "ptz"));
  EXPECT_EQ(p->selectedRegion(), QStringLiteral("gate"));
  QTest::keyClick(tree, Qt::Key_Enter, Qt::ControlModifier);
  ASSERT_TRUE(waitFor([&] { return (dlg = p->findChild<QDialog*>(QStringLiteral("S11-04-dialog"))) != nullptr; }));
  EXPECT_NE(dlg->findChild<QPushButton*>(QStringLiteral("S11-04-target-change")), nullptr);
  dlg->reject();
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-04-dialog")) == nullptr; }));
  // 그룹: Ctrl+Enter = 카메라 배정, Delete = 그룹 삭제 확인
  auto* groups = find<DropTree>(p.get(), QStringLiteral("S11-02-tree"));
  groups->setCurrentItem(groups->findItem(QLatin1Char('g'), "g2"));
  QTest::keyClick(groups, Qt::Key_Return, Qt::ControlModifier);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-02-dialog")) != nullptr; }));
  p->findChild<QDialog*>(QStringLiteral("S11-02-dialog"))->reject();
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-02-dialog")) == nullptr; }));
  QTest::keyClick(groups, Qt::Key_Delete);
  ASSERT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S11-02-delete-dialog")) != nullptr; }));
  EXPECT_TRUE(p->findChild<QDialog*>(QStringLiteral("S11-02-delete-dialog"))->windowTitle().contains(QStringLiteral("Group2")) ||
              p->selectedGroup() == QStringLiteral("g2"));
  p->findChild<QDialog*>(QStringLiteral("S11-02-delete-dialog"))->reject();
  EXPECT_EQ(writes(), 0);
  // 미배치 Enter = 제안대로
  un->setCurrentItem(un->findItem(QLatin1Char('c'), "un2"));
  QTest::keyClick(un, Qt::Key_Return);
  EXPECT_TRUE(waitFor([&] { return cams_["un2"]["region_id"] == "annex"; }));
}
