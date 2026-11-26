#include "server_env.h"

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#ifdef _WIN32
// httplib(winsock2) 뒤에 온다 — server_env.h 가 먼저 넣는다.
#include <iphlpapi.h>
#endif

#include <algorithm>
#include <csignal>
#include <ctime>
#include <fstream>
#include <future>
#include <sstream>
#include <stdexcept>

#include "nvrcore/edition.h"

namespace itest {

namespace {

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

}  // namespace

// 통합 시험은 nvr-server 와 같은 OpenSSL(httplib 이 링크한다)로 인증서를 직접 만든다.
const TestCert& testCert() {
  static nvr::test::TempDir dir;
  static const TestCert tc = [] {
    TestCert out{dir.path() / "server.pem", dir.path() / "server.key"};
    EVP_PKEY* key = EVP_EC_gen("P-256");
    X509* x = X509_new();
    bool ok = key && x && X509_set_version(x, 2) == 1;
    ok = ok && ASN1_INTEGER_set(X509_get_serialNumber(x), static_cast<long>(time(nullptr))) == 1;
    // 시계 차이에 흔들리지 않게 하루 전부터 30일.
    ok = ok && X509_gmtime_adj(X509_getm_notBefore(x), -86400) && X509_gmtime_adj(X509_getm_notAfter(x), 30L * 86400);
    ok = ok && X509_set_pubkey(x, key) == 1;
    X509_NAME* name = ok ? X509_get_subject_name(x) : nullptr;
    ok = ok && X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                          reinterpret_cast<const unsigned char*>("localhost"), -1, -1, 0) == 1;
    ok = ok && X509_set_issuer_name(x, name) == 1;
    if (ok) {
      X509V3_CTX ctx;
      X509V3_set_ctx_nodb(&ctx);
      X509V3_set_ctx(&ctx, x, x, nullptr, nullptr, 0);
      X509_EXTENSION* san = X509V3_EXT_conf_nid(nullptr, &ctx, NID_subject_alt_name, "DNS:localhost,IP:127.0.0.1");
      ok = san && X509_add_ext(x, san, -1) == 1;
      X509_EXTENSION_free(san);
    }
    ok = ok && X509_sign(x, key, EVP_sha256()) > 0;
    if (ok) {
      BIO* c = BIO_new_file(nvr::test::utf8Path(out.cert).c_str(), "wb");
      BIO* k = BIO_new_file(nvr::test::utf8Path(out.key).c_str(), "wb");
      ok = c && k && PEM_write_bio_X509(c, x) == 1 &&
           PEM_write_bio_PrivateKey(k, key, nullptr, nullptr, 0, nullptr, nullptr) == 1;
      BIO_free(c);
      BIO_free(k);
    }
    X509_free(x);
    EVP_PKEY_free(key);
    if (!ok) throw std::runtime_error("시험 인증서를 만들지 못했다");
    return out;
  }();
  return tc;
}

Reply http(uint16_t port, const std::string& method, const std::string& path, const std::string& token,
           const json& body, const httplib::Headers& extra) {
#ifndef _WIN32
  // 서버가 먼저 끊은 TLS 연결에 close_notify 를 쓰면(OpenSSL 은 MSG_NOSIGNAL 없이 write) 시험 프로세스가 SIGPIPE 로 죽는다.
  static const bool sigpipe_ignored = (std::signal(SIGPIPE, SIG_IGN), true);
  (void)sigpipe_ignored;
#endif
  static const std::string ca = readAll(testCert().cert);
  httplib::SSLClient cli("127.0.0.1", port);
  cli.load_ca_cert_store(ca.data(), ca.size());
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

bool listening(uint16_t port) {
  asio::io_context io;
  asio::ip::tcp::socket s(io);
  asio::error_code ec;
  s.connect({asio::ip::make_address("127.0.0.1"), port}, ec);
  return !ec;
}

#ifdef _WIN32
namespace {
template <typename Table>
void addListeners(ULONG family, int pid, std::vector<uint16_t>& out) {
  ULONG size = 0;
  std::vector<uint8_t> buf;
  DWORD rc = ERROR_INSUFFICIENT_BUFFER;
  while (rc == ERROR_INSUFFICIENT_BUFFER) {  // 그 사이에 표가 커질 수 있다
    buf.resize(size);
    rc = GetExtendedTcpTable(buf.empty() ? nullptr : buf.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
  }
  if (rc != NO_ERROR) throw std::runtime_error("GetExtendedTcpTable 실패: " + std::to_string(rc));
  const auto* t = reinterpret_cast<const Table*>(buf.data());
  for (DWORD i = 0; i < t->dwNumEntries; ++i)
    if (t->table[i].dwOwningPid == static_cast<DWORD>(pid)) out.push_back(ntohs(static_cast<u_short>(t->table[i].dwLocalPort)));
}
}  // namespace

std::vector<uint16_t> listeningPorts(int pid) {
  std::vector<uint16_t> out;
  addListeners<MIB_TCPTABLE_OWNER_PID>(AF_INET, pid, out);
  addListeners<MIB_TCP6TABLE_OWNER_PID>(AF_INET6, pid, out);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}
#else
std::vector<uint16_t> listeningPorts(int pid) {
  const fs::path proc = fs::path("/proc") / std::to_string(pid);
  std::vector<std::string> inodes;  // 이 프로세스가 연 소켓
  for (const auto& e : fs::directory_iterator(proc / "fd")) {
    std::error_code ec;
    const std::string to = fs::read_symlink(e.path(), ec).string();
    if (!ec && to.rfind("socket:[", 0) == 0) inodes.push_back(to.substr(8, to.size() - 9));
  }
  std::vector<uint16_t> out;
  for (const char* table : {"tcp", "tcp6"}) {
    std::istringstream in(readAll(proc / "net" / table));
    std::string line;
    std::getline(in, line);  // 머리줄
    while (std::getline(in, line)) {
      // sl local remote st tx:rx tr:when retrnsmt uid timeout inode — 상태 0A 가 LISTEN
      std::istringstream f(line);
      std::string sl, local, remote, st, txrx, tr, retr, uid, timeout, inode;
      if (!(f >> sl >> local >> remote >> st >> txrx >> tr >> retr >> uid >> timeout >> inode) || st != "0A") continue;
      if (std::find(inodes.begin(), inodes.end(), inode) == inodes.end()) continue;
      out.push_back(static_cast<uint16_t>(std::stoul(local.substr(local.rfind(':') + 1), nullptr, 16)));
    }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}
#endif

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout) {
  const auto end = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < end) {
    if (pred()) return true;
    std::this_thread::sleep_for(100ms);
  }
  return pred();
}

// ---------------------------------------------------------------- ServerProcess

json testKeyStoreConfig() {
#ifdef NVR_INSECURE_DEV
  return {{"test_mode", true}, {"key_store", {{"provider", "test-passphrase"}, {"test_passphrase", kTestPassphrase}}}};
#else
  return json::object();
#endif
}

ServerProcess::ServerProcess(fs::path dir, const json& extra)
    : dir_(std::move(dir)),
      api_port_(nvr::test::allocatePort()),
      media_port_(nvr::test::allocatePort()),
      peer_port_(nvr::test::allocatePort()) {
  fs::create_directories(dir_);
  // data_dir 는 상대 경로로 두어 "설정 파일 폴더 기준" 해석도 함께 본다(log.dir 도 상대 경로다). 개발 판은 실행 인자
  // --data-dir 로 같은 폴더를 한 번 더 준다 — 설정 해석이 어떻게 바뀌어도 판의 기본 데이터 폴더로 새지 않게.
  // 포트 셋(REST · Media · 노드 간)은 모두 슬롯 블록 포트다 — 주지 않으면 판의 기본 포트라 동시 실행이 부딪친다.
  json cfg = {{"data_dir", "data"},
              {"bind", "127.0.0.1"},
              {"api_port", api_port_},
              {"media_port", media_port_},
              {"peer_port", peer_port_},
              {"log", {{"dir", "data/logs"}, {"level", "info"}}},
              {"password_iterations", 1000},
              {"bootstrap_admin_password", kAdminPw},
              {"bootstrap", {{"admin_username", kAdminUser}}},
              {"live_linger_s", 2}};
  cfg.update(testKeyStoreConfig());
  // 시험 카메라(mediamtx · 가짜 ONVIF)는 루프백에 뜬다 — 카메라 검색 범위(R15)는 루프백을 늘 거부하므로 개발 판의 시험 설정으로 연다.
  if (nvr::Edition::current().isDev()) cfg["onvif"] = {{"discovery", {{"allow_loopback", true}}}};
  cfg.update(extra);
  // 이중화 시험은 서로의 주소를 미리 알아야 하므로 포트를 extra 로 줄 수 있다.
  api_port_ = cfg["api_port"].get<uint16_t>();
  media_port_ = cfg["media_port"].get<uint16_t>();
  peer_port_ = cfg["peer_port"].get<uint16_t>();
  witness_ = cfg.contains("cluster") && cfg["cluster"].value("role", "") == "witness";
  std::ofstream(dir_ / "nvr-server.json", std::ios::binary) << cfg.dump(2);
}

ServerProcess::~ServerProcess() { kill(); }

std::vector<std::string> ServerProcess::baseArgs() const {
  std::vector<std::string> a = {"--config", nvr::test::utf8Path(dir_ / "nvr-server.json")};
  // 설치판은 --data-dir 를 받지 않는다(설정 파일만) — 그때는 설정 파일의 data_dir 만으로 시험 폴더를 쓴다.
  if (nvr::Edition::current().isDev()) a.insert(a.end(), {"--data-dir", nvr::test::utf8Path(dataDir())});
  return a;
}

void ServerProcess::start() {
  // REST 는 TLS 로만 열린다 — 첫 기동 전에 시험 서버 인증서를 운영과 같은 길(--import-cert, KEK 로 감쌈)로 넣는다.
  if (!fs::exists(dataDir() / "tls" / "active.pem")) {
    const auto& tc = testCert();
    std::vector<std::string> args = baseArgs();
    args.insert(args.end(), {"--import-cert", nvr::test::utf8Path(tc.cert), "--key", nvr::test::utf8Path(tc.key)});
    nvr::test::Process imp(fs::path(NVR_SERVER_EXE), args, dir_ / "import-cert.out",
                           {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}});  // 로컬 관리 명령(개발 판만 따른다)
    const auto rc = imp.wait(120000);
    if (rc != 0) throw std::runtime_error("nvr-server --import-cert 실패:\n" + readAll(dir_ / "import-cert.out"));
  }
  proc_ = std::make_unique<nvr::test::Process>(fs::path(NVR_SERVER_EXE), baseArgs(), dir_ / "server.out");
  // 토큰 없이 health 를 물어 401 이 오면 REST 가 떠 있는 것이다. 다른 빌드와 겹친 PC 에서는 기동이 늦어지므로
  // 넉넉히 기다린다 — 상한은 실패를 알리는 데만 쓰인다.
  const bool up = waitUntil(
      [&] {
        return !proc_->running() ||
               (witness_ ? listening(peer_port_) : http(api_port_, "GET", "/api/v1/system/health").status == 401);
      },
      60s);
  if (!up || !proc_->running()) throw std::runtime_error("nvr-server 가 뜨지 않았다:\n" + output());
  // 1판 방식으로 keys/kek.bin 을 다른 노드에 복사하는 시험(cluster_test 의 startPair)이 아직 있다. 서버는 이제 노드마다
  // 자기 KEK(kek-<id>.bin)를 만들고 kek.bin 은 쓰지도 읽지도 않으므로(PRD R1.5), 복사가 실패하지 않게 활성 KEK 파일
  // 사본만 둔다. 그 시험이 복사를 지우면 이 블록도 지운다.
  const fs::path kek_bin = dataDir() / "keys" / "kek.bin";
  std::error_code ec;
  if (!fs::exists(kek_bin))
    for (const auto& e : fs::directory_iterator(dataDir() / "keys", ec))
      if (const auto n = e.path().filename().string(); n.rfind("kek-", 0) == 0 && e.path().extension() == ".bin") {
        fs::copy_file(e.path(), kek_bin, ec);
        break;
      }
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

std::string ServerProcess::output() const { return readAll(dir_ / "server.out"); }

int ServerProcess::command(const std::vector<std::string>& args, const std::string& out_name) {
  std::vector<std::string> a = baseArgs();
  a.insert(a.end(), args.begin(), args.end());
  // 로컬 관리 명령(--import-node-cert 등)의 OS 관리자 확인을 시험에서만 통과시킨다(개발 판만 따른다).
  nvr::test::Process p(fs::path(NVR_SERVER_EXE), a, dir_ / out_name, {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}});
  return p.wait(120000).value_or(-1);
}

// ---------------------------------------------------------------- MediaClient

namespace {
asio::ssl::context trustTestCert() {
  asio::ssl::context c(asio::ssl::context::tls_client);
  c.set_verify_mode(asio::ssl::verify_peer);
  c.load_verify_file(nvr::test::utf8Path(testCert().cert));
  return c;
}
}  // namespace

MediaClient::MediaClient(uint16_t port) : ctx_(trustTestCert()), s_(io_, ctx_) {
  s_.set_verify_callback(asio::ssl::host_name_verification("127.0.0.1"));
  s_.next_layer().connect({asio::ip::make_address("127.0.0.1"), port});
  s_.handshake(asio::ssl::stream_base::client);
  read();
  io_thread_ = std::thread([this] { io_.run(); });
}

MediaClient::~MediaClient() {
  asio::post(io_, [this] {
    asio::error_code ec;
    s_.next_layer().shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    s_.next_layer().close(ec);
    work_.reset();
  });
  if (io_thread_.joinable()) io_thread_.join();
}

void MediaClient::send(proto::MsgType t, const json& j) {
  auto b = std::make_shared<std::vector<uint8_t>>(j.is_null() ? proto::encode(t, 0, {}) : proto::encodeJson(t, 0, j));
  std::promise<asio::error_code> done;
  asio::post(io_, [&] {
    asio::async_write(s_, asio::buffer(*b), [b, &done](asio::error_code ec, size_t) { done.set_value(ec); });
  });
  if (auto ec = done.get_future().get()) throw asio::system_error(ec);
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

void MediaClient::read() {
  s_.async_read_some(asio::buffer(buf_), [this](asio::error_code ec, size_t n) {
    std::lock_guard lk(mu_);
    if (ec) {
      eof_ = true;
      cv_.notify_all();
      return;
    }
    dec_.feed(buf_.data(), n);
    while (auto m = dec_.next()) q_.push_back(std::move(*m));
    cv_.notify_all();
    read();
  });
}

std::optional<FrameInfo> frameOf(const proto::Message& m) {
  if (m.header.type != proto::MsgType::Frame) return std::nullopt;
  auto d = proto::decodeFrame(m.header, m.payload);
  if (!d) return std::nullopt;
  return FrameInfo{d->first.ts_us, d->first.frame_flags, d->first.codec};
}

}  // namespace itest
