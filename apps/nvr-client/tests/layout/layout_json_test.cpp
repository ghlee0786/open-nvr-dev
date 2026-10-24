// src/layout 시험 — R11 JSON 왕복 · 모르는 키 보존 · 정규화 · 드래그 앤 드롭 MIME
#include <memory>
#include <set>

#include <QMimeData>
#include <gtest/gtest.h>

#include "common/json_util.h"
#include "layout/layout.h"
#include "layout/mime.h"

using namespace nvr::client;
using namespace nvr::client::layout;
using nlohmann::json;

namespace {

// PRD R11 예시("…" 자리는 실제 값으로)
json r11Example() {
  return json::parse(R"({
    "version": 7,
    "live": {
      "active_tab": "t1",
      "rotation": {"enabled": false, "pause_on_event": true},
      "tabs": [{
        "id": "t1", "name": "정문 감시", "dwell_s": 15, "in_rotation": true,
        "grid": {"rows": 4, "cols": 4,
                 "cells": [{"r":0,"c":0,"rs":2,"cs":2,"camera":"6f1c2a9e-0000-4000-8000-000000000001","stream":"auto"},
                           {"r":0,"c":2,"rs":1,"cs":1,"camera":null}]}
      }]
    },
    "playback": {"grid": {"rows":2,"cols":2,"cells":[]}, "scale": "24h", "snapshot_panel": true},
    "windows": [{"id":"w2","kind":"tab","tab":"t3",
                 "screen":{"serial":"5CD1234","name":"DELL U2723QE","index":1,"geometry":[1920,0,2560,1440]},
                 "fullscreen": true}],
    "tree": {"mode": "region", "expanded": ["r-1"]},
    "shortcuts": {"grid.layout.4x4": "Ctrl+4"}
  })");
}

}  // namespace

TEST(LayoutJson, R11ExampleRoundTrip) {
  const json in = r11Example();
  const Layout l = fromJson(in);
  EXPECT_EQ(l.version, 7);
  EXPECT_EQ(l.active_tab, "t1");
  EXPECT_FALSE(l.rotation_enabled);
  EXPECT_TRUE(l.pause_on_event);
  ASSERT_EQ(l.tabs.size(), 1u);
  const Tab& t = l.tabs[0];
  EXPECT_EQ(t.id, "t1");
  EXPECT_EQ(t.name, "정문 감시");
  EXPECT_EQ(t.dwell_s, 15);
  EXPECT_TRUE(t.in_rotation);
  EXPECT_EQ(t.grid.rows, 4);
  EXPECT_EQ(t.grid.cols, 4);
  // 2×2 큰 칸 1 + 나머지 12 자리는 1×1 로 채워진다
  ASSERT_EQ(t.grid.cells.size(), 13u);
  EXPECT_EQ(t.grid.cells[0], (Cell{0, 0, 2, 2, "6f1c2a9e-0000-4000-8000-000000000001", "auto"}));
  EXPECT_EQ(t.grid.cells[1], (Cell{0, 2, 1, 1, std::nullopt, "auto"}));
  EXPECT_EQ(l.shortcuts.at("grid.layout.4x4"), "Ctrl+4");

  const json out = toJson(l);
  EXPECT_EQ(out["version"], 7);
  EXPECT_EQ(out["live"]["active_tab"], "t1");
  EXPECT_EQ(out["live"]["rotation"], in["live"]["rotation"]);
  EXPECT_EQ(out["live"]["tabs"][0]["grid"]["cells"][0], in["live"]["tabs"][0]["grid"]["cells"][0]);
  EXPECT_EQ(out["live"]["tabs"][0]["grid"]["cells"][1]["camera"], nullptr);
  EXPECT_EQ(out["live"]["tabs"][0]["name"], "정문 감시");
  for (const char* key : {"playback", "windows", "tree", "shortcuts"}) EXPECT_EQ(out[key], in[key]) << key;
  // 한 번 더 돌려도 같다
  EXPECT_EQ(fromJson(out), l);
  EXPECT_EQ(toJson(fromJson(out)), out);
  // 바이트로 저장했다 읽어도 같다(한글 이름 UTF-8)
  auto back = parseJson(toBytes(out));
  ASSERT_TRUE(back.has_value());
  EXPECT_EQ(fromJson(*back), l);
}

TEST(LayoutJson, UnknownKeysPreserved) {
  json in = r11Example();
  in["future_top"] = {{"a", 1}};
  in["live"]["future_live"] = "x";
  in["live"]["tabs"][0]["color"] = "#ff0000";
  in["live"]["tabs"][0]["grid"]["gap"] = 2;
  const json out = toJson(fromJson(in));
  EXPECT_EQ(out["future_top"], in["future_top"]);
  EXPECT_EQ(out["live"]["future_live"], "x");
  EXPECT_EQ(out["live"]["tabs"][0]["color"], "#ff0000");
  EXPECT_EQ(out["live"]["tabs"][0]["grid"]["gap"], 2);
  EXPECT_EQ(out["live"]["tabs"][0]["grid"]["rows"], 4);
}

TEST(LayoutJson, MissingKeysGetDefaults) {
  for (const json& in : {json::object(), json::array(), json("text"), json(nullptr), json{{"version", 3}}}) {
    const Layout l = fromJson(in);
    EXPECT_TRUE(l.tabs.empty());
    EXPECT_EQ(l.active_tab, "");
    EXPECT_FALSE(l.rotation_enabled);
    EXPECT_TRUE(l.pause_on_event);
    EXPECT_EQ(l.playback, json::object());
    EXPECT_EQ(l.windows, json::array());
    EXPECT_EQ(l.tree, json::object());
    EXPECT_TRUE(l.shortcuts.empty());
  }
  EXPECT_EQ(fromJson(json{{"version", 3}}).version, 3);
  // 서버의 빈 레이아웃
  const json out = toJson(fromJson(json{{"version", 0}}));
  EXPECT_EQ(out["live"]["tabs"], json::array());
  EXPECT_EQ(out["version"], 0);

  const Layout one = fromJson(json::parse(R"({"live":{"tabs":[{"id":"t9"}]}})"));
  ASSERT_EQ(one.tabs.size(), 1u);
  EXPECT_EQ(one.active_tab, "t9");  // 없으면 첫 탭
  EXPECT_EQ(one.tabs[0].dwell_s, 15);
  EXPECT_TRUE(one.tabs[0].in_rotation);
  EXPECT_EQ(one.tabs[0].grid.rows, 1);
  EXPECT_EQ(one.tabs[0].grid.cols, 1);
  ASSERT_EQ(one.tabs[0].grid.cells.size(), 1u);
  EXPECT_EQ(one.tabs[0].grid.cells[0], Cell{});
}

TEST(LayoutJson, InvalidValuesNormalized) {
  const json in = json::parse(R"({
    "version": "seven",
    "live": {"active_tab": "nope", "rotation": {"enabled": "yes"},
      "tabs": [
        {"id": "t1", "dwell_s": -5, "grid": {"rows": -3, "cols": 40, "cells": [
          {"r": 0, "c": 0, "rs": 1, "cs": 99, "camera": "a"},
          {"r": 0, "c": 3, "camera": "overlap"},
          {"r": 5, "c": 0, "camera": "out-of-range"},
          {"r": -1, "c": 0, "camera": "negative"},
          {"c": 1, "camera": "no-row"},
          {"r": 0, "c": 20, "rs": -2, "cs": 0, "camera": ""}
        ]}},
        {"id": "t1", "name": "같은 id"},
        {"name": "id 없음"},
        "not a tab"
      ]},
    "playback": [1, 2],
    "windows": {"id": "w"},
    "tree": "x",
    "shortcuts": {"a": "Ctrl+A", "b": 3}
  })");
  const Layout l = fromJson(in);
  EXPECT_EQ(l.version, 0);
  ASSERT_EQ(l.tabs.size(), 3u);
  const Tab& t = l.tabs[0];
  EXPECT_EQ(t.dwell_s, 15);
  EXPECT_EQ(t.grid.rows, 1);
  EXPECT_EQ(t.grid.cols, 16);  // 상한 16
  // 첫 칸이 한 줄을 다 차지하고(cs 99 → 16) 나머지는 겹치거나 범위 밖이라 버려진다
  ASSERT_EQ(t.grid.cells.size(), 1u);
  EXPECT_EQ(t.grid.cells[0], (Cell{0, 0, 1, 16, "a", "auto"}));
  // id 는 모두 다르고 "t" 로 시작
  std::set<std::string> ids;
  for (const Tab& tab : l.tabs) {
    EXPECT_EQ(tab.id.rfind('t', 0), 0u) << tab.id;
    EXPECT_GT(tab.id.size(), 1u);
    ids.insert(tab.id);
  }
  EXPECT_EQ(ids.size(), 3u);
  EXPECT_EQ(l.tabs[0].id, "t1");
  EXPECT_EQ(l.active_tab, "t1");  // 없는 탭 → 첫 탭
  EXPECT_FALSE(l.rotation_enabled);
  EXPECT_EQ(l.playback, json::object());
  EXPECT_EQ(l.windows, json::array());
  EXPECT_EQ(l.tree, json::object());
  EXPECT_EQ(l.shortcuts, (std::map<std::string, std::string>{{"a", "Ctrl+A"}}));
}

TEST(LayoutJson, NewTabIdIsShortAndUnique) {
  std::vector<Tab> tabs;
  for (int i = 0; i < 200; ++i) {
    Tab t;
    t.id = newTabId(tabs);
    ASSERT_EQ(t.id[0], 't');
    ASSERT_LE(t.id.size(), 9u);
    for (const Tab& o : tabs) ASSERT_NE(o.id, t.id);
    tabs.push_back(t);
  }
}

TEST(LayoutMime, CameraRoundTrip) {
  std::unique_ptr<QMimeData> m(makeCameraMime({"cam-1", "카메라-2"}));
  EXPECT_TRUE(m->hasFormat("application/x-nvr-camera"));
  EXPECT_EQ(parseJson(m->data("application/x-nvr-camera")), (json{{"cameras", {"cam-1", "카메라-2"}}}));
  auto back = parseCameraMime(m.get());
  ASSERT_TRUE(back.has_value());
  EXPECT_EQ(*back, (QStringList{"cam-1", "카메라-2"}));
  // 다른 형식으로는 읽히지 않는다
  EXPECT_FALSE(parseTileMime(m.get()).has_value());
  EXPECT_FALSE(parseTabMime(m.get()).has_value());
}

TEST(LayoutMime, TileRoundTrip) {
  TileMime t;
  t.tab = "t1";
  t.r = 2;
  t.c = 3;
  t.camera = "cam-9";
  t.window = "w2";
  std::unique_ptr<QMimeData> m(makeTileMime(t));
  EXPECT_EQ(parseJson(m->data("application/x-nvr-tile")),
            (json{{"tab", "t1"}, {"r", 2}, {"c", 3}, {"camera", "cam-9"}, {"window", "w2"}}));
  EXPECT_EQ(parseTileMime(m.get()), t);

  TileMime empty;
  empty.tab = "t2";
  std::unique_ptr<QMimeData> m2(makeTileMime(empty));
  EXPECT_EQ(parseJson(m2->data("application/x-nvr-tile"))->at("camera"), nullptr);
  EXPECT_EQ(parseTileMime(m2.get()), empty);
  EXPECT_EQ(parseTileMime(m2.get())->window, "main");
}

TEST(LayoutMime, TabRoundTrip) {
  std::unique_ptr<QMimeData> m(makeTabMime("t7"));
  EXPECT_EQ(parseJson(m->data("application/x-nvr-tab")), (json{{"tab", "t7"}}));
  EXPECT_EQ(parseTabMime(m.get()), QString("t7"));
}

TEST(LayoutMime, RejectsBadData) {
  auto with = [](const char* type, const QByteArray& body) {
    auto m = std::make_unique<QMimeData>();
    m->setData(type, body);
    return m;
  };
  EXPECT_FALSE(parseCameraMime(nullptr).has_value());
  EXPECT_FALSE(parseTileMime(nullptr).has_value());
  EXPECT_FALSE(parseTabMime(nullptr).has_value());
  QMimeData plain;
  plain.setText(R"({"cameras":["a"]})");
  EXPECT_FALSE(parseCameraMime(&plain).has_value());

  for (const char* body : {"", "not json", "[]", R"({"cameras":[]})", R"({"cameras":"a"})", R"({"cameras":["a",1]})",
                           R"({"cameras":[""]})", R"({"camera":["a"]})"})
    EXPECT_FALSE(parseCameraMime(with(kCameraMimeType, body).get()).has_value()) << body;

  for (const char* body : {"{", R"({"r":0,"c":0})", R"({"tab":"","r":0,"c":0})", R"({"tab":"t1","r":-1,"c":0})",
                           R"({"tab":"t1","r":0,"c":16})", R"({"tab":"t1","r":"0","c":0})", R"({"tab":"t1","r":0.5,"c":0})",
                           R"({"tab":"t1","r":0,"c":0,"camera":5})", R"({"tab":"t1","r":0,"c":0,"camera":""})",
                           R"({"tab":"t1","r":0,"c":0,"window":""})", R"({"tab":1,"r":0,"c":0})"})
    EXPECT_FALSE(parseTileMime(with(kTileMimeType, body).get()).has_value()) << body;

  for (const char* body : {"", R"({"tab":""})", R"({"tab":3})", R"(["t1"])", R"({"tabs":"t1"})"})
    EXPECT_FALSE(parseTabMime(with(kTabMimeType, body).get()).has_value()) << body;
}
