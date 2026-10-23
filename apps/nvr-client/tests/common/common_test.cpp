// src/common 공용 타입 · 도구 시험
#include <cstdlib>

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QVariant>
#include <QWidget>
#include <gtest/gtest.h>

#include "common/clock.h"
#include "common/json_util.h"
#include "common/media_types.h"
#include "common/paths.h"
#include "common/resource_types.h"
#include "common/workspace.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using nlohmann::json;

TEST(JsonUtil, RoundTrip) {
  const json j = {{"version", 7}, {"tabs", json::array({{{"id", "t1"}, {"dwell_s", 15}}})}, {"ok", true}};
  auto back = parseJson(toBytes(j));
  ASSERT_TRUE(back.has_value());
  EXPECT_EQ(*back, j);
}

TEST(JsonUtil, InvalidIsNullopt) {
  EXPECT_FALSE(parseJson(QByteArray()).has_value());
  EXPECT_FALSE(parseJson("{\"a\":").has_value());
  EXPECT_FALSE(parseJson("not json").has_value());
}

TEST(JsonUtil, KoreanUtf8) {
  const QString name = QStringLiteral("정문 카메라 1");
  EXPECT_EQ(qs(ss(name)), name);
  EXPECT_EQ(ss(name), std::string("\xEC\xA0\x95\xEB\xAC\xB8 \xEC\xB9\xB4\xEB\xA9\x94\xEB\x9D\xBC 1"));

  const QByteArray bytes = toBytes(json{{"name", ss(name)}});
  EXPECT_EQ(bytes, QByteArray("{\"name\":\"") + name.toUtf8() + "\"}");
  auto back = parseJson(bytes);
  ASSERT_TRUE(back.has_value());
  EXPECT_EQ(qs((*back)["name"].get<std::string>()), name);
}

TEST(ResourceTypes, LevelBoundaries) {
  EXPECT_EQ(levelOf(-1), ResourceLevel::Normal);
  EXPECT_EQ(levelOf(0), ResourceLevel::Normal);
  EXPECT_EQ(levelOf(69.9), ResourceLevel::Normal);
  EXPECT_EQ(levelOf(70), ResourceLevel::Warn);
  EXPECT_EQ(levelOf(89.9), ResourceLevel::Warn);
  EXPECT_EQ(levelOf(90), ResourceLevel::Danger);
  EXPECT_EQ(levelOf(100), ResourceLevel::Danger);
}

TEST(ResourceTypes, Names) {
  EXPECT_EQ(resourceName(ResourceKind::Cpu), QStringLiteral("CPU"));
  EXPECT_EQ(resourceName(ResourceKind::Gpu), QStringLiteral("GPU"));
  EXPECT_EQ(resourceName(ResourceKind::Ram), QStringLiteral("RAM"));
  EXPECT_EQ(resourceName(ResourceKind::Disk), QStringLiteral("디스크"));
  EXPECT_EQ(resourceName(ResourceKind::Net), QStringLiteral("NET"));
}

TEST(Workspace, IdRoundTrip) {
  const std::pair<Workspace, const char*> all[] = {{Workspace::Live, "live"},
                                                   {Workspace::Playback, "playback"},
                                                   {Workspace::Events, "events"},
                                                   {Workspace::Settings, "settings"},
                                                   {Workspace::Diagnostics, "diagnostics"}};
  for (auto [w, id] : all) {
    EXPECT_EQ(workspaceId(w), QString::fromLatin1(id));
    EXPECT_EQ(workspaceFromId(workspaceId(w)), w);
    EXPECT_FALSE(workspaceName(w).isEmpty());
  }
  EXPECT_FALSE(workspaceFromId(QStringLiteral("unknown")).has_value());
  EXPECT_FALSE(workspaceFromId(QString()).has_value());
  EXPECT_EQ(workspaceName(Workspace::Events), QStringLiteral("이벤트 검색"));
}

TEST(Paths, AppDataDirFollowsEnv) {
  const QString dir = test::tempDataDir();
  EXPECT_EQ(QDir(appDataDir()), QDir(dir));

  // 없는 폴더를 가리키면 만들어 준다.
  const QString sub = dir + "/nested/data";
  qputenv("NVR_CLIENT_DATA_DIR", sub.toLocal8Bit());
  EXPECT_EQ(QDir(appDataDir()), QDir(sub));
  EXPECT_TRUE(QFileInfo(sub).isDir());

  test::tempDataDir();  // 다른 시험이 지울 폴더를 가리키지 않도록 되돌린다
}

TEST(MediaTypes, MetaTypesThroughQVariant) {
  StreamInfo info;
  info.stream_id = 3;
  info.camera = QStringLiteral("cam-1");
  info.codec = nvr::Codec::H265;
  info.width = 1920;
  info.height = 1080;
  info.extradata = QByteArray("\x00\x00\x00\x01\x40", 5);
  info.profile = QStringLiteral("main");
  const StreamInfo info2 = QVariant::fromValue(info).value<StreamInfo>();
  EXPECT_EQ(info2.stream_id, 3u);
  EXPECT_EQ(info2.camera, info.camera);
  EXPECT_EQ(info2.codec, nvr::Codec::H265);
  EXPECT_EQ(info2.width, 1920);
  EXPECT_EQ(info2.height, 1080);
  EXPECT_EQ(info2.extradata, info.extradata);
  EXPECT_EQ(info2.profile, info.profile);

  EncodedFrame f;
  f.stream_id = 3;
  f.ts_us = 123456;
  f.frame_flags = kFrameCatchUp;
  f.key = true;
  f.catch_up = true;
  f.data = std::make_shared<const std::vector<uint8_t>>(std::vector<uint8_t>{0, 0, 0, 1, 0x65});
  f.timing.server_rx_us = 10;
  f.timing.server_tx_us = 20;
  const EncodedFrame f2 = QVariant::fromValue(f).value<EncodedFrame>();
  EXPECT_EQ(f2.ts_us, 123456);
  EXPECT_EQ(f2.frame_flags, kFrameCatchUp);
  EXPECT_TRUE(f2.key && f2.catch_up);
  EXPECT_EQ(f2.data, f.data);  // 같은 버퍼를 공유한다(복사 없음)
  EXPECT_EQ(f2.timing.server_tx_us - f2.timing.server_rx_us, 10);

  ResourceSnapshot snap;
  snap.scope = ResourceScope::Server;
  snap.metrics.append(ResourceMetric{ResourceKind::Disk, 91.5, QStringLiteral("D: 91%"), {{"D:", "1.8/2.0 TB"}}});
  const ResourceSnapshot snap2 = QVariant::fromValue(snap).value<ResourceSnapshot>();
  EXPECT_EQ(snap2.scope, ResourceScope::Server);
  ASSERT_EQ(snap2.metrics.size(), 1);
  EXPECT_EQ(snap2.metrics[0].kind, ResourceKind::Disk);
  EXPECT_DOUBLE_EQ(snap2.metrics[0].percent, 91.5);
  EXPECT_EQ(snap2.metrics[0].items.value(0).second, QStringLiteral("1.8/2.0 TB"));

  // 시험 main 이 registerMetaTypes 를 불렀으므로 이름으로도 찾는다(queued 연결 · 문자열 연결용).
  EXPECT_TRUE(QMetaType::fromName("nvr::client::StreamInfo").isValid());
  EXPECT_TRUE(QMetaType::fromName("nvr::client::EncodedFrame").isValid());
  EXPECT_TRUE(QMetaType::fromName("nvr::client::ResourceSnapshot").isValid());
}

TEST(Clock, MonoAndWall) {
  const int64_t a = monoUs();
  const int64_t b = monoUs();
  EXPECT_LE(a, b);
  const int64_t wall_ms = wallUs() / 1000;
  EXPECT_LT(std::abs(wall_ms - QDateTime::currentMSecsSinceEpoch()), 2000);
}

TEST(QtApp, OffscreenApplication) {
  ASSERT_NE(qobject_cast<QApplication*>(QCoreApplication::instance()), nullptr);
  EXPECT_EQ(QGuiApplication::platformName(), QStringLiteral("offscreen"));

  QWidget w;
  w.resize(100, 80);
  w.show();
  EXPECT_TRUE(test::waitFor([&] { return w.isVisible(); }));
  EXPECT_FALSE(test::waitFor([] { return false; }, 50));
}
