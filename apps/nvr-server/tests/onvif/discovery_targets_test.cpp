// 검색 대상 설정(onvif.discovery — 유니캐스트 targets · 멀티캐스트 끄기)과 그 설정으로 돈 discover.
#include <gtest/gtest.h>

#include <asio.hpp>

#include <array>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <pugixml.hpp>

#include "app/config.h"
#include "nvrcore/edition.h"
#include "onvif/discovery.h"
#include "onvif/nics.h"
#include "support/test_support.h"

using namespace nvr::server::onvif;
using nlohmann::json;

namespace {

// Probe 의 MessageID. Probe 가 아니면 "".
std::string probeMessageId(std::string_view msg) {
  pugi::xml_document doc;
  if (!doc.load_buffer(msg.data(), msg.size())) return "";
  auto h = doc.document_element().child("s:Header");
  if (std::string_view(h.child_value("a:Action")) != "http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe") return "";
  return h.child_value("a:MessageID");
}

// UDP 로 Probe 를 받으면 보낸 곳에 ProbeMatch(EPR 하나)를 돌려주는 가짜 장치. 받은 MessageID 를 모은다.
class FakeDevice {
 public:
  explicit FakeDevice(std::string epr) : epr_(std::move(epr)), sock_(io_) {
    port_ = nvr::test::allocatePort();
    sock_.open(asio::ip::udp::v4());
    sock_.bind({asio::ip::make_address_v4("127.0.0.1"), port_});
    receive();
    thread_ = std::thread([this] { io_.run(); });
  }
  ~FakeDevice() {
    asio::post(io_, [this] { sock_.close(); });
    thread_.join();
  }
  std::string target() const { return "127.0.0.1:" + std::to_string(port_); }
  std::vector<std::string> ids() {
    std::lock_guard lk(mu_);
    return ids_;
  }

 private:
  void receive() {
    sock_.async_receive_from(asio::buffer(buf_), from_, [this](std::error_code e, size_t n) {
      if (e == asio::error::operation_aborted || !sock_.is_open()) return;
      if (!e) {
        std::string id = probeMessageId(std::string_view(buf_.data(), n));
        if (!id.empty()) {
          {
            std::lock_guard lk(mu_);
            ids_.push_back(id);
          }
          std::string reply =
              "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\""
              " xmlns:a=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\""
              " xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\"><s:Body><d:ProbeMatches><d:ProbeMatch>"
              "<a:EndpointReference><a:Address>" +
              epr_ + "</a:Address></a:EndpointReference><d:XAddrs>http://127.0.0.1:" + std::to_string(port_) +
              "/onvif/device_service</d:XAddrs></d:ProbeMatch></d:ProbeMatches></s:Body></s:Envelope>";
          std::error_code se;
          sock_.send_to(asio::buffer(reply), from_, 0, se);
        }
      }
      receive();
    });
  }

  std::string epr_;
  asio::io_context io_;
  asio::ip::udp::socket sock_;
  uint16_t port_ = 0;
  std::array<char, 65536> buf_{};
  asio::ip::udp::endpoint from_;
  std::mutex mu_;
  std::vector<std::string> ids_;
  std::thread thread_;
};

// 239.255.255.250:3702 에 가입해 받은 Probe 의 MessageID 를 모은다. 3702 를 같이 쓸 수 없는 PC 면 ok() 가 false.
// all_nics 면 이 PC 의 모든 IPv4 NIC 에서 가입한다 — 어느 NIC 으로 나간 멀티캐스트든 루프백을 받아 보낸 곳을 가린다
// (기본은 OS 가 고른 NIC 하나).
class MulticastListener {
 public:
  explicit MulticastListener(bool all_nics = false) : sock_(io_) {
    using asio::ip::udp;
    std::error_code ec;
    sock_.open(udp::v4(), ec);
    if (!ec) sock_.set_option(udp::socket::reuse_address(true), ec);
    if (!ec) sock_.bind(udp::endpoint(udp::v4(), 3702), ec);
    const auto group = asio::ip::make_address_v4("239.255.255.250");
    if (!ec && !all_nics) sock_.set_option(asio::ip::multicast::join_group(group), ec);
    if (!ec && all_nics) {
      bool joined = false;
      for (const auto& n : listNics()) {
        std::error_code je;
        sock_.set_option(asio::ip::multicast::join_group(group, asio::ip::make_address_v4(n.address)), je);
        joined = joined || !je;
      }
      if (!joined) ec = asio::error::not_found;
    }
    ok_ = !ec;
    if (!ok_) return;
    receive();
    thread_ = std::thread([this] { io_.run(); });
  }
  ~MulticastListener() {
    if (!thread_.joinable()) return;
    asio::post(io_, [this] { sock_.close(); });
    thread_.join();
  }
  bool ok() const { return ok_; }
  std::set<std::string> ids() {
    std::lock_guard lk(mu_);
    return ids_;
  }
  // 그 MessageID 의 Probe 를 보낸 IPv4(받지 못했으면 "")
  std::string sender(const std::string& id) {
    std::lock_guard lk(mu_);
    const auto it = senders_.find(id);
    return it == senders_.end() ? std::string() : it->second;
  }

 private:
  void receive() {
    sock_.async_receive_from(asio::buffer(buf_), from_, [this](std::error_code e, size_t n) {
      if (e == asio::error::operation_aborted || !sock_.is_open()) return;
      if (!e) {
        std::string id = probeMessageId(std::string_view(buf_.data(), n));
        std::lock_guard lk(mu_);
        if (!id.empty()) {
          ids_.insert(id);
          senders_[id] = from_.address().to_string();
        }
      }
      receive();
    });
  }

  asio::io_context io_;
  asio::ip::udp::socket sock_;
  std::map<std::string, std::string> senders_;
  bool ok_ = false;
  std::array<char, 65536> buf_{};
  asio::ip::udp::endpoint from_;
  std::mutex mu_;
  std::set<std::string> ids_;
  std::thread thread_;
};

const nvr::Edition kDev(nvr::EditionKind::Dev);
const nvr::Edition kInstalled(nvr::EditionKind::Installed);

}  // namespace

// 설정이 없으면 지금 동작(멀티캐스트만)과 같다.
TEST(OnvifDiscoveryTargets, DefaultIsMulticastOnly) {
  for (const json& j : {json(), json::object(), json{{"other", 1}}}) {
    auto o = parseDiscoveryOptions(j, kDev);
    EXPECT_TRUE(o.multicast);
    EXPECT_TRUE(o.targets.empty());
    // 설치판도 키가 없으면 받는다.
    EXPECT_TRUE(parseDiscoveryOptions(j, kInstalled).multicast);
  }
}

TEST(OnvifDiscoveryTargets, ParsesMulticastAndTargets) {
  auto o = parseDiscoveryOptions(
      json::parse(R"({"discovery":{"multicast":false,"targets":["127.0.0.1:20015","192.168.0.10"]}})"), kDev);
  EXPECT_FALSE(o.multicast);
  EXPECT_EQ(o.targets, (std::vector<std::string>{"127.0.0.1:20015", "192.168.0.10"}));
  EXPECT_TRUE(parseDiscoveryOptions(json::parse(R"({"discovery":{}})"), kDev).multicast);
}

TEST(OnvifDiscoveryTargets, MalformedValuesAreRejected) {
  for (const char* bad : {
           R"(1)",
           R"({"discovery":true})",
           R"({"discovery":{"multicast":"no"}})",
           R"({"discovery":{"multicast":0}})",
           R"({"discovery":{"targets":"127.0.0.1"}})",
           R"({"discovery":{"targets":[3702]}})",
           R"({"discovery":{"targets":["camera.local"]}})",
           R"({"discovery":{"targets":["127.0.0.1:"]}})",
           R"({"discovery":{"targets":["127.0.0.1:0"]}})",
           R"({"discovery":{"targets":["127.0.0.1:65536"]}})",
           R"({"discovery":{"targets":["127.0.0.1:-1"]}})",
           R"({"discovery":{"targets":["127.0.0.1:80:81"]}})",
           R"({"discovery":{"targets":["999.0.0.1"]}})",
       })
    EXPECT_THROW(parseDiscoveryOptions(json::parse(bad), kDev), std::runtime_error) << bad;
}

// 설치판은 onvif.discovery 를 쓰면 값이 맞아도 거부한다(늘 멀티캐스트).
TEST(OnvifDiscoveryTargets, InstalledEditionRejectsDiscoverySection) {
  for (const char* j : {R"({"discovery":{}})", R"({"discovery":{"multicast":true}})",
                        R"({"discovery":{"multicast":false,"targets":["127.0.0.1:3702"]}})"})
    EXPECT_THROW(parseDiscoveryOptions(json::parse(j), kInstalled), std::runtime_error) << j;
}

// 설정 파일(loadConfig)에서 Config::discovery 로 들어온다. 설치판 빌드면 그 키에서 거부한다.
TEST(OnvifDiscoveryTargets, LoadConfigReadsDiscovery) {
  nvr::test::TempDir dir;
  auto write = [&](const std::string& text) {
    auto f = dir.path() / "nvr-server.json";
    std::ofstream(f, std::ios::binary) << text;
    return f;
  };
  const std::string data = nvr::test::utf8Path(dir.path() / "data");
  auto data_json = json(data).dump();

  auto c = nvr::server::app::loadConfig(write(R"({"data_dir":)" + data_json + "}"));
  EXPECT_TRUE(c.discovery.multicast);
  EXPECT_TRUE(c.discovery.targets.empty());

  auto with_targets = write(R"({"data_dir":)" + data_json +
                            R"(,"onvif":{"discovery":{"multicast":false,"targets":["127.0.0.1:20015"]}}})");
  if (!nvr::Edition::current().isDev()) {
    EXPECT_THROW(nvr::server::app::loadConfig(with_targets), std::runtime_error);
    return;
  }
  c = nvr::server::app::loadConfig(with_targets);
  EXPECT_FALSE(c.discovery.multicast);
  EXPECT_EQ(c.discovery.targets, std::vector<std::string>{"127.0.0.1:20015"});

  EXPECT_THROW(nvr::server::app::loadConfig(write(R"({"data_dir":)" + data_json +
                                                  R"(,"onvif":{"discovery":{"targets":["x"]}}})")),
               std::runtime_error);
}

// targets 에 준 장치만 찾는다 — 같은 Probe(Types 2개)를 2회 보내고, 주지 않은 장치에는 보내지 않는다.
// multicast=false 이므로 이 PC 의 LAN 에 실제 카메라가 있어도 결과에 섞이지 않는다.
TEST(OnvifDiscoveryTargets, UnicastTargetOnlyWithoutMulticast) {
  FakeDevice a("urn:uuid:fake-a"), b("urn:uuid:fake-b");
  auto found = discover(1500, {.multicast = false, .targets = {a.target()}});
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0].endpoint_ref, "urn:uuid:fake-a");
  EXPECT_EQ(found[0].ip, "127.0.0.1");

  auto ids = a.ids();
  ASSERT_EQ(ids.size(), 2 * std::size(kProbeTypes));
  EXPECT_EQ(std::set<std::string>(ids.begin(), ids.end()).size(), std::size(kProbeTypes));  // 2회째는 같은 Probe
  EXPECT_TRUE(b.ids().empty());

  // 두 대상 모두 주면 둘 다 나온다.
  found = discover(1500, {.multicast = false, .targets = {a.target(), b.target()}});
  std::set<std::string> eprs;
  for (const auto& d : found) eprs.insert(d.endpoint_ref);
  EXPECT_EQ(eprs, (std::set<std::string>{"urn:uuid:fake-a", "urn:uuid:fake-b"}));
}

// multicast=false 면 그룹(239.255.255.250:3702)에 Probe 를 보내지 않는다. 대상에 간 MessageID 가 그룹에 보이는지로 가린다
// (다른 프로세스의 검색이 그룹에 보내는 Probe 와 섞이지 않는다). 먼저 multicast=true 로 이 PC 에서 그룹 수신이 되는지 본다.
TEST(OnvifDiscoveryTargets, MulticastFalseSendsNothingToGroup) {
  MulticastListener group;
  if (!group.ok()) GTEST_SKIP() << "이 PC 에서 3702 에 가입할 수 없다";
  FakeDevice a("urn:uuid:fake-a");

  discover(1500, {.multicast = true, .targets = {a.target()}});
  auto sent = a.ids();
  ASSERT_FALSE(sent.empty());
  bool seen = nvr::test::waitUntil(
      [&] {
        auto got = group.ids();
        return got.count(sent.front()) > 0;
      },
      std::chrono::seconds(2));
  if (!seen) GTEST_SKIP() << "이 PC 에서는 멀티캐스트 루프백을 받을 수 없다(보낼 경로 없음)";

  FakeDevice b("urn:uuid:fake-b");
  discover(1500, {.multicast = false, .targets = {b.target()}});
  auto unicast = b.ids();
  ASSERT_EQ(unicast.size(), 2 * std::size(kProbeTypes));
  // 멀티캐스트로 보냈다면 위와 같이 이미 그룹에 닿았을 시간이 지났다(discover 1.5초 + 루프백).
  auto got = group.ids();
  for (const auto& id : unicast) EXPECT_EQ(got.count(id), 0u) << id;
}

// 개발 판 targets(루프백 onvif-sim 등)는 검색 위치 NIC(S8-03 · interface_ipv4)에 묶지 않고 기본 경로로 보낸다 — NIC 주소에 묶은
// 소켓으로는 루프백 장치에 닿지 않는다(t17v s8-discovery). NIC 이 없는 PC 는 건너뛴다.
TEST(OnvifDiscoveryTargets, LoopbackTargetFoundEvenWithNicChosen) {
  const auto nics = listNics();
  if (nics.empty()) GTEST_SKIP() << "루프백 밖 IPv4 NIC 이 없다";
  FakeDevice a("urn:uuid:fake-nic");
  auto found = discover(1500, {.multicast = false, .targets = {a.target()}, .interface_ipv4 = nics.front().address});
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0].endpoint_ref, "urn:uuid:fake-nic");
  EXPECT_EQ(found[0].ip, "127.0.0.1");
}

// targets 를 따로 보내도(위) 멀티캐스트는 지금처럼 고른 NIC 으로 나간다(그 주소에서 보낸 Probe). 그룹에는 다른 프로세스의
// 검색 Probe 도 오므로 targets 에 간 것과 같은 MessageID 만 본다(MulticastFalseSendsNothingToGroup 와 같은 가림).
// targets 가 없으면 한 소켓 그대로(바뀌지 않은 길)라 따로 보지 않는다.
TEST(OnvifDiscoveryTargets, MulticastStillLeavesFromChosenNic) {
  const auto nics = listNics();
  if (nics.empty()) GTEST_SKIP() << "루프백 밖 IPv4 NIC 이 없다";
  const std::string nic = nics.front().address;
  MulticastListener group(true);
  if (!group.ok()) GTEST_SKIP() << "이 PC 에서 3702 에 가입할 수 없다";
  FakeDevice a("urn:uuid:fake-mc");
  discover(1500, {.multicast = true, .targets = {a.target()}, .interface_ipv4 = nic});
  const auto sent = a.ids();
  ASSERT_FALSE(sent.empty());  // targets 도 같이 갔다
  const bool seen = nvr::test::waitUntil(
      [&] {
        for (const auto& id : sent)
          if (!group.sender(id).empty()) return true;
        return false;
      },
      std::chrono::seconds(2));
  if (!seen) GTEST_SKIP() << "이 PC 에서는 멀티캐스트 루프백을 받을 수 없다";
  for (const auto& id : sent)
    if (const auto from = group.sender(id); !from.empty()) EXPECT_EQ(from, nic) << id;
}
