#pragma once
// 통합 시험 공용: nvr-server 자식 프로세스 · REST 호출 · Media 클라이언트.
#include <httplib.h>

#include <asio.hpp>
#include <asio/ssl.hpp>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrcore/media_protocol.h"
#include "support/test_support.h"

namespace itest {

namespace fs = std::filesystem;
namespace proto = nvr::media;
using nlohmann::json;
using namespace std::chrono_literals;

inline constexpr int64_t kSec = 1'000'000;
inline constexpr const char* kAdminUser = "ops.admin";  // 설정 bootstrap.admin_username(고정 admin 은 없다)
inline constexpr const char* kAdminPw = "Adm1n!pass";
inline constexpr const char* kTestPassphrase = "시험 패스프레이즈";

// 시험 서버의 키 저장소 설정. 개발 빌드(NVR_INSECURE_DEV)는 시험 모드 + test-passphrase 공급자, 그 밖의 빌드(시험 모드를
// 거부한다)는 플랫폼 기본 공급자(Windows dpapi-machine · Linux systemd-creds)라 {} 다.
json testKeyStoreConfig();

struct Reply {
  int status = 0;  // 연결 실패면 0
  json body;
  std::string code() const {
    return body.is_object() && body.contains("error") ? body["error"].value("code", "") : "";
  }
};

// 시험용 자체 서명 서버 인증서(P-256 · SAN DNS:localhost · IP:127.0.0.1). 시험 프로세스 하나에 한 벌이다 —
// 모든 ServerProcess 가 이 인증서로 REST 를 열고, http() 와 이중화 피어가 이 인증서를 CA 로 믿는다.
struct TestCert {
  fs::path cert;  // 인증서 PEM(CA 로도 쓴다)
  fs::path key;   // 평문 개인 키 PEM
};
const TestCert& testCert();

// HTTPS(testCert 로 서버 인증서 검증). method: GET|POST|PUT|DELETE. body 가 null 이면 본문 없이 보낸다.
Reply http(uint16_t port, const std::string& method, const std::string& path, const std::string& token = {},
           const json& body = nullptr, const httplib::Headers& extra = {});

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout);

// 127.0.0.1:port 가 TCP 연결을 받는가(수신 소켓이 있는가)
bool listening(uint16_t port);
// 프로세스 pid 가 연 TCP 수신 소켓의 포트(IPv4 · IPv6, 정렬 · 중복 없음)
std::vector<uint16_t> listeningPorts(int pid);

// nvr-server 자식 프로세스. dir 아래에 nvr-server.json · data · logs · server.out 을 둔다.
// 비밀번호 반복 수는 1000 으로 줄이고, 키 저장소는 testKeyStoreConfig(), 주소는 127.0.0.1 · 포트(api_port · media_port ·
// peer_port)는 allocatePort 로 받는다. 개발 판은 --data-dir <dir>/data 로도 데이터 폴더를 준다(판의 기본 데이터 폴더를 쓰지 않는다).
// REST 는 HTTPS 다 — 첫 start 가 testCert 의 서버 인증서를 nvr-server --import-cert 로 넣는다.
class ServerProcess {
 public:
  // extra 는 기본 설정 위에 덮어쓴다(cluster · node 등). 띄우지는 않는다.
  explicit ServerProcess(fs::path dir, const json& extra = json::object());
  ~ServerProcess();

  // 띄우고 REST 가 답할 때까지(60초) 기다린다(증인 — cluster.role=witness — 은 REST 가 없어 노드 간 포트가 열릴 때까지).
  // 못 뜨면 server.out 을 담아 std::runtime_error.
  void start();
  void kill();
  bool running();
  int pid() const { return proc_->pid(); }

  uint16_t apiPort() const { return api_port_; }
  uint16_t mediaPort() const { return media_port_; }
  uint16_t peerPort() const { return peer_port_; }
  std::string url() const { return "https://127.0.0.1:" + std::to_string(api_port_); }
  fs::path dataDir() const { return dir_ / "data"; }
  // 실패하면 "" — response 에 로그인 응답 본문을 둔다.
  std::string login(const std::string& user, const std::string& password, json* response = nullptr);
  // <log.dir>/nvr-server.jsonl 의 JSON 줄
  std::vector<json> logLines() const;
  std::string output() const;
  // 같은 설정 · 데이터 폴더로 nvr-server 를 한 번 돌린다(--import-node-cert · --print-routes 등). 출력은 <dir>/<out_name>.
  // 종료 코드(시간 초과면 -1).
  int command(const std::vector<std::string>& args, const std::string& out_name);

 private:
  // --config(· 개발 판의 --data-dir) — start 와 --import-cert 가 같은 데이터 폴더를 보게 한곳에서 만든다.
  std::vector<std::string> baseArgs() const;

  fs::path dir_;
  uint16_t api_port_, media_port_, peer_port_;
  bool witness_ = false;  // cluster.role=witness — 노드 간 포트 하나만 연다
  std::unique_ptr<nvr::test::Process> proc_;
};

// Media 프로토콜 클라이언트(TLS — testCert 를 믿는다) — 받은 메시지를 Decoder 로 잘라 쌓는다. 스트림은 io 스레드에서만 만진다
// (ssl::stream 은 읽기 · 쓰기를 두 스레드에서 동시에 부를 수 없다).
class MediaClient {
 public:
  explicit MediaClient(uint16_t port);
  ~MediaClient();

  void send(proto::MsgType t, const json& j = nullptr);
  // 아직 꺼내지 않은 메시지 가운데 pred 에 맞는 첫 것(그 앞의 것은 버린다)
  std::optional<proto::Message> next(const std::function<bool(const proto::Message&)>& pred,
                                     std::chrono::milliseconds timeout = 10s);
  // HELLO → HELLO_OK
  bool hello(const std::string& token);
  // stream_id 에 대한 ERROR 의 code(없으면 "")
  std::string errorCode(uint32_t stream_id, std::chrono::milliseconds timeout = 10s);

 private:
  void read();

  asio::io_context io_;
  asio::ssl::context ctx_;
  asio::ssl::stream<asio::ip::tcp::socket> s_;
  std::vector<uint8_t> buf_ = std::vector<uint8_t>(64 * 1024);
  proto::Decoder dec_;
  asio::executor_work_guard<asio::io_context::executor_type> work_ = asio::make_work_guard(io_);
  std::thread io_thread_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<proto::Message> q_;
  bool eof_ = false;
};

// FRAME 메시지 해석 — 라이브 FRAME 의 시각 확장(rx_us · tx_us)도 벗겨 낸다.
struct FrameInfo {
  int64_t ts_us = 0;
  uint32_t flags = 0;
  nvr::Codec codec = nvr::Codec::Unknown;
  bool key() const { return flags & proto::kFrameKey; }
};
std::optional<FrameInfo> frameOf(const proto::Message& m);

// 재생 하위 stream_id(PRD R13.3): 0x80000000 + 부모 × 16 + 카메라 순번
inline uint32_t playbackSubId(uint32_t parent, uint32_t index = 0) { return 0x80000000u + parent * 16 + index; }

inline bool isType(const proto::Message& m, proto::MsgType t, uint32_t stream_id) {
  return m.header.type == t && m.header.stream_id == stream_id;
}

}  // namespace itest
