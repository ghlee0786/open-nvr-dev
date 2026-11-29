// 카메라 추가 마법사 로직 시험 — 검색 결과 해석 · 등록 여부 · 비고 · IP 범위 · 조사 단계 · 인증 실패 · 프로파일 · 권고 ·
// 기능 요약 · 등록 본문.
#include <gtest/gtest.h>

#include "screens/discovery/discovery_logic.h"

using namespace nvr::client::screens::discovery;
using nlohmann::json;

namespace {

json okSteps() {
  json s = json::array();
  for (int i = 0; i < kStepCount; ++i) s.push_back({{"step", i + 1}, {"status", i == 5 ? "skipped" : "ok"}});
  return s;
}

json probeOk() {
  return {{"vendor", "Hanbit Optics"},
          {"model", "HB-N2310"},
          {"firmware", "V2.3"},
          {"serial", "HB1"},
          {"mac", "00:1f:54:10:00:01"},
          {"onvif_profiles", {"S", "T"}},
          {"services", {{"device", "http://10.0.0.5:8080/onvif/device_service"}}},
          {"capabilities",
           {{"device", {{"scopes", {"onvif://www.onvif.org/name/HQ%20Lobby", "onvif://www.onvif.org/location/seoul"}}}},
            {"ptz", {{"supported", false}}},
            {"audio", {{"supported", true}, {"sources", {"a1"}}}},
            {"io", {{"digital_inputs", json::array({json::object()})}, {"relay_outputs", json::array()}, {"video_sources", {"v1"}}}},
            {"events", {{"topics", {"tns1:VideoSource/MotionAlarm", "tns1:Device/Trigger"}}, {"analytics", false}}},
            {"recording", {{"edge_backfill", true}}}}},
          {"media_profiles",
           {{{"token", "p1"}, {"codec", "h265"}, {"width", 3840}, {"height", 2160}, {"fps", 20}, {"bitrate_kbps", 6144}, {"gov", 60}},
            {{"token", "p2"}, {"codec", "h264"}, {"width", 1280}, {"height", 720}, {"fps", 15}, {"bitrate_kbps", 1024}, {"gov", 15}},
            {{"token", "p3"}, {"codec", "mjpeg"}, {"width", 640}, {"height", 360}, {"fps", 5}}}},
          {"record_profile", "p1"},
          {"live_profile", "p2"},
          {"time_offset_ms", 2400},
          {"probe_state", "ok"},
          {"steps", okSteps()}};
}

json probeAuthFail() {
  json s = json::array({{{"step", 1}, {"status", "ok"}}, {{"step", 2}, {"status", "failed"}, {"error", "HTTP 401"}}});
  for (int i = 2; i < kStepCount; ++i) s.push_back({{"step", i + 1}, {"status", "pending"}});
  return {{"probe_state", "failed"}, {"steps", s}};
}

// 서버가 자격 증명 거절로 조사를 멈춘 결과(probe.cpp stepDevice — 401 · 403 · 인증 Fault 모두 auth_failed, R5.2 조사 인증 상한).
// device_error 는 서버 SoapClient 오류 글 그대로("HTTP <코드>[ <subcode> <reason>]").
json serverAuthRejected(const char* device_error) {
  json s = json::array({{{"step", 1}, {"status", "ok"}}, {{"step", 2}, {"status", "failed"}, {"error", device_error}}});
  for (int i = 2; i < kStepCount; ++i)
    s.push_back({{"step", i + 1},
                 {"status", "failed"},
                 {"error", "auth_failed: 카메라가 자격 증명을 거절해 조사를 멈췄다(계정 잠금 방지)"}});
  return {{"probe_state", "failed"}, {"auth_failed", true}, {"time_offset_ms", 0}, {"steps", s}};
}

json probeUnreachable() {
  return {{"probe_state", "failed"},
          {"steps", {{{"step", 1}, {"status", "failed"}, {"error", "Connection"}},
                     {{"step", 2}, {"status", "failed"}, {"error", "Connection"}}}}};
}

}  // namespace

TEST(DiscoveryLogic, ParseScanPicksMatchingXAddrAndScopes) {
  const json body = {{"state", "done"},
                     {"devices",
                      {{{"ip", "10.0.0.5"},
                        {"endpoint_ref", "urn:uuid:1"},
                        {"xaddrs", {"http://192.168.1.5/onvif/device_service", "http://10.0.0.5:8080/onvif/device_service"}},
                        {"scopes", {"onvif://www.onvif.org/name/HQ%20Lobby", "onvif://www.onvif.org/hardware/HB-N2310",
                                    "onvif://www.onvif.org/location/seoul"}},
                        {"hardware", "HB-N2310"},
                        {"profiles", {"S", "T"}},
                        {"camera_id", ""}},
                       {{"ip", "10.0.0.6"}, {"xaddrs", json::array()}, {"camera_id", "cam-6"}}}}};
  const auto rows = parseScan(body);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0].port, 8080);
  EXPECT_EQ(rows[0].onvif_url, QStringLiteral("http://10.0.0.5:8080/onvif/device_service"));
  EXPECT_EQ(rows[0].key, QStringLiteral("urn:uuid:1"));
  EXPECT_EQ(rows[0].name, QStringLiteral("HQ Lobby"));
  EXPECT_EQ(rows[0].scopes, QStringLiteral("name/HQ Lobby · location/seoul"));
  EXPECT_EQ(rows[0].model, QStringLiteral("HB-N2310"));
  EXPECT_EQ(rows[0].profiles, (QStringList{QStringLiteral("S"), QStringLiteral("T")}));
  // XAddr 가 없으면 host:80 으로 만든다
  EXPECT_EQ(rows[1].key, QStringLiteral("10.0.0.6:80"));
  EXPECT_EQ(rows[1].onvif_url, QStringLiteral("http://10.0.0.6:80/onvif/device_service"));
  EXPECT_EQ(rows[1].camera_id, QStringLiteral("cam-6"));
  EXPECT_TRUE(parseScan(json::object()).empty());
}

TEST(DiscoveryLogic, RegisteredByEprOrHostPortAndNotes) {
  const json cameras = {{{"id", "c1"}, {"name", "로비"}, {"host", "10.0.0.7"}, {"http_port", 80}},
                        {{"id", "c2"}, {"name", "정문"}, {"host", "10.0.0.9"}, {"http_port", 80}, {"endpoint_ref", "urn:uuid:9"}}};
  Found by_host;
  by_host.host = QStringLiteral("10.0.0.7");
  Found other_port = by_host;
  other_port.port = 8080;
  Found by_epr;
  by_epr.host = QStringLiteral("10.9.9.9");
  by_epr.endpoint_ref = QStringLiteral("urn:uuid:9");
  std::vector<Found> rows{by_host, other_port, by_epr};
  markRegistered(rows, cameras);
  EXPECT_EQ(rows[0].camera_id, QStringLiteral("c1"));
  EXPECT_TRUE(rows[1].camera_id.isEmpty());
  EXPECT_EQ(rows[2].camera_id, QStringLiteral("c2"));
  for (Found& f : rows) noteFor(f, cameras);
  EXPECT_EQ(rows[0].kind, NoteKind::Registered);
  EXPECT_EQ(rows[0].note, QStringLiteral("등록됨 · 로비"));
  EXPECT_FALSE(selectable(rows[0]));
  EXPECT_EQ(rows[1].kind, NoteKind::New);
  EXPECT_TRUE(selectable(rows[1]));

  Found s_only;
  s_only.profiles = {QStringLiteral("S")};
  noteFor(s_only, cameras);
  EXPECT_EQ(s_only.note, QStringLiteral("Profile S 만"));

  Found dead = fromProbe(QStringLiteral("10.0.60.9"), 80, probeUnreachable());
  noteFor(dead, cameras);
  EXPECT_EQ(dead.kind, NoteKind::Bad);
  EXPECT_EQ(dead.note, QStringLiteral("✕ 응답 없음"));
  EXPECT_FALSE(selectable(dead));

  Found locked = fromProbe(QStringLiteral("10.0.60.8"), 80, probeAuthFail());
  noteFor(locked, cameras);
  EXPECT_EQ(locked.kind, NoteKind::Warn);
  EXPECT_TRUE(selectable(locked));

  Found skew = fromProbe(QStringLiteral("10.0.0.5"), 8080, probeOk());
  noteFor(skew, cameras);
  EXPECT_EQ(skew.note, QStringLiteral("⚠ 시각 +2.4초"));
  EXPECT_EQ(skew.vendor, QStringLiteral("Hanbit Optics"));
  EXPECT_EQ(skew.mac, QStringLiteral("00:1F:54:10:00:01"));
  EXPECT_EQ(skew.name, QStringLiteral("HQ Lobby"));
  EXPECT_EQ(skew.onvif_url, QStringLiteral("http://10.0.0.5:8080/onvif/device_service"));
}

// 서버 검색은 IP 만 보고 camera_id 를 붙인다 — 한 IP 에 포트만 다른 카메라들이 모두 같은 카메라로 오면 host:port 로 바로잡는다.
TEST(DiscoveryLogic, ServerCameraIdRecheckedByHostPort) {
  const json cameras = {{{"id", "a"}, {"name", "로비"}, {"host", "127.0.0.1"}, {"http_port", 18081}},
                        {{"id", "b"}, {"name", "정문"}, {"host", "127.0.0.1"}, {"http_port", 18082}}};
  std::vector<Found> rows(3);
  for (int i = 0; i < 3; ++i) {
    rows[i].host = QStringLiteral("127.0.0.1");
    rows[i].port = 18081 + i;
    rows[i].camera_id = QStringLiteral("b");  // 서버가 마지막에 맞은 카메라를 모두에게 붙였다
  }
  markRegistered(rows, cameras);
  EXPECT_EQ(rows[0].camera_id, QStringLiteral("a"));
  EXPECT_EQ(rows[1].camera_id, QStringLiteral("b"));
  EXPECT_TRUE(rows[2].camera_id.isEmpty());

  // 목록을 못 받았거나 목록에 없는 id 면 서버 값을 그대로 둔다
  std::vector<Found> kept(1);
  kept[0].host = QStringLiteral("10.0.0.1");
  kept[0].camera_id = QStringLiteral("z");
  markRegistered(kept, json::array());
  markRegistered(kept, cameras);
  EXPECT_EQ(kept[0].camera_id, QStringLiteral("z"));
}

TEST(DiscoveryLogic, MergeKeepsEprFromScan) {
  Found scanned;
  scanned.host = QStringLiteral("10.0.0.5");
  scanned.port = 8080;
  scanned.endpoint_ref = QStringLiteral("urn:uuid:1");
  scanned.key = scanned.endpoint_ref;
  scanned.camera_id = QStringLiteral("c5");
  std::vector<Found> rows{scanned};
  mergeFound(rows, fromProbe(QStringLiteral("10.0.0.5"), 8080, probeOk()));
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].endpoint_ref, QStringLiteral("urn:uuid:1"));
  EXPECT_EQ(rows[0].camera_id, QStringLiteral("c5"));  // 직접 조사해도 등록된 카메라는 등록됨
  EXPECT_EQ(rows[0].vendor, QStringLiteral("Hanbit Optics"));
  mergeFound(rows, fromProbe(QStringLiteral("10.0.0.6"), 80, probeOk()));
  EXPECT_EQ(rows.size(), 2u);
}

TEST(DiscoveryLogic, ExpandRange) {
  auto r = expandRange(QStringLiteral("10.0.50.1"), QStringLiteral("10.0.50.3"));
  ASSERT_TRUE(r);
  EXPECT_EQ(*r, (QStringList{QStringLiteral("10.0.50.1"), QStringLiteral("10.0.50.2"), QStringLiteral("10.0.50.3")}));
  EXPECT_EQ(expandRange(QStringLiteral("10.0.49.255"), QStringLiteral("10.0.50.0"))->size(), 2);
  EXPECT_FALSE(expandRange(QStringLiteral("10.0.50.3"), QStringLiteral("10.0.50.1")));
  EXPECT_FALSE(expandRange(QStringLiteral("10.0.50.x"), QStringLiteral("10.0.50.1")));
  EXPECT_FALSE(expandRange(QStringLiteral("10.0.0.0"), QStringLiteral("10.0.1.0")));  // 257개
  EXPECT_EQ(expandRange(QStringLiteral("10.0.0.0"), QStringLiteral("10.0.0.255"))->size(), kMaxRange);
}

TEST(DiscoveryLogic, StepsAndAuth) {
  const auto ok = stepMarks(probeOk());
  ASSERT_EQ(ok.size(), static_cast<size_t>(kStepCount));
  EXPECT_EQ(ok[0], StepMark::Ok);
  EXPECT_EQ(ok[5], StepMark::Skipped);
  EXPECT_EQ(markText(ok[5]), QStringLiteral("—"));
  const auto fail = stepMarks(probeAuthFail());
  EXPECT_EQ(fail[1], StepMark::Fail);
  EXPECT_EQ(fail[2], StepMark::Waiting);
  EXPECT_EQ(stepError(probeAuthFail(), 1), QStringLiteral("HTTP 401"));
  EXPECT_EQ(stepMarks(json())[0], StepMark::Waiting);
  EXPECT_TRUE(authFailed(probeAuthFail()));
  EXPECT_FALSE(authFailed(probeOk()));
  EXPECT_FALSE(authFailed(probeUnreachable()));
  EXPECT_TRUE(reached(probeAuthFail()));
  EXPECT_FALSE(reached(probeUnreachable()));
  EXPECT_EQ(stepName(0), QStringLiteral("시각"));
  EXPECT_EQ(stepName(9), QStringLiteral("녹화G"));
}

TEST(DiscoveryLogic, ProfilesAndAdvice) {
  const auto list = profiles(probeOk());
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[0].codec, QStringLiteral("H.265"));
  EXPECT_EQ(resolution(list[0]), QStringLiteral("3840×2160"));
  EXPECT_EQ(gopText(list[0]), QStringLiteral("60 (3.0초)"));
  EXPECT_FALSE(list[2].usable);  // MJPEG
  EXPECT_EQ(gopAdvice(list[0]), QStringLiteral("60 (3초) → 20 (1초)"));  // 캔버스 권고 글 — 정수 초는 소수점 없이
  EXPECT_TRUE(gopAdvice(list[1]).isEmpty());
  EXPECT_EQ(autoProfiles(probeOk()), std::make_pair(QStringLiteral("p1"), QStringLiteral("p2")));
  EXPECT_EQ(timeAdvice(probeOk()), QStringLiteral("+2.4초"));
  json late = probeOk();
  late["time_offset_ms"] = -420000;
  EXPECT_EQ(timeAdvice(late), QStringLiteral("−7분"));
  late["time_offset_ms"] = 1500;
  EXPECT_TRUE(timeAdvice(late).isEmpty());
}

// 캔버스 글을 만드는 작은 규칙들: 진행 단계 · 걸린 시간 · NTP 글 · 조사 화면 이름 · 기본 비밀번호 의심.
TEST(DiscoveryLogic, ProgressNtpDisplayNameAndDefaultPassword) {
  json p = probeOk();
  EXPECT_EQ(stepsDone(p), kStepCount);
  EXPECT_EQ(stepsTotalMs(p), 0);  // ms 를 주지 않으면 0 — 상태 칸은 "완료"
  for (int i = 0; i < kStepCount; ++i) p["steps"][i]["ms"] = 70;
  EXPECT_EQ(stepsTotalMs(p), 700);
  EXPECT_EQ(stepMs(p, 3), QStringLiteral("70"));
  EXPECT_TRUE(stepMs(p, 99).isEmpty());
  json running = probeOk();
  running["probe_state"] = "running";
  for (int i = 4; i < kStepCount; ++i) running["steps"][i]["status"] = i == 4 ? "running" : "pending";
  EXPECT_EQ(stepMarks(running)[4], StepMark::Running);
  EXPECT_EQ(markText(StepMark::Running), QStringLiteral("…"));
  EXPECT_EQ(stepsDone(running), 4);

  EXPECT_EQ(ntpState(probeOk()), QStringLiteral("NTP 확인"));  // 알리지 않음 — 없다고 단정하지 않는다
  json manual = probeOk();
  manual["date_time_type"] = "Manual";
  EXPECT_EQ(ntpState(manual), QStringLiteral("NTP 없음"));
  manual["date_time_type"] = "NTP";
  EXPECT_EQ(ntpState(manual), QStringLiteral("NTP 어긋남"));

  // "<제조사> <모델>" — 같은 기종이 둘 이상이면 "<위치> <모델>" → Scopes name → host
  Found f = fromProbe(QStringLiteral("10.0.0.5"), 8080, probeOk());
  EXPECT_EQ(f.location, QStringLiteral("seoul"));
  EXPECT_EQ(displayName(f), QStringLiteral("Hanbit Optics HB-N2310"));
  EXPECT_EQ(displayName(f, true), QStringLiteral("seoul HB-N2310"));
  Found twin = fromProbe(QStringLiteral("10.0.0.6"), 80, probeOk());
  EXPECT_TRUE(sameModel(f, twin));
  twin.model = QStringLiteral("other");
  EXPECT_FALSE(sameModel(f, twin));
  f.location.clear();
  EXPECT_EQ(displayName(f, true), QStringLiteral("Hanbit Optics HB-N2310"));
  Found bare;
  bare.host = QStringLiteral("10.0.0.9");
  EXPECT_EQ(displayName(bare), QStringLiteral("10.0.0.9"));

  json dp = probeOk();
  dp["time_offset_ms"] = 0;
  dp["default_password"] = true;
  Found weak = fromProbe(QStringLiteral("10.0.0.5"), 80, dp);
  noteFor(weak, json::array());
  EXPECT_EQ(weak.kind, NoteKind::Warn);
  EXPECT_EQ(weak.note, QStringLiteral("⚠ 기본 비밀번호 의심"));
  EXPECT_TRUE(selectable(weak));
}

TEST(DiscoveryLogic, Features) {
  const auto f = features(probeOk());
  auto value = [&](const QString& k) {
    for (const auto& [name, v] : f)
      if (name == k) return v;
    return QString();
  };
  EXPECT_EQ(value(QStringLiteral("장치")), QStringLiteral("Hanbit Optics HB-N2310 · FW V2.3"));
  EXPECT_EQ(value(QStringLiteral("Profile")), QStringLiteral("S · T"));
  EXPECT_EQ(value(QStringLiteral("PTZ")), QStringLiteral("없음"));
  EXPECT_EQ(value(QStringLiteral("IO")), QStringLiteral("입력 1 · 릴레이 0"));
  EXPECT_EQ(value(QStringLiteral("이벤트")), QStringLiteral("토픽 2"));
  EXPECT_EQ(value(QStringLiteral("엣지 녹화")), QStringLiteral("✓ 백필 가능"));
  EXPECT_TRUE(features(json()).empty());
}

// 캔버스 글: 실패 칸 아래 HTTP 코드 · "6,144 kbps VBR" · 기능 요약 값 · basic_only · GOP 바꾸기.
TEST(DiscoveryLogic, ProgressCodesBitrateFeaturesAndBasicOnly) {
  // Hikvision 진행 중(캔버스 'ooopqqqqqq' → "… 4/10")
  json run = {{"state", "running"}, {"steps", json::array()}};
  for (int i = 0; i < kStepCount; ++i)
    run["steps"].push_back({{"step", i + 1}, {"status", i < 3 ? "ok" : i == 3 ? "running" : "pending"}});
  EXPECT_TRUE(probeRunning(run));
  EXPECT_EQ(stepsDone(run), 3);
  // progressStep("4/10") 단언은 뺐다 — 조사는 동기라(PRD R12 · 총괄 결정 ②) 진행 중 단계 번호를 그리지 않고 그 함수도 지웠다.
  // 조사 중 표시는 DiscoveryWizardTest.SyncProbeShowsElapsedThenResult 가 본다.
  // 실패한 단계는 칸 아래 HTTP 코드(캔버스 '401' · '423'), 나머지는 ms
  json fail = probeAuthFail();
  fail["steps"][0]["ms"] = 9;
  EXPECT_EQ(stepSub(fail, 0), QStringLiteral("9"));
  EXPECT_EQ(stepSub(fail, 1), QStringLiteral("401"));
  fail["steps"][1]["error"] = "HTTP 423 Locked";
  EXPECT_EQ(stepSub(fail, 1), QStringLiteral("423"));
  EXPECT_TRUE(stepSub(probeUnreachable(), 1).isEmpty());  // 연결 실패는 코드가 없다

  json p = probeOk();
  p["media_profiles"][0]["rate_control"] = "vbr";
  const auto list = profiles(p);
  EXPECT_EQ(bitrateText(list[0]), QStringLiteral("6,144 kbps VBR"));
  EXPECT_EQ(bitrateText(list[1]), QStringLiteral("1,024 kbps"));
  EXPECT_EQ(bitrateText(list[2]), QStringLiteral("—"));
  setProfileGov(p, QStringLiteral("p1"), 20);
  EXPECT_EQ(gopText(profiles(p)[0]), QStringLiteral("20 (1.0초)"));
  EXPECT_TRUE(gopAdvice(profiles(p)[0]).isEmpty());

  // 기능 요약 — 캔버스 Hanwha 값
  p["capabilities"]["ptz"]["digital"] = true;
  p["capabilities"]["audio"]["outputs"] = {"o1"};
  p["capabilities"]["recording"]["storage_gb"] = 256;
  p["capabilities"]["metadata"] = {{"classes", {"human", "vehicle"}}};
  auto value = [](const json& probe, const QString& k) {
    for (const auto& [name, v] : features(probe))
      if (name == k) return v;
    return QString();
  };
  EXPECT_EQ(value(p, QStringLiteral("PTZ")), QStringLiteral("없음 · 디지털만"));
  EXPECT_EQ(value(p, QStringLiteral("오디오")), QStringLiteral("입력 1 · 출력 1 · 녹음 잠금"));
  EXPECT_EQ(value(p, QStringLiteral("엣지 녹화")), QStringLiteral("✓ 백필 가능 · SD 256GB"));
  EXPECT_EQ(value(p, QStringLiteral("메타데이터")), QStringLiteral("사람 · 차량 분류"));
  // 조사 중이면 아직 끝나지 않은 단계의 값은 "… 조사 중"(캔버스 Axis '엣지 녹화 … 조사 중')
  json partial = p;
  partial["state"] = "running";
  partial["steps"][8]["status"] = "running";
  partial["steps"][9]["status"] = "pending";
  EXPECT_EQ(value(partial, QStringLiteral("엣지 녹화")), QStringLiteral("… 조사 중"));
  EXPECT_EQ(value(partial, QStringLiteral("오디오")), QStringLiteral("… 조사 중"));
  EXPECT_EQ(value(partial, QStringLiteral("PTZ")), QStringLiteral("없음 · 디지털만"));

  EXPECT_FALSE(basicOnly(probeOk()));
  json basic = probeOk();
  basic["basic_only"] = true;
  EXPECT_TRUE(basicOnly(basic));
  basic.erase("basic_only");
  basic["rtsp_auth"] = "Basic";
  EXPECT_TRUE(basicOnly(basic));
}

// 검색 위치(S8-03): NIC 목록 · 카메라 대역 → 망 다름(고른 NIC 이 대상 대역에 닿지 않음)과 닿는 NIC 제안.
TEST(DiscoveryLogic, NicsAndNetMismatch) {
  const json body = {{"node", "NODE-A"},
                     {"nics", {{{"name", "eth1"}, {"cidr", "10.0.0.0/16"}, {"address", "10.0.0.10"}},
                               {{"name", "eth2"}, {"cidr", "192.168.10.0/24"}, {"address", "192.168.10.1"}}}},
                     {"camera_subnets", {"10.0.0.0/16", "192.168.10.0/24"}}};
  const auto nics = parseNics(body);
  ASSERT_EQ(nics.size(), 2u);
  EXPECT_EQ(nics[1].address, QStringLiteral("192.168.10.1"));
  EXPECT_TRUE(cidrContains(QStringLiteral("10.0.0.0/16"), QStringLiteral("10.0.30.13")));
  EXPECT_FALSE(cidrContains(QStringLiteral("10.0.0.0/16"), QStringLiteral("192.168.10.5")));
  EXPECT_TRUE(cidrOverlaps(QStringLiteral("10.0.0.0/8"), QStringLiteral("10.0.30.0/24")));
  EXPECT_FALSE(cidrOverlaps(QStringLiteral("10.0.0.0/16"), QStringLiteral("192.168.10.0/24")));
  const auto m = netMismatch(nics, QStringLiteral("eth1"), cameraSubnets(body));
  ASSERT_TRUE(m);
  EXPECT_EQ(m->target, QStringLiteral("192.168.10.0/24"));
  EXPECT_EQ(m->suggest, QStringLiteral("eth2"));
  // 고른 NIC 이 모든 카메라 대역에 닿으면 망 다름이 아니다 · NIC 을 모르면 판단하지 않는다
  EXPECT_FALSE(netMismatch(nics, QStringLiteral("eth1"), {QStringLiteral("10.0.40.0/24")}));
  EXPECT_FALSE(netMismatch(nics, QStringLiteral("eth9"), cameraSubnets(body)));
  EXPECT_FALSE(netMismatch({}, {}, cameraSubnets(body)));
}

TEST(DiscoveryLogic, CameraBody) {
  Found f = fromProbe(QStringLiteral("10.0.0.5"), 8080, probeOk());
  f.endpoint_ref = QStringLiteral("urn:uuid:1");
  json b = cameraBody(f, QStringLiteral("admin"), QStringLiteral("pw"), QStringLiteral("p2"), QStringLiteral("p2"));
  EXPECT_FALSE(b.contains("steps"));
  EXPECT_EQ(b["name"], "HQ Lobby");
  EXPECT_EQ(b["host"], "10.0.0.5");
  EXPECT_EQ(b["http_port"], 8080);
  EXPECT_EQ(b["record_profile"], "p2");
  EXPECT_EQ(b["live_profile"], "p2");
  EXPECT_EQ(b["vendor"], "Hanbit Optics");
  EXPECT_EQ(b["username"], "admin");
  EXPECT_EQ(b["password"], "pw");
  EXPECT_EQ(b["endpoint_ref"], "urn:uuid:1");
  EXPECT_EQ(b["probe_state"], "ok");

  // 조사 실패(배치만) — 접속 정보만
  Found dead = fromProbe(QStringLiteral("10.0.0.8"), 80, probeAuthFail());
  json d = cameraBody(dead, {}, {}, {}, {});
  EXPECT_EQ(d["name"], "10.0.0.8");
  EXPECT_FALSE(d.contains("probe_state"));
  EXPECT_FALSE(d.contains("media_profiles"));
  EXPECT_FALSE(d.contains("password"));
  EXPECT_EQ(d["onvif_url"], "http://10.0.0.8:80/onvif/device_service");
}

// 서버가 auth_failed 로 판정한 403 · 인증 Fault 도 401 과 같은 길 — 인증 실패 · 「⚠ 계정 확인 필요」(총괄 U-054 결정 (가)).
// 오류 글만 보면 「HTTP 401」 · NotAuthorized 밖은 놓쳐 「조사하지 못했습니다」 로 보였다(U-053 리뷰 MINOR ②).
TEST(DiscoveryLogic, AuthFailedFollowsServerFlag) {
  const json cameras = json::array();
  for (const char* err : {"HTTP 403", "HTTP 400 ter:FailedAuthentication The security token could not be authenticated",
                          "HTTP 500 wsse:InvalidSecurity An error was discovered processing the header"}) {
    const json probe = serverAuthRejected(err);
    EXPECT_TRUE(authFailed(probe)) << err;
    EXPECT_FALSE(authLocked(probe)) << err;
    Found f = fromProbe(QStringLiteral("10.0.60.8"), 80, probe);
    noteFor(f, cameras);
    EXPECT_EQ(f.note, QStringLiteral("⚠ 계정 확인 필요")) << err;
  }
}

// 서버는 응답한 IP 와 호스트가 다른 XAddrs 를 빼서 xaddrs_rejected 에 남긴다(onvif_manager.cpp discover — R15 조용히 고쳐 쓰지
// 않음). 남은 xaddrs 가 없으면 응답 IP:80 으로 주소를 만들어 조사하지 않고 원인을 보인다 — 만들어 조사하면 「응답 없음」 으로
// 끝나 원인이 숨는다(U-054 K5 덧 · t17s).
TEST(DiscoveryLogic, RejectedXaddrsShowCauseAndAreNotProbed) {
  const json body = json::parse(R"({"scan_id":"s1","state":"done","devices":[
    {"ip":"10.0.60.21","endpoint_ref":"urn:uuid:a","xaddrs":[],"xaddrs_rejected":["http://192.168.1.64/onvif/device_service"],
     "scopes":[],"profiles":["S"],"camera_id":""},
    {"ip":"10.0.60.22","endpoint_ref":"urn:uuid:b","xaddrs":["http://10.0.60.22:8000/onvif/device_service"],
     "xaddrs_rejected":["http://192.168.1.65/onvif/device_service"],"scopes":[],"profiles":["S"],"camera_id":""}]})");
  auto rows = parseScan(body);
  ASSERT_EQ(rows.size(), 2u);
  const json cameras = json::array();
  noteFor(rows[0], cameras);
  EXPECT_EQ(rows[0].kind, NoteKind::Bad);
  EXPECT_EQ(rows[0].note, QStringLiteral("✕ 주소 불일치 · 알린 주소 192.168.1.64"));
  EXPECT_FALSE(selectable(rows[0]));  // 조사하지 않는다
  EXPECT_TRUE(rows[0].onvif_url.isEmpty());
  // 맞는 주소가 남았으면 그것으로 조사한다(버린 주소는 쓰지 않음)
  noteFor(rows[1], cameras);
  EXPECT_TRUE(selectable(rows[1]));
  EXPECT_EQ(rows[1].onvif_url, QStringLiteral("http://10.0.60.22:8000/onvif/device_service"));
  EXPECT_EQ(rows[1].port, 8000);
}
