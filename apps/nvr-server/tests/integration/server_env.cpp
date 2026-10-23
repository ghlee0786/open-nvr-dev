#include "server_env.h"

#include <fstream>
#include <sstream>
#include <stdexcept>

#include "media/media_server.h"

namespace itest {

Reply http(uint16_t port, const std::string& method, const std::string& path, const std::string& token,
           const json& body, const httplib::Headers& extra) {
  httplib::Client cli("127.0.0.1", port);
  cli.set_connection_timeout(5);
  cli.set_read_timeout(15);
  httplib::Headers h = extra;
  if (!token.empty()) h.emplace("Authorization", "Bearer " + token);
  const std::string b = body.is_null() ? std::string() : body.dump();
  httplib::Result r;
  if (method == "GET")
    r = cli.Get(path, h);
  else if (method == "POST")
    r = cli.Post(path, h, b, "application/json");
  else if (method == "PUT")
    r = cli.Put(path, h, b, "application/json");
  else
    r = cli.Delete(path, h);
  Reply out;
  if (!r) return out;
  out.status = r->status;
  out.body = json::parse(r->body, nullptr, false);
  return out;
}

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout) {
  const auto end = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < end) {
    if (pred()) return true;
    std::this_thread::sleep_for(100ms);
  }
  return pred();
}

// ---------------------------------------------------------------- ServerProcess

ServerProcess::ServerProcess(fs::path dir, const json& extra)
    : dir_(std::move(dir)), api_port_(nvr::test::allocatePort()), media_port_(nvr::test::allocatePort()) {
  fs::create_directories(dir_);
  // data_dir 는 상대 경로로 두어 "설정 파일 폴더 기준" 해석도 함께 본다.
  json cfg = {{"data_dir", "data"},
              {"bind", "127.0.0.1"},
              {"api_port", api_port_},
              {"media_port", media_port_},
              {"log", {{"dir", "data/logs"}, {"level", "info"}}},
              {"kek_passphrase", "시험 패스프레이즈"},
              {"kek_iterations", 1000},
              {"password_iterations", 1000},
              {"bootstrap_admin_password", kAdminPw},
              {"live_linger_s", 2}};
  cfg.update(extra);
  // 이중화 시험은 서로의 주소를 미리 알아야 하므로 포트를 extra 로 줄 수 있다.
  api_port_ = cfg["api_port"].get<uint16_t>();
  media_port_ = cfg["media_port"].get<uint16_t>();
  std::ofstream(dir_ / "nvr-server.json", std::ios::binary) << cfg.dump(2);
}

ServerProcess::~ServerProcess() { kill(); }

void ServerProcess::start() {
  proc_ = std::make_unique<nvr::test::Process>(fs::path(NVR_SERVER_EXE),
                                               std::vector<std::string>{"--config", nvr::test::utf8Path(dir_ / "nvr-server.json")},
                                               dir_ / "server.out");
  // 토큰 없이 health 를 물어 401 이 오면 REST 가 떠 있는 것이다. 다른 빌드와 겹친 PC 에서는 기동이 늦어지므로
  // 넉넉히 기다린다 — 상한은 실패를 알리는 데만 쓰인다.
  const bool up = waitUntil(
      [&] { return !proc_->running() || http(api_port_, "GET", "/api/v1/system/health").status == 401; }, 60s);
  if (!up || !proc_->running()) throw std::runtime_error("nvr-server 가 뜨지 않았다:\n" + output());
}

void ServerProcess::kill() {
  if (proc_) proc_->kill();
}

bool ServerProcess::running() { return proc_ && proc_->running(); }

std::string ServerProcess::login(const std::string& user, const std::string& password, json* response) {
  auto r = http(api_port_, "POST", "/api/v1/auth/login", {}, {{"user", user}, {"password", password}});
  if (response) *response = r.body;
  return r.status == 200 ? r.body.value("token", "") : "";
}

std::vector<json> ServerProcess::logLines() const {
  std::ifstream in(dataDir() / "logs" / "nvr-server.jsonl");
  std::vector<json> out;
  std::string line;
  while (std::getline(in, line)) {
    auto j = json::parse(line, nullptr, false);
    if (!j.is_discarded()) out.push_back(std::move(j));
  }
  return out;
}

std::string ServerProcess::output() const {
  std::ifstream in(dir_ / "server.out", std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// ---------------------------------------------------------------- MediaClient

MediaClient::MediaClient(uint16_t port) : sock_(io_) {
  sock_.connect({asio::ip::make_address("127.0.0.1"), port});
  reader_ = std::thread([this] { loop(); });
}

MediaClient::~MediaClient() {
  asio::error_code ec;
  sock_.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
  sock_.close(ec);
  if (reader_.joinable()) reader_.join();
}

void MediaClient::send(proto::MsgType t, const json& j) {
  auto b = j.is_null() ? proto::encode(t, 0, {}) : proto::encodeJson(t, 0, j);
  asio::write(sock_, asio::buffer(b));
}

std::optional<proto::Message> MediaClient::next(const std::function<bool(const proto::Message&)>& pred,
                                                std::chrono::milliseconds timeout) {
  std::unique_lock lk(mu_);
  std::optional<proto::Message> out;
  cv_.wait_for(lk, timeout, [&] {
    while (!q_.empty()) {
      auto m = std::move(q_.front());
      q_.pop_front();
      if (pred(m)) {
        out = std::move(m);
        return true;
      }
    }
    return eof_;
  });
  return out;
}

bool MediaClient::hello(const std::string& token) {
  send(proto::MsgType::Hello, {{"token", token}, {"client", "nvr-itest/0.1"}});
  auto m = next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::HelloOk || m.header.type == proto::MsgType::Error;
  });
  return m && m->header.type == proto::MsgType::HelloOk;
}

std::string MediaClient::errorCode(uint32_t stream_id, std::chrono::milliseconds timeout) {
  auto m = next(
      [stream_id](const proto::Message& m) {
        return m.header.type == proto::MsgType::Error && m.json().value("stream_id", 0u) == stream_id;
      },
      timeout);
  return m ? m->json().value("code", "") : "";
}

void MediaClient::loop() {
  std::vector<uint8_t> buf(64 * 1024);
  proto::Decoder dec;
  for (;;) {
    asio::error_code ec;
    const size_t n = sock_.read_some(asio::buffer(buf), ec);
    std::lock_guard lk(mu_);
    if (ec) {
      eof_ = true;
      cv_.notify_all();
      return;
    }
    dec.feed(buf.data(), n);
    while (auto m = dec.next()) q_.push_back(std::move(*m));
    cv_.notify_all();
  }
}

std::optional<FrameInfo> frameOf(const proto::Message& m) {
  if (m.header.type != proto::MsgType::Frame) return std::nullopt;
  auto d = nvr::server::media::decodeFrameMessage(m);
  if (!d) return std::nullopt;
  return FrameInfo{d->meta.ts_us, d->meta.frame_flags, d->meta.codec};
}

}  // namespace itest
