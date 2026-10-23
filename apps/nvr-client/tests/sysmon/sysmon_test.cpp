// src/sysmon 시험 — 실제 PDH 표본 · 스레드 정리 · health JSON 변환 · 정규화
#include <cstdio>
#include <limits>
#include <memory>

#include <QPointer>
#include <QSignalSpy>
#include <QStringList>
#include <QTest>
#include <QThread>
#include <gtest/gtest.h>

#include "sysmon/local_resource_sampler.h"
#include "sysmon/resource_format.h"
#include "sysmon/server_health.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using namespace nvr::client::sysmon;
using nlohmann::json;

namespace {

const ResourceMetric* find(const ResourceSnapshot& s, ResourceKind kind) {
  for (const auto& m : s.metrics)
    if (m.kind == kind) return &m;
  return nullptr;
}

// 다섯 항목이 모두 있고 각 percent 가 0~100 또는 측정 불가(-1)
void expectWellFormed(const ResourceSnapshot& s) {
  ASSERT_EQ(s.metrics.size(), 5);
  for (auto k : {ResourceKind::Cpu, ResourceKind::Gpu, ResourceKind::Ram, ResourceKind::Disk, ResourceKind::Net}) {
    const ResourceMetric* m = find(s, k);
    ASSERT_NE(m, nullptr) << resourceName(k).toStdString();
    EXPECT_TRUE(m->percent == -1 || (m->percent >= 0 && m->percent <= 100)) << m->percent;
    EXPECT_FALSE(m->detail.isEmpty());
    if (m->percent < 0) EXPECT_EQ(m->detail, QStringLiteral("측정 불가"));
  }
}

QPointer<QThread> samplerThread(LocalResourceSampler& s) { return s.findChild<QThread*>(); }

// 표본 스레드는 제품에서 LowPriority 로 돈다. 보통 우선순위 프로세스가 코어를 모두 쓰는 검사 PC 에서는 그 스레드가
// 몇 분씩 돌지 못해 상한을 늘려도 표본이 오지 않는다(실측: 부하 10개에서 "updated 0회", 234초).
// 표본을 기다리는 시험에서만 보통 우선순위로 올린다 — 측정 내용과 판정은 같다.
void startNormalPriority(LocalResourceSampler& s, int interval_ms) {
  s.start(interval_ms);
  if (QPointer<QThread> t = samplerThread(s)) t->setPriority(QThread::NormalPriority);
}
constexpr int kSampleWaitMs = 30000;

}  // namespace

TEST(SysmonFormat, ClampPercent) {
  EXPECT_EQ(clampPercent(150), 100);
  EXPECT_EQ(clampPercent(100.0001), 100);
  EXPECT_EQ(clampPercent(-5), 0);
  EXPECT_EQ(clampPercent(-0.1), 0);
  EXPECT_EQ(clampPercent(42.5), 42.5);
  EXPECT_EQ(clampPercent(0), 0);
  EXPECT_EQ(clampPercent(std::numeric_limits<double>::quiet_NaN()), -1);
  EXPECT_EQ(clampPercent(std::numeric_limits<double>::infinity()), -1);
}

TEST(SysmonFormat, Units) {
  EXPECT_EQ(formatBytes(8.0 * 1024 * 1024 * 1024), QStringLiteral("8.0 GB"));
  EXPECT_EQ(formatRate(512), QStringLiteral("512 B/s"));
  EXPECT_EQ(formatRate(1536), QStringLiteral("1.5 KB/s"));
  EXPECT_EQ(formatRate(3.0 * 1024 * 1024), QStringLiteral("3.0 MB/s"));
  EXPECT_EQ(formatMbps(12.34e6), QStringLiteral("12.3 Mbps"));
  EXPECT_EQ(formatPercent(23.4), QStringLiteral("23%"));
  EXPECT_EQ(formatPercent(-1), QStringLiteral("측정 불가"));
}

// 실제 PDH · GlobalMemoryStatusEx 로 2~3초 표본을 받는다.
TEST(LocalResourceSampler, RealSamples) {
  LocalResourceSampler sampler;
  QSignalSpy spy(&sampler, &LocalResourceSampler::updated);
  EXPECT_TRUE(sampler.snapshot().metrics.isEmpty());
  startNormalPriority(sampler, 500);
  ASSERT_TRUE(test::waitFor([&] { return spy.count() >= 3; }, kSampleWaitMs)) << "updated " << spy.count() << "회";

  const auto s = spy.last().at(0).value<ResourceSnapshot>();
  EXPECT_EQ(s.scope, ResourceScope::ThisPc);
  EXPECT_GT(s.taken_us, 0);
  expectWellFormed(s);

  const ResourceMetric* cpu = find(s, ResourceKind::Cpu);
  const ResourceMetric* ram = find(s, ResourceKind::Ram);
  ASSERT_TRUE(cpu && ram);
  EXPECT_GE(cpu->percent, 0);
  EXPECT_LE(cpu->percent, 100);
  EXPECT_GT(ram->percent, 0);
  EXPECT_LE(ram->percent, 100);
  ASSERT_GE(ram->items.size(), 2);
  EXPECT_EQ(ram->items[0].first, QStringLiteral("사용"));
  EXPECT_EQ(ram->items[1].first, QStringLiteral("전체"));
  EXPECT_TRUE(ram->items[1].second.endsWith(QStringLiteral(" GB")));

  // snapshot() 은 마지막 updated 와 같다
  EXPECT_EQ(sampler.snapshot().taken_us, s.taken_us);
  EXPECT_EQ(sampler.snapshot().metrics.size(), 5);

  for (const auto& m : s.metrics) {
    QStringList rows;
    for (const auto& [k, v] : m.items) rows << k + QStringLiteral("=") + v;
    std::printf("[sysmon] %s %.1f%% | %s | %s\n", qUtf8Printable(resourceName(m.kind)), m.percent,
                qUtf8Printable(m.detail), qUtf8Printable(rows.join(QStringLiteral(", "))));
  }
}

// 표본은 GUI 스레드가 아닌 곳에서 모은다.
TEST(LocalResourceSampler, SamplesOffGuiThread) {
  LocalResourceSampler sampler;
  sampler.start(200);
  QPointer<QThread> t = samplerThread(sampler);
  ASSERT_TRUE(t);
  EXPECT_NE(t.data(), QThread::currentThread());
  EXPECT_TRUE(test::waitFor([&] { return t->isRunning(); }, 2000));
  EXPECT_TRUE(sampler.isRunning());
}

TEST(LocalResourceSampler, StartStopRepeated) {
  LocalResourceSampler sampler;
  QSignalSpy spy(&sampler, &LocalResourceSampler::updated);
  for (int i = 0; i < 5; ++i) {
    startNormalPriority(sampler, 100);
    EXPECT_TRUE(sampler.isRunning());
    QPointer<QThread> t = samplerThread(sampler);
    ASSERT_TRUE(t);
    if (i % 2 == 0) {
      // 표본을 받은 뒤 멈춤
      const auto before = spy.count();
      ASSERT_TRUE(test::waitFor([&] { return spy.count() > before; }, kSampleWaitMs));
    }
    sampler.stop();
    EXPECT_FALSE(sampler.isRunning());
    EXPECT_TRUE(t.isNull());  // stop 은 스레드를 끝까지 기다렸다 지운다
  }
  // stop 뒤로는 updated 가 오지 않는다(이미 큐에 있던 것도 버린다)
  const auto stopped_at = spy.count();
  QTest::qWait(400);
  EXPECT_EQ(spy.count(), stopped_at);

  // 돌고 있을 때 start 를 다시 부르면 스레드를 바꿔 새 주기로 돈다
  sampler.start(1000);
  QPointer<QThread> first = samplerThread(sampler);
  startNormalPriority(sampler, 100);
  EXPECT_TRUE(first.isNull());
  EXPECT_EQ(sampler.findChildren<QThread*>().size(), 1);
  EXPECT_TRUE(test::waitFor([&] { return spy.count() > stopped_at; }, kSampleWaitMs));
  sampler.stop();
  sampler.stop();  // 두 번 불러도 된다
}

TEST(LocalResourceSampler, DestructorJoinsThread) {
  auto sampler = std::make_unique<LocalResourceSampler>();
  sampler->start(100);
  QPointer<QThread> t = samplerThread(*sampler);
  ASSERT_TRUE(t);
  ASSERT_TRUE(test::waitFor([&] { return t->isRunning(); }, 2000));
  sampler.reset();  // stop 없이 소멸 — 스레드가 실행 중인 채 지워지면 QThread 가 프로세스를 죽인다
  EXPECT_TRUE(t.isNull());
  QTest::qWait(300);  // 늦게 큐에 올라온 표본이 지워진 객체로 가지 않는다
}

// apps/nvr-server/src/app/server.cpp 의 현재 응답(리소스 키 없음) — 모두 측정 불가로 견딘다.
TEST(FromHealthJson, CurrentServerShape) {
  const json h = {{"kcrypto_state", "approved"}, {"cameras", 4}, {"recording", 2}, {"role", "active"}, {"epoch", 3}};
  const auto s = fromHealthJson(h);
  EXPECT_EQ(s.scope, ResourceScope::Server);
  expectWellFormed(s);
  for (const auto& m : s.metrics) EXPECT_EQ(m.percent, -1) << resourceName(m.kind).toStdString();
}

TEST(FromHealthJson, Full) {
  const double GiB = 1024.0 * 1024 * 1024;
  const json h = {
      {"cpu", 37.6},
      {"memory", {{"used_bytes", 6 * GiB}, {"total_bytes", 16 * GiB}}},
      {"volumes",
       json::array({{{"path", "D:/vol0"}, {"total_bytes", 1000 * GiB}, {"free_bytes", 400 * GiB}},
                    {{"path", "E:/vol1"}, {"percent", 91.5}},
                    {{"id", "v3"}, {"used_pct", 10}}})},
      {"net", {{"rx_bps", 80e6}, {"tx_bps", 20e6}, {"bandwidth_bps", 1e9}}},
      {"gpu", {{"percent", 250}}},
      {"role", "active"},
      {"unknown_future_key", {{"x", 1}}}};
  const auto s = fromHealthJson(h);
  expectWellFormed(s);
  EXPECT_DOUBLE_EQ(find(s, ResourceKind::Cpu)->percent, 37.6);
  EXPECT_EQ(find(s, ResourceKind::Gpu)->percent, 100);  // 잘림

  const ResourceMetric* ram = find(s, ResourceKind::Ram);
  EXPECT_DOUBLE_EQ(ram->percent, 37.5);
  ASSERT_EQ(ram->items.size(), 2);
  EXPECT_EQ(ram->items[0].second, QStringLiteral("6.0 GB"));
  EXPECT_EQ(ram->items[1].second, QStringLiteral("16.0 GB"));

  const ResourceMetric* disk = find(s, ResourceKind::Disk);
  EXPECT_DOUBLE_EQ(disk->percent, 91.5);  // 가장 찬 볼륨
  ASSERT_EQ(disk->items.size(), 3);
  EXPECT_EQ(disk->items[0].first, QStringLiteral("D:/vol0"));
  EXPECT_TRUE(disk->items[0].second.startsWith(QStringLiteral("60%"))) << disk->items[0].second.toStdString();
  EXPECT_EQ(disk->items[1].first, QStringLiteral("E:/vol1"));
  EXPECT_EQ(disk->items[2].first, QStringLiteral("v3"));
  EXPECT_TRUE(disk->detail.contains(QStringLiteral("E:/vol1")));

  const ResourceMetric* net = find(s, ResourceKind::Net);
  EXPECT_DOUBLE_EQ(net->percent, 10);
  EXPECT_EQ(net->detail, QStringLiteral("수신 80.0 Mbps · 송신 20.0 Mbps"));
}

TEST(FromHealthJson, MissingKeys) {
  const auto s = fromHealthJson(json{{"cpu", 12}});
  expectWellFormed(s);
  EXPECT_EQ(find(s, ResourceKind::Cpu)->percent, 12);
  EXPECT_EQ(find(s, ResourceKind::Ram)->percent, -1);
  EXPECT_EQ(find(s, ResourceKind::Disk)->percent, -1);
  EXPECT_EQ(find(s, ResourceKind::Net)->percent, -1);
  EXPECT_EQ(find(s, ResourceKind::Gpu)->percent, -1);

  // 대체 키 · 일부만 있는 값
  const auto t = fromHealthJson(json{{"ram", {{"percent", 55}}},
                                     {"network", 5},
                                     {"memory_extra", 1},
                                     {"volumes", json::array({{{"path", "D:/v"}, {"total_bytes", 0}}})}});
  EXPECT_EQ(find(t, ResourceKind::Ram)->percent, 55);
  EXPECT_TRUE(find(t, ResourceKind::Ram)->items.isEmpty());
  EXPECT_EQ(find(t, ResourceKind::Net)->percent, 5);
  EXPECT_EQ(find(t, ResourceKind::Disk)->percent, -1);  // 전체 0 이면 계산하지 않는다
  EXPECT_TRUE(find(t, ResourceKind::Disk)->items.isEmpty());

  for (const json& odd : {json(), json::array(), json(42), json("health"), json::object()}) {
    const auto u = fromHealthJson(odd);
    EXPECT_EQ(u.scope, ResourceScope::Server);
    expectWellFormed(u);
    for (const auto& m : u.metrics) EXPECT_EQ(m.percent, -1);
  }
}

TEST(FromHealthJson, WrongTypes) {
  const json h = {{"cpu", "37"},
                  {"gpu", json::array({1, 2})},
                  {"memory", {{"used_bytes", "1"}, {"total_bytes", true}}},
                  {"volumes", {{"path", "D:/"}}},
                  {"net", {{"percent", nullptr}, {"rx_bps", "x"}}}};
  const auto s = fromHealthJson(h);
  expectWellFormed(s);
  for (const auto& m : s.metrics) EXPECT_EQ(m.percent, -1) << resourceName(m.kind).toStdString();

  // 배열 안의 이상한 원소는 건너뛰고 나머지는 읽는다
  const auto t = fromHealthJson(json{
      {"volumes", json::array({nullptr, 7, "D:/", {{"path", 5}, {"percent", 30}}, {{"path", "E:/"}, {"percent", "9"}}})},
      {"cpu", -20}});
  const ResourceMetric* disk = find(t, ResourceKind::Disk);
  EXPECT_EQ(disk->percent, 30);
  ASSERT_EQ(disk->items.size(), 1);
  EXPECT_EQ(disk->items[0].first, QStringLiteral("볼륨 4"));  // 이름이 문자열이 아니면 순번
  EXPECT_EQ(find(t, ResourceKind::Cpu)->percent, 0);          // <0 은 0 으로
}
