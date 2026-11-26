#include "support/test_support.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>

#include <asio.hpp>
#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"
#include "nvrcore/uuid.h"
#include "support/port_slot.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace nvr::test {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

#ifdef _WIN32
constexpr const char* kExeSuffix = ".exe";
#else
constexpr const char* kExeSuffix = "";
#endif

fs::path requireFile(const fs::path& p, const char* what) {
  if (!fs::is_regular_file(p))
    throw std::runtime_error(std::string(what) + " 실행 파일이 없다: " + utf8Path(p) +
                             " — nvr-deps 구성(README '개발 환경')을 확인한다");
  return p;
}

std::string readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string tail(const std::string& s, size_t n = 1500) { return s.size() <= n ? s : s.substr(s.size() - n); }

fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// YAML 큰따옴표 문자열 — JSON 문자열 표기와 호환된다.
std::string yamlQuote(const std::string& s) { return nlohmann::json(s).dump(); }

}  // namespace

// ---------------------------------------------------------------- nvr-deps

std::string utf8Path(const fs::path& p) {
  auto u = p.u8string();
  return std::string(u.begin(), u.end());
}

fs::path findNvrDepsFrom(const std::string& env, const std::vector<fs::path>& roots) {
  std::error_code ec;
  if (!env.empty() && fs::is_directory(fromUtf8(env), ec)) return fromUtf8(env);
  std::string searched;
  for (const auto& root : roots) {
    if (root.empty()) continue;
    fs::path d = fs::absolute(root, ec);
    for (int i = 0; i <= 6; ++i) {
      fs::path cand = d / "nvr-deps";
      searched += "\n  " + cand.string();
      if (fs::is_directory(cand, ec)) return cand;
      if (!d.has_parent_path() || d.parent_path() == d) break;
      d = d.parent_path();
    }
  }
  throw std::runtime_error("nvr-deps 폴더를 찾지 못했다 — 환경 변수 NVR_DEPS 로 위치를 알려 준다(현재 NVR_DEPS=\"" + env +
                           "\"). mediamtx · ffmpeg 가 있어야 시험 카메라를 띄울 수 있다. 찾아본 곳:" + searched);
}

fs::path currentExecutable() {
#ifdef _WIN32
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n < buf.size()) return fs::path(buf.substr(0, n));
    buf.resize(buf.size() * 2);
  }
#else
  std::error_code ec;
  return fs::read_symlink("/proc/self/exe", ec);
#endif
}

fs::path findNvrDeps() {
#ifdef _WIN32
  // getenv 는 ANSI 코드 페이지로 주므로 넓은 문자로 읽어 UTF-8 로 바꾼다.
  const wchar_t* wenv = _wgetenv(L"NVR_DEPS");
  std::string env = wenv ? utf8Path(fs::path(wenv)) : "";
#else
  const char* e = std::getenv("NVR_DEPS");
  std::string env = e ? e : "";
#endif
  std::vector<fs::path> roots;
#ifdef NVR_SOURCE_DIR
  roots.emplace_back(NVR_SOURCE_DIR);
#endif
  roots.push_back(currentExecutable().parent_path());
  return findNvrDepsFrom(env, roots);
}

fs::path mediamtxExe() {
  return requireFile(findNvrDeps() / "mediamtx" / (std::string("mediamtx") + kExeSuffix), "mediamtx");
}

fs::path ffmpegExe() {
  return requireFile(findNvrDeps() / "ffmpeg" / "bin" / (std::string("ffmpeg") + kExeSuffix), "ffmpeg");
}

// ---------------------------------------------------------------- 포트 · 임시 폴더

uint16_t allocatePort() { return slots::processAllocator().take(1); }

uint16_t allocateRtpPortPair() {
  // 블록 안 다음 포트가 홀수일 수 있어 연속 셋을 받아 그 안의 짝수 시작 짝을 쓴다(남는 하나는 버린다).
  const uint16_t first = slots::processAllocator().take(3);
  return static_cast<uint16_t>(first + (first & 1u));
}

TempDir::TempDir() : path_(fs::temp_directory_path() / ("nvr-test-" + nvr::Uuid::generate().str())) {
  fs::create_directories(path_);
}

TempDir::~TempDir() {
#ifndef _WIN32
  // systemd-creds KWK 는 노드마다 /etc/credstore.encrypted/nvr-kwk-<node_id> 에 남는다(R1.5) — 이 폴더의 노드가 만든
  // 자격(keys/kek-*.bin 의 kdf.cred)도 함께 지운다. 옛 공용 nvr-kwk 는 지우지 않는다.
  std::error_code it_ec;
  for (fs::recursive_directory_iterator it(path_, it_ec), end; !it_ec && it != end; it.increment(it_ec)) {
    const auto name = it->path().filename().string();
    if (name.rfind("kek-", 0) != 0 || it->path().extension() != ".bin") continue;
    std::ifstream f(it->path(), std::ios::binary);
    const auto j = nlohmann::json::parse(f, nullptr, false);
    if (!j.is_object() || !j.contains("kdf") || !j["kdf"].is_object() || !j["kdf"].contains("cred")) continue;
    const auto cred = j["kdf"]["cred"].get<std::string>();
    if (cred.rfind("nvr-kwk-", 0) != 0 || cred.find('/') != std::string::npos) continue;
    std::error_code rm_ec;
    fs::remove(fs::path("/etc/credstore.encrypted") / cred, rm_ec);
  }
#endif
  // 방금 끝낸 자식 프로세스가 파일을 잠깐 쥐고 있을 수 있어(Windows) 몇 번 다시 시도한다.
  for (int i = 0; i < 50; ++i) {
    std::error_code ec;
    fs::remove_all(path_, ec);
    if (!ec) return;
    std::this_thread::sleep_for(100ms);
  }
}

// ---------------------------------------------------------------- RTSP DESCRIBE

namespace {

// WWW-Authenticate 헤더들(소문자로 바꾼 head 에서 찾고 값은 원문에서 뽑는다)에서 Authorization 값을 만든다.
// Digest(MD5)를 먼저, 없으면 Basic. 둘 다 없으면 "".
std::string describeAuthorization(const std::string& head, const std::string& url, const std::string& user,
                                  const std::string& password) {
  std::string lower = head;
  for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  auto param = [](const std::string& line, const std::string& key) {
    auto p = line.find(key + "=\"");
    if (p == std::string::npos) return std::string();
    p += key.size() + 2;
    return line.substr(p, line.find('"', p) - p);
  };
  bool basic = false;
  for (size_t p = 0; (p = lower.find("\r\nwww-authenticate:", p)) != std::string::npos;) {
    p += 2;
    const size_t eol = lower.find("\r\n", p);
    const std::string low = lower.substr(p, eol - p), line = head.substr(p, eol - p);
    if (low.find("digest") != std::string::npos &&
        (low.find("algorithm") == std::string::npos || low.find("algorithm=md5") != std::string::npos ||
         low.find("algorithm=\"md5\"") != std::string::npos)) {
      const std::string realm = param(line, "realm"), nonce = param(line, "nonce");
      const std::string resp = nvr::md5Hex(nvr::md5Hex(user + ":" + realm + ":" + password) + ":" + nonce + ":" +
                                           nvr::md5Hex("DESCRIBE:" + url));
      return "Digest username=\"" + user + "\", realm=\"" + realm + "\", nonce=\"" + nonce + "\", uri=\"" + url +
             "\", response=\"" + resp + "\"";
    }
    basic = basic || low.find("basic") != std::string::npos;
  }
  return basic ? "Basic " + nvr::base64Encode(user + ":" + password) : std::string();
}

}  // namespace

RtspReply rtspDescribe(const std::string& url, const std::string& user, const std::string& password,
                       int timeout_ms) {
  RtspReply reply;
  const std::string scheme = "rtsp://";
  if (url.rfind(scheme, 0) != 0) return reply;
  std::string rest = url.substr(scheme.size());
  std::string hostport = rest.substr(0, rest.find('/'));
  auto colon = hostport.rfind(':');
  std::string host = hostport.substr(0, colon);
  std::string port = colon == std::string::npos ? "554" : hostport.substr(colon + 1);

  asio::io_context io;
  asio::ip::tcp::resolver resolver(io);
  asio::ip::tcp::socket sock(io);
  asio::streambuf buf;
  std::error_code ec;
  auto endpoints = resolver.resolve(host, port, ec);
  if (ec) return reply;

  // 첫 DESCRIBE 는 인증 없이 보내고, 계정이 있는데 401 이면 같은 연결에서 challenge 로 한 번 더 보낸다
  // (mediamtx 는 nonce 를 연결마다 새로 만든다).
  std::string req;
  std::function<void(int cseq, const std::string& authorization)> send;
  auto done = [&](int status, size_t header_len, size_t total) {
    std::string all(asio::buffers_begin(buf.data()), asio::buffers_begin(buf.data()) + total);
    std::string head = all.substr(0, header_len);
    if (status == 401 && !user.empty() && send && req.find("Authorization:") == std::string::npos) {
      buf.consume(total);
      if (auto a = describeAuthorization(head, url, user, password); !a.empty()) return send(2, a);
    }
    reply.status = status;
    reply.headers = head;
    reply.body = all.substr(header_len);
  };
  send = [&](int cseq, const std::string& authorization) {
    req = "DESCRIBE " + url + " RTSP/1.0\r\nCSeq: " + std::to_string(cseq) +
          "\r\nAccept: application/sdp\r\nUser-Agent: nvr-test\r\n";
    if (!authorization.empty()) req += "Authorization: " + authorization + "\r\n";
    req += "\r\n";
    asio::async_write(sock, asio::buffer(req), [&](std::error_code e2, size_t) {
      if (e2) return;
      asio::async_read_until(sock, buf, "\r\n\r\n", [&](std::error_code e3, size_t header_len) {
        if (e3) return;
        std::string head(asio::buffers_begin(buf.data()), asio::buffers_begin(buf.data()) + header_len);
        int status = 0;
        if (std::sscanf(head.c_str(), "RTSP/%*s %d", &status) != 1) return;
        size_t content_length = 0;
        std::string lower = head;
        for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (auto p = lower.find("\r\ncontent-length:"); p != std::string::npos)
          content_length = std::strtoul(lower.c_str() + p + 17, nullptr, 10);
        size_t have = buf.size() - header_len;
        if (have >= content_length) return done(status, header_len, header_len + content_length);
        asio::async_read(sock, buf, asio::transfer_exactly(content_length - have),
                         [&, status, header_len, content_length](std::error_code e4, size_t) {
                           if (e4) return;
                           done(status, header_len, header_len + content_length);
                         });
      });
    });
  };
  asio::async_connect(sock, endpoints, [&](std::error_code e, const asio::ip::tcp::endpoint&) {
    if (!e) send(1, {});
  });
  io.run_for(std::chrono::milliseconds(timeout_ms));
  sock.close(ec);
  return reply;
}

// ---------------------------------------------------------------- 인코더

std::vector<std::string> encoderArgs(const std::string& enc, int gop) {
  const std::string g = std::to_string(gop);
  if (enc == "libx264")
    return {"-preset", "ultrafast", "-tune", "zerolatency", "-g", g, "-keyint_min", g, "-sc_threshold", "0", "-bf", "0",
            "-pix_fmt", "yuv420p"};
  if (enc == "libx265")
    return {"-preset", "ultrafast", "-x265-params",
            "keyint=" + g + ":min-keyint=" + g + ":scenecut=0:bframes=0:repeat-headers=1", "-pix_fmt", "yuv420p"};
  if (enc == "libkvazaar")
    // kvazaar 기본은 재정렬하는 B-GOP(길이 16)라서 gop=0(P 만)으로 바꾸고, IRAP 마다 VPS/SPS/PPS 를 다시 싣는다.
    return {"-kvazaar-params", "preset=ultrafast,period=" + g + ",gop=0,open-gop=0,vps-period=1", "-g", g, "-bf", "0",
            "-pix_fmt", "yuv420p"};
  if (enc == "h264_mf" || enc == "hevc_mf") return {"-g", g, "-bf", "0", "-pix_fmt", "nv12", "-b:v", "2M"};
  return {"-g", g, "-bf", "0", "-pix_fmt", "yuv420p", "-b:v", "2M"};  // libopenh264 등
}

std::string pickEncoder(nvr::Codec codec) {
  static std::mutex mu;
  static std::map<nvr::Codec, std::string> cache;
  std::lock_guard lk(mu);
  if (auto it = cache.find(codec); it != cache.end()) return it->second;

  std::vector<std::string> order;
  if (codec == nvr::Codec::H264) order = {"libx264", "libopenh264", "h264_mf"};
  else if (codec == nvr::Codec::H265) order = {"libx265", "hevc_mf", "libkvazaar"};
  else throw std::runtime_error(std::string("시험 카메라가 지원하지 않는 코덱: ") + nvr::codecName(codec));

  fs::path ffmpeg = ffmpegExe();
  TempDir tmp;
  Process list(ffmpeg, {"-hide_banner", "-encoders"}, tmp.path() / "encoders.txt");
  list.wait(30000);
  std::string encoders = readFile(tmp.path() / "encoders.txt");

  // 목록에 있어도 하드웨어 · OS 구성 요소가 없으면 열리지 않는다(예 hevc_mf 의 MFT 없음). 1프레임 인코딩으로 확인한다.
  std::string tried;
  for (const auto& enc : order) {
    if (encoders.find(" " + enc + " ") == std::string::npos) {
      tried += "\n  " + enc + ": ffmpeg -encoders 에 없다";
      continue;
    }
    std::vector<std::string> args = {"-hide_banner", "-nostdin", "-loglevel", "error", "-f", "lavfi",
                                     "-i", "testsrc=size=640x360:rate=30", "-frames:v", "3", "-c:v", enc};
    for (auto& a : encoderArgs(enc, 30)) args.push_back(a);
    for (const char* a : {"-f", "null", "-"}) args.emplace_back(a);
    fs::path log = tmp.path() / (enc + ".log");
    Process probe(ffmpeg, args, log);
    auto rc = probe.wait(30000);
    if (rc == 0) return cache[codec] = enc;
    tried += "\n  " + enc + ": 시험 인코딩 실패 — " + tail(readFile(log), 300);
  }
  throw std::runtime_error(std::string("쓸 수 있는 ") + nvr::codecName(codec) + " 인코더가 ffmpeg 에 없다(" +
                           utf8Path(ffmpeg) + "):" + tried);
}

// ---------------------------------------------------------------- TestCamera

namespace {
// 다른 빌드와 겹쳐 CPU 가 바쁜 PC 에서는 mediamtx · ffmpeg(소프트웨어 인코더) 기동이 수십 초 늦어질 수 있다.
constexpr auto kReadyTimeout = 60s;
constexpr int kStartAttempts = 3;
}  // namespace

TestCamera::TestCamera(TestCameraOptions opts) : opts_(std::move(opts)) {
  ffmpeg_ = ffmpegExe();
  encoder_ = pickEncoder(opts_.codec);
  // 슬롯 블록 포트라 다른 시험은 같은 포트를 받지 않지만 슬롯 규칙 밖 프로그램이 그새 가져갈 수 있고, 부하로 게시자가
  // 끊길 수도 있어 실패하면 새 포트로 서버부터 다시 띄운다.
  std::string why;
  for (int attempt = 1; attempt <= kStartAttempts; ++attempt) {
    publishers_.clear();
    server_.reset();
    port_ = allocatePort();
    rtp_port_ = allocateRtpPortPair();
    if (!opts_.tls_cert.empty()) tls_port_ = allocatePort();
    why += "\n[시도 " + std::to_string(attempt) + " · 포트 " + std::to_string(port_) + "] ";
    if (!startServer()) {
      why += "mediamtx 를 띄우지 못했다: " + tail(readFile(dir_.path() / ("mediamtx-" + std::to_string(port_) + ".log")));
      continue;
    }
    if (launchPublishers(why)) return;
  }
  publishers_.clear();
  server_.reset();
  throw std::runtime_error("시험 카메라를 " + std::to_string(kStartAttempts) + "번 띄워 보았지만 준비되지 않았다(인코더 " +
                           encoder_ + "):" + why);
}

TestCamera::~TestCamera() {
  publishers_.clear();
  server_.reset();
}

std::string TestCamera::mainUrl() const { return "rtsp://127.0.0.1:" + std::to_string(port_) + "/main"; }
std::string TestCamera::subUrl() const { return "rtsp://127.0.0.1:" + std::to_string(port_) + "/sub"; }
std::string TestCamera::mainUrlTls() const { return "rtsps://127.0.0.1:" + std::to_string(tls_port_) + "/main"; }
std::string TestCamera::subUrlTls() const { return "rtsps://127.0.0.1:" + std::to_string(tls_port_) + "/sub"; }

bool TestCamera::startServer() {
  // 설치된 mediamtx(v1.21) 기본 yml 의 키만 쓴다. 다른 시험 · 다른 mediamtx 와 부딪치지 않게
  // RTSP(기본 TCP 전용 — RTP/RTCP UDP 포트를 열지 않는다. opts_.udp 면 UDP 도)만 할당 포트로 켜고 나머지 서버는 모두 끈다.
  // rtpAddress · rtcpAddress 는 기본값(:8000 · :8001)으로 두지 않고 슬롯 블록 포트 짝으로 적는다.
  std::ostringstream y;
  y << "logLevel: info\n"
       "logDestinations: [stdout]\n"
       "api: false\n"
       "metrics: false\n"
       "pprof: false\n"
       "playback: false\n"
       "rtmp: false\n"
       "hls: false\n"
       "webrtc: false\n"
       "srt: false\n"
       "moq: false\n"
       "rtsp: true\n"
       "rtspTransports: "
    << (opts_.udp ? "[udp, tcp]" : "[tcp]")
    << "\n"
       "rtspEncryption: "
    << (opts_.tls_cert.empty() ? "\"no\"" : "\"optional\"") << "\nrtspAddress: 127.0.0.1:" << port_
    << "\nrtpAddress: 127.0.0.1:" << rtp_port_ << "\nrtcpAddress: 127.0.0.1:" << rtp_port_ + 1 << "\n";
  if (!opts_.tls_cert.empty())
    y << "rtspsAddress: 127.0.0.1:" << tls_port_ << "\nrtspServerKey: " << yamlQuote(utf8Path(opts_.tls_key))
      << "\nrtspServerCert: " << yamlQuote(utf8Path(opts_.tls_cert)) << "\n";
  // 카메라 쪽 인증은 Digest 만(R15 — Basic 은 allow_basic_auth 를 켠 카메라만, 기본 끔)
  y << "rtspAuthMethods: [digest]\n"
       "authMethod: internal\n"
       "authInternalUsers:\n"
       "  - user: any\n"
       "    pass:\n"
       "    ips: []\n"
       "    permissions:\n"
       "      - action: publish\n"
       "        path:\n";
  if (opts_.user.empty()) {
    y << "      - action: read\n"
         "        path:\n";
  } else {
    // 게시(ffmpeg)는 익명, 읽기는 계정이 있어야 한다 — 수집 쪽 인증을 시험한다.
    y << "  - user: " << yamlQuote(opts_.user) << "\n"
      << "    pass: " << yamlQuote(opts_.password) << "\n"
      << "    ips: []\n"
         "    permissions:\n"
         "      - action: read\n"
         "        path:\n";
  }
  y << "paths:\n"
       "  main:\n"
       "  sub:\n";
  fs::path yml = dir_.path() / ("mediamtx-" + std::to_string(port_) + ".yml");
  std::ofstream(yml) << y.str();

  server_ = std::make_unique<Process>(mediamtxExe(), std::vector<std::string>{utf8Path(yml)},
                                      dir_.path() / ("mediamtx-" + std::to_string(port_) + ".log"));
  // 어떤 RTSP 응답이든 오면(게시 전이라 404) 리스너가 열린 것이다.
  bool listening = false;
  waitUntil([&] { return !server_->running() || (listening = rtspDescribe(mainUrl(), {}, {}, 1000).status != 0); },
            kReadyTimeout);
  return listening;
}

void TestCamera::startPublishers() {
  std::string why;
  for (int attempt = 1; attempt <= kStartAttempts; ++attempt) {
    why += "\n[시도 " + std::to_string(attempt) + "] ";
    if (launchPublishers(why)) return;
  }
  publishers_.clear();
  throw std::runtime_error("시험 카메라 /main · /sub 가 " + std::to_string(kStartAttempts) + "번 모두 " +
                           std::to_string(kReadyTimeout.count()) + "초 안에 준비되지 않았다(인코더 " + encoder_ + "):" + why);
}

bool TestCamera::launchPublishers(std::string& why) {
  publishers_.clear();
  ++publish_round_;
  struct Pub {
    const char* path;
    int w, h;
  };
  for (Pub p : {Pub{"main", opts_.main_w, opts_.main_h}, Pub{"sub", opts_.sub_w, opts_.sub_h}}) {
    std::vector<std::string> args = {"-hide_banner", "-nostdin", "-loglevel", "warning", "-re", "-f", "lavfi", "-i",
                                     "testsrc=size=" + std::to_string(p.w) + "x" + std::to_string(p.h) +
                                         ":rate=" + std::to_string(opts_.fps),
                                     "-c:v", encoder_};
    for (auto& a : encoderArgs(encoder_, opts_.gop)) args.push_back(a);
    for (const char* a : {"-f", "rtsp", "-rtsp_transport", "tcp"}) args.emplace_back(a);
    args.push_back("rtsp://127.0.0.1:" + std::to_string(port_) + "/" + p.path);
    publishers_.push_back(std::make_unique<Process>(
        ffmpeg_, args, dir_.path() / ("ffmpeg-" + std::string(p.path) + "-" + std::to_string(publish_round_) + ".log")));
  }
  if (waitReady(static_cast<int>(std::chrono::milliseconds(kReadyTimeout).count()))) return true;
  why += "/main · /sub 가 준비되지 않았다";
  for (const char* path : {"main", "sub"})
    why += "\n[ffmpeg " + std::string(path) + "] " +
           tail(readFile(dir_.path() / ("ffmpeg-" + std::string(path) + "-" + std::to_string(publish_round_) + ".log")), 800);
  why += "\n[mediamtx] " + tail(readFile(dir_.path() / ("mediamtx-" + std::to_string(port_) + ".log")), 800);
  return false;
}

void TestCamera::stopPublishers() { publishers_.clear(); }

bool TestCamera::waitReady(int timeout_ms) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (!server_->running()) return false;
    for (auto& p : publishers_)
      if (!p->running()) return false;
    bool ready = true;
    for (const auto& url : {mainUrl(), subUrl()}) {
      int st = rtspDescribe(url, opts_.user, opts_.password, 1000).status;
      // 계정이 있으면 401 도 살아 있다고 본다(인증 방식이 Basic 을 받지 않는 구성 대비).
      if (!(st == 200 || (!opts_.user.empty() && st == 401))) ready = false;
    }
    if (ready) return true;
    std::this_thread::sleep_for(100ms);
  }
  return false;
}

}  // namespace nvr::test
