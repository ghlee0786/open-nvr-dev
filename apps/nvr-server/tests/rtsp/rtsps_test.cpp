// RTSPS(RTSP over TLS) · 인증 방식 정책 시험(V10): TLS 가짜 카메라로 tofu 학습 · 지문 고정 · 지문 바뀜 거부 · ca 검증,
// 인증 구성의 평문 rtsp:// 거부 · Digest MD5 거부 · Digest SHA-256 성공을 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <asio.hpp>
#include <asio/ssl.hpp>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <nvrtls/test_pki.h>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"
#include "rtsp/auth.h"
#include "rtsp/rtsp_client.h"
#include "rtsp/rtsp_message.h"
#include "support/test_support.h"

using namespace nvr::server::rtsp;
using namespace std::chrono_literals;
using asio::ip::tcp;
namespace tpki = nvr::tls::testing;

namespace {

const std::string kSdp =
    "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=x\r\nt=0 0\r\nm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\n"
    "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1; sprop-parameter-sets=Z0LAH4xoBQBbsBAeEQjU,aM48gA==\r\n";

std::string response(const RtspMessage& req, const std::string& status, const std::string& headers = {},
                     const std::string& body = {}) {
  std::string r = "RTSP/1.0 " + status + "\r\nCSeq: " + std::to_string(req.cseq()) + "\r\n" + headers;
  if (!body.empty()) r += "Content-Type: application/sdp\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
  return r + "\r\n" + body;
}

std::string interleaved(uint16_t seq, uint32_t ts, bool marker, const std::vector<uint8_t>& pl) {
  std::string rtp = {static_cast<char>(0x80),     static_cast<char>((marker ? 0x80 : 0) | 96),
                     static_cast<char>(seq >> 8), static_cast<char>(seq & 0xFF),
                     static_cast<char>(ts >> 24), static_cast<char>(ts >> 16),
                     static_cast<char>(ts >> 8),  static_cast<char>(ts),
                     0, 0, 0, 1};
  rtp.append(pl.begin(), pl.end());
  return std::string{'$', 0, static_cast<char>(rtp.size() >> 8), static_cast<char>(rtp.size() & 0xFF)} + rtp;
}

// H.264 키프레임(SPS · PPS · IDR) + P 프레임 29개 + 다음 키프레임
std::string h264Gop() {
  auto unb64 = [](const char* s) { return *nvr::base64Decode(s); };
  std::string out;
  uint16_t seq = 0;
  for (uint32_t i = 0; i <= 30; ++i) {
    const uint32_t ts = i * 3000;
    if (i % 30 == 0) {
      out += interleaved(seq++, ts, false, unb64("Z0LAH4xoBQBbsBAeEQjU"));
      out += interleaved(seq++, ts, false, unb64("aM48gA=="));
      out += interleaved(seq++, ts, true, {0x65, 0x88, 0x84, 0x00, 0x10});
    } else {
      out += interleaved(seq++, ts, true, {0x41, 0x9A, 0x02, 0x04});
    }
  }
  return out;
}

std::string sha256Hex(std::string_view s) {
  uint8_t d[32];
  if (kc_sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), d) != KC_OK) return {};
  return nvr::hexEncode(d);
}

// Authorization: Digest a="b", c=d … → {a: b, c: d}
std::map<std::string, std::string> authParams(std::string h) {
  std::map<std::string, std::string> out;
  size_t i = h.find(' ');
  while (i != std::string::npos && i < h.size()) {
    while (i < h.size() && (h[i] == ' ' || h[i] == ',')) ++i;
    size_t eq = h.find('=', i);
    if (eq == std::string::npos) break;
    std::string k = h.substr(i, eq - i), v;
    i = eq + 1;
    if (i < h.size() && h[i] == '"') {
      size_t e = h.find('"', i + 1);
      v = h.substr(i + 1, e - i - 1);
      i = e + 1;
    } else {
      size_t e = h.find(',', i);
      v = h.substr(i, e == std::string::npos ? std::string::npos : e - i);
      i = e;
    }
    out[k] = v;
  }
  return out;
}

struct ServerOptions {
  bool tls = true;
  // 비면 인증 없음. 아니면 이 알고리즘들로 Digest challenge 를 준다("MD5" · "SHA-256").
  std::vector<std::string> digest;
  std::string user = "cam", password = "s3cret";
};

// 연결마다 스레드 하나로 각본대로 답하는 RTSP(S) 서버. 받은 요청의 메서드를 남긴다.
class FakeCamera {
 public:
  FakeCamera(const tpki::Pki& pki, ServerOptions opts) : opts_(std::move(opts)) {
    if (opts_.tls) provider_ = nvr::tls::TlsProvider::create(tpki::loadConfig(pki.server));
    acc_.open(tcp::v4());
    acc_.bind({asio::ip::make_address_v4("127.0.0.1"), 0});
    acc_.listen();
    th_ = std::thread([this] { acceptLoop(); });
  }
  ~FakeCamera() {
    // 막혀 있는 accept 를 빈 연결 하나로 깨운다(닫기만으로는 플랫폼에 따라 깨어나지 않는다).
    stopping_ = true;
    {
      asio::io_context io;
      tcp::socket s(io);
      std::error_code ec;
      s.connect(acc_.local_endpoint(), ec);
    }
    th_.join();
    for (auto& t : conns_) t.join();
  }
  std::string url(const std::string& host = "127.0.0.1") const {
    return std::string(opts_.tls ? "rtsps://" : "rtsp://") + host + ":" + std::to_string(acc_.local_endpoint().port()) + "/s";
  }
  std::vector<std::string> log() {
    std::lock_guard lk(mu_);
    return log_;
  }

 private:
  void acceptLoop() {
    while (!stopping_) {
      std::error_code ec;
      tcp::socket s(io_);
      acc_.accept(s, ec);
      if (ec || stopping_) return;
      conns_.emplace_back([this, s = std::move(s)]() mutable { serve(std::move(s)); });
    }
  }

  template <class Stream>
  void session(Stream& st) {
    StreamParser parser;
    for (;;) {
      auto buf = parser.prepare(4096);
      std::error_code ec;
      size_t n = st.read_some(asio::buffer(buf.data(), buf.size()), ec);
      if (ec) return;
      parser.commit(n);
      for (auto item = parser.next(); item != StreamParser::Item::NeedMore; item = parser.next()) {
        if (item == StreamParser::Item::Error) return;
        if (item != StreamParser::Item::Message) continue;
        const RtspMessage& m = parser.message();
        {
          std::lock_guard lk(mu_);
          log_.push_back(m.method);
        }
        std::string out = respond(m);
        asio::write(st, asio::buffer(out), ec);
        if (ec) return;
      }
    }
  }

  void serve(tcp::socket s) {
    if (!opts_.tls) return session(s);
    asio::ssl::stream<tcp::socket> st(std::move(s), provider_->asioServerContext());
    std::error_code ec;
    st.handshake(asio::ssl::stream_base::server, ec);
    if (!ec) session(st);
  }

  bool authorized(const RtspMessage& m) {
    if (opts_.digest.empty()) return true;
    auto h = m.header("Authorization");
    if (h.rfind("Digest ", 0) != 0) return false;
    auto p = authParams(h);
    const std::string alg = p.count("algorithm") ? p["algorithm"] : "MD5";
    if (std::find(opts_.digest.begin(), opts_.digest.end(), alg) == opts_.digest.end()) return false;
    HashHex hash = alg == "SHA-256" ? HashHex(sha256Hex) : HashHex([](std::string_view s) { return nvr::md5Hex(s); });
    return p["response"] == digestResponse(hash, opts_.user, "cam", opts_.password, m.method, p["uri"], "n0nce",
                                           p["qop"], p["nc"], p["cnonce"]);
  }

  std::string respond(const RtspMessage& m) {
    if (m.method == "OPTIONS") return response(m, "200 OK", "Public: OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER\r\n");
    if (m.method == "DESCRIBE") {
      if (!authorized(m)) {
        std::string h;
        for (const auto& a : opts_.digest)
          h += "WWW-Authenticate: Digest realm=\"cam\", nonce=\"n0nce\", qop=\"auth\", algorithm=" + a + "\r\n";
        return response(m, "401 Unauthorized", h);
      }
      return response(m, "200 OK", {}, kSdp);
    }
    if (m.method == "SETUP")
      return response(m, "200 OK", "Session: abc;timeout=60\r\nTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n");
    if (m.method == "PLAY") return response(m, "200 OK", "Session: abc\r\n") + h264Gop();
    return response(m, "200 OK", "Session: abc\r\n");
  }

  ServerOptions opts_;
  std::shared_ptr<nvr::tls::TlsProvider> provider_;
  asio::io_context io_;
  tcp::acceptor acc_{io_};
  std::atomic<bool> stopping_{false};
  std::thread th_;
  std::vector<std::thread> conns_;
  std::mutex mu_;
  std::vector<std::string> log_;
};

struct Client {
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work = asio::make_work_guard(io);
  std::mutex mu;
  std::condition_variable cv;
  std::vector<StageEvent> stages;
  std::optional<std::pair<std::string, std::string>> closed;
  std::optional<std::string> mismatch, learned;
  std::optional<std::pair<std::string, std::string>> auth;
  int frames = 0;
  std::unique_ptr<RtspClient> client;
  std::thread th;

  explicit Client(RtspOptions o) {
    o.tls.on_learn = [this](const std::string& fp) {
      std::lock_guard lk(mu);
      learned = fp;
    };
    o.sha256_hex = sha256Hex;
    client = std::make_unique<RtspClient>(io, std::move(o));
    client->on_stage = [this](const StageEvent& e) { add([&] { stages.push_back(e); }); };
    client->on_closed = [this](const std::string& c, const std::string& d) { add([&] { closed.emplace(c, d); }); };
    client->on_frame = [this](nvr::Frame&&) { add([&] { ++frames; }); };
    client->on_identity_mismatch = [this](const std::string& fp) { add([&] { mismatch = fp; }); };
    client->on_auth = [this](const std::string& s, const std::string& a) { add([&] { auth.emplace(s, a); }); };
    client->start();
    th = std::thread([this] { io.run(); });
  }
  ~Client() {
    client.reset();
    work.reset();
    io.stop();
    th.join();
  }
  template <class F>
  void add(F&& f) {
    {
      std::lock_guard lk(mu);
      f();
    }
    cv.notify_all();
  }
  bool waitFrames(int n) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, 30s, [&] { return closed || frames >= n; }) && !closed;
  }
  bool waitClosed() {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, 30s, [&] { return closed.has_value(); });
  }
  const StageEvent* find(Stage s) {
    for (const auto& e : stages)
      if (e.stage == s) return &e;
    return nullptr;
  }
};

class Rtsps : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    ASSERT_EQ(kc_init(), KC_OK);
    dir_ = new nvr::test::TempDir();
    pki_ = new tpki::Pki(tpki::makePki(dir_->path() / "pki"));
    other_ = new tpki::Pki(tpki::makePki(dir_->path() / "other"));
  }
  static void TearDownTestSuite() {
    delete other_;
    delete pki_;
    delete dir_;
  }
  // 서버 인증서(끝 인증서) DER 의 SHA-256 — 판정이 비교하는 지문
  static std::string serverFingerprint() {
    std::ifstream f(pki_->server.cert, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string pem = ss.str();
    BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    X509* x = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
    unsigned char md[32];
    unsigned int len = 0;
    X509_digest(x, EVP_sha256(), md, &len);
    X509_free(x);
    BIO_free(bio);
    return nvr::hexEncode(std::span<const uint8_t>(md, len));
  }
  static std::string caPem(const tpki::Pki& p) {
    std::ifstream f(p.ca_cert, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
  }

  static nvr::test::TempDir* dir_;
  static tpki::Pki* pki_;
  static tpki::Pki* other_;
};
nvr::test::TempDir* Rtsps::dir_ = nullptr;
tpki::Pki* Rtsps::pki_ = nullptr;
tpki::Pki* Rtsps::other_ = nullptr;

}  // namespace

// tofu: 첫 연결은 지문을 배우고(on_learn) 받아 스트림까지 간다 — RTP 는 interleaved(TCP)로만.
TEST_F(Rtsps, TofuLearnsFingerprintAndStreams) {
  FakeCamera cam(*pki_, {});
  RtspOptions o;
  o.url = cam.url();
  o.tcp = false;  // rtsps:// 는 UDP 를 쓰지 않는다
  Client c(o);
  ASSERT_TRUE(c.waitFrames(2)) << (c.closed ? c.closed->second : "");
  std::lock_guard lk(c.mu);
  ASSERT_TRUE(c.learned);
  EXPECT_EQ(*c.learned, serverFingerprint());
  const StageEvent* tls = c.find(Stage::Tls);
  ASSERT_NE(tls, nullptr);
  EXPECT_TRUE(tls->ok);
  EXPECT_NE(tls->detail.find("TLSv1.2"), std::string::npos) << tls->detail;
  EXPECT_FALSE(c.mismatch);
  EXPECT_EQ(cam.log(), (std::vector<std::string>{"OPTIONS", "DESCRIBE", "SETUP", "PLAY"}));
}

// 저장된 지문(tofu 로 배운 값 · pinned)과 같으면 받는다.
TEST_F(Rtsps, PinnedFingerprintMatches) {
  FakeCamera cam(*pki_, {});
  RtspOptions o;
  o.url = cam.url();
  o.tls.trust = "pinned";
  o.tls.fingerprint = serverFingerprint();
  Client c(o);
  ASSERT_TRUE(c.waitFrames(2)) << (c.closed ? c.closed->second : "");
  std::lock_guard lk(c.mu);
  EXPECT_FALSE(c.learned);
}

// 지문이 바뀌었다(다른 인증서) — 요청(자격 증명)을 하나도 보내지 않고 identity 로 끝난다.
TEST_F(Rtsps, ChangedFingerprintIsRejectedBeforeAnyRequest) {
  FakeCamera cam(*pki_, {});
  const std::string stored(64, 'a');
  for (const char* trust : {"tofu", "pinned"}) {
    RtspOptions o;
    o.url = cam.url();
    o.username = "cam";
    o.password = "s3cret";
    o.tls.trust = trust;
    o.tls.fingerprint = stored;
    Client c(o);
    ASSERT_TRUE(c.waitClosed()) << trust;
    std::lock_guard lk(c.mu);
    EXPECT_EQ(c.closed->first, "identity") << trust;
    ASSERT_TRUE(c.mismatch) << trust;
    EXPECT_EQ(*c.mismatch, serverFingerprint());
    EXPECT_FALSE(c.learned);
    EXPECT_EQ(c.frames, 0);
  }
  EXPECT_TRUE(cam.log().empty());
}

// ca: 신뢰 CA 의 인증서 · 호스트 이름이 맞으면 받고, 다른 CA 면 identity 로 거부한다.
TEST_F(Rtsps, CaTrustVerifiesChain) {
  FakeCamera cam(*pki_, {});
  {
    RtspOptions o;
    o.url = cam.url();
    o.tls.trust = "ca";
    o.tls.ca_pem = caPem(*pki_);
    Client c(o);
    ASSERT_TRUE(c.waitFrames(2)) << (c.closed ? c.closed->second : "");
  }
  {
    RtspOptions o;
    o.url = cam.url();
    o.tls.trust = "ca";
    o.tls.ca_pem = caPem(*other_);
    Client c(o);
    ASSERT_TRUE(c.waitClosed());
    std::lock_guard lk(c.mu);
    EXPECT_EQ(c.closed->first, "identity") << c.closed->second;
  }
}

// 인증 구성(require_tls): 평문 rtsp:// 는 연결하지 않는다.
TEST_F(Rtsps, CertifiedRejectsPlainRtsp) {
  FakeCamera cam(*pki_, {.tls = false, .digest = {}});
  RtspOptions o;
  o.url = cam.url();
  o.require_tls = true;
  Client c(o);
  ASSERT_TRUE(c.waitClosed());
  std::lock_guard lk(c.mu);
  EXPECT_EQ(c.closed->first, "unsupported");
  EXPECT_NE(c.closed->second.find("rtsps://"), std::string::npos) << c.closed->second;
  EXPECT_TRUE(cam.log().empty());
}

// 인증 구성(Basic · MD5 끔): Digest MD5 만 주는 카메라는 거부하고, SHA-256 을 주면 그것으로 붙는다(RFC 7616).
TEST_F(Rtsps, CertifiedDigestPolicy) {
  AuthPolicy certified{false, false};
  {
    FakeCamera cam(*pki_, {.digest = {"MD5"}});
    RtspOptions o;
    o.url = cam.url();
    o.username = "cam";
    o.password = "s3cret";
    o.auth_policy = certified;
    Client c(o);
    ASSERT_TRUE(c.waitClosed());
    std::lock_guard lk(c.mu);
    EXPECT_EQ(c.closed->first, "unsupported");
    EXPECT_NE(c.closed->second.find("SHA-256"), std::string::npos) << c.closed->second;
    EXPECT_FALSE(c.auth);
  }
  {
    FakeCamera cam(*pki_, {.digest = {"MD5", "SHA-256"}});
    RtspOptions o;
    o.url = cam.url();
    o.username = "cam";
    o.password = "s3cret";
    o.auth_policy = certified;
    Client c(o);
    ASSERT_TRUE(c.waitFrames(2)) << (c.closed ? c.closed->second : "");
    std::lock_guard lk(c.mu);
    ASSERT_TRUE(c.auth);
    EXPECT_EQ(*c.auth, std::make_pair(std::string("digest"), std::string("SHA-256")));
  }
  // 일반 구성은 MD5 로 붙고, on_auth 로 MD5 를 알린다(수집이 경고 · 감사를 남긴다).
  {
    FakeCamera cam(*pki_, {.tls = false, .digest = {"MD5"}});
    RtspOptions o;
    o.url = cam.url();
    o.username = "cam";
    o.password = "s3cret";
    Client c(o);
    ASSERT_TRUE(c.waitFrames(2)) << (c.closed ? c.closed->second : "");
    std::lock_guard lk(c.mu);
    ASSERT_TRUE(c.auth);
    EXPECT_EQ(c.auth->second, "MD5");
  }
}

TEST(RtspAuthPolicy, ChooseChallengeHonoursPolicy) {
  auto offered = parseChallenges({"Basic realm=\"r\"", "Digest realm=\"r\", nonce=\"n\", algorithm=MD5",
                                  "Digest realm=\"r\", nonce=\"n\", algorithm=SHA-256"});
  EXPECT_EQ(chooseChallenge(offered, true)->algorithm, "SHA-256");  // 일반 구성도 Digest 먼저(R15)
  AuthPolicy certified{false, false};
  auto c = chooseChallenge(offered, true, certified);
  ASSERT_TRUE(c);
  EXPECT_EQ(c->algorithm, "SHA-256");
  EXPECT_FALSE(chooseChallenge(parseChallenges({"Basic realm=\"r\"", "Digest realm=\"r\", nonce=\"n\""}), true, certified));
  EXPECT_FALSE(allowedChallenge(offered[1], certified));
  EXPECT_TRUE(allowedChallenge(offered[2], certified));
}

TEST(CameraTls, FingerprintNormalizeAndJudge) {
  const std::string fp(64, 'a');
  EXPECT_EQ(normalizeFingerprint("AA:" + std::string(62, 'A')), fp);
  EXPECT_EQ(normalizeFingerprint("zz"), "");
  EXPECT_EQ(normalizeFingerprint(std::string(63, 'a')), "");
  EXPECT_TRUE(validTrust("tofu") && validTrust("pinned") && validTrust("ca"));
  EXPECT_FALSE(validTrust("none"));
  CameraTls t;
  std::string learned;
  t.on_learn = [&](const std::string& f) { learned = f; };
  EXPECT_FALSE(judgePeer(t, fp));
  EXPECT_EQ(learned, fp);
  t.fingerprint = fp;
  EXPECT_FALSE(judgePeer(t, fp));
  EXPECT_TRUE(judgePeer(t, std::string(64, 'b')));
  t.trust = "pinned";
  t.fingerprint.clear();
  EXPECT_TRUE(judgePeer(t, fp));  // pinned 인데 지문이 없다
  t.trust = "ca";
  EXPECT_FALSE(judgePeer(t, fp));
}
