// nvr-export 시험: ffmpeg lavfi testsrc 90프레임 · GOP 30 → Annex-B → AU → keys.db(이 플랫폼의 KWK 공급자) DEK 로
// ARIA256-GCM .nvb v2 → nvr-export 실행 → avformat 으로 mp4 검사(코덱 · 해상도 · 패킷 · 키프레임 · NAL 바이트) · 보고 JSON ·
// 검증 판정별 종료 코드(변조 · 평문 다운그레이드 · 가운데 삭제 · 끝 절단 · 앵커 · 복구 · DEK 파기).
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <tuple>
#include <vector>
#ifndef _WIN32
#include <sys/wait.h>  // WIFEXITED(--mux-stdio 시험의 std::system)
#endif

#include <kcrypto/kcrypto.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "nvrcore/edition.h"
#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"
#include "nvrcore/time.h"
#include "nvrexport/mux_protocol.h"
#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/recovery.h"
#include "support/test_support.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace fs = std::filesystem;
using nvr::Codec;
using namespace nvr::store;
using nvr::test::utf8Path;

namespace {

constexpr int kFrames = 90, kGop = 30, kWidth = 640, kHeight = 360;
constexpr int64_t kBaseUs = 1'792'000'000'000'000;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kNode = "7d0e5b52-2f4c-4d8e-9b1a-3c6f0a9e8d21";

using Bytes = std::vector<uint8_t>;

Bytes readBytes(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void writeBytes(const fs::path& p, const Bytes& b) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

std::string readText(const fs::path& p) {
  const Bytes b = readBytes(p);
  return {b.begin(), b.end()};
}

// lavfi testsrc 를 Annex-B 원시 파일로 만든다. extra 가 비면 TestCamera 와 같은 인코더 · 인자(B 프레임 없음)다.
Bytes encodeRaw(Codec codec, const std::string& enc, const std::vector<std::string>& extra) {
  static std::map<std::pair<Codec, std::string>, Bytes> cache;
  static nvr::test::TempDir dir;
  const auto key = std::make_pair(codec, enc + (extra.empty() ? "" : "+"));
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  const fs::path out = dir.path() / (enc + (extra.empty() ? "" : "-x") + (codec == Codec::H264 ? ".h264" : ".h265"));
  std::vector<std::string> args = {"-hide_banner", "-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                                   "testsrc=size=" + std::to_string(kWidth) + "x" + std::to_string(kHeight) + ":rate=30",
                                   "-frames:v", std::to_string(kFrames), "-c:v", enc};
  for (auto& a : extra.empty() ? nvr::test::encoderArgs(enc, kGop) : extra) args.push_back(a);
  for (const char* a : {"-f", codec == Codec::H264 ? "h264" : "hevc"}) args.emplace_back(a);
  args.push_back(utf8Path(out));
  const fs::path log = dir.path() / (enc + ".log");
  nvr::test::Process p(nvr::test::ffmpegExe(), args, log);
  const auto rc = p.wait(120000);
  if (rc != 0) throw std::runtime_error("ffmpeg(" + enc + ") 인코딩 실패: " + readText(log));
  return cache[key] = readBytes(out);
}

Bytes encodeRaw(Codec codec) { return encodeRaw(codec, nvr::test::pickEncoder(codec), {}); }

int nalType(Codec codec, std::span<const uint8_t> nal) {
  return codec == Codec::H264 ? nal[0] & 0x1F : (nal[0] >> 1) & 0x3F;
}

// NAL 들을 액세스 유닛으로 묶는다. 앞 AU 에 이미 VCL 이 있으면 AUD · 파라미터셋 · prefix SEI 나
// '그림의 첫 슬라이스'(H.264 first_mb_in_slice=0 · H.265 first_slice_segment_in_pic_flag) 가 새 AU 를 연다.
// (zerolatency libx264 는 한 그림을 여러 슬라이스로 나누므로 VCL 마다 자르면 안 된다.)
std::vector<std::vector<std::span<const uint8_t>>> splitAccessUnits(Codec codec, std::span<const uint8_t> stream) {
  std::vector<std::vector<std::span<const uint8_t>>> aus;
  std::vector<std::span<const uint8_t>> cur;
  bool has_vcl = false;
  for (auto nal : nvr::nal::splitAnnexB(stream)) {
    const int t = nalType(codec, nal);
    bool vcl, first_slice, prefix;
    if (codec == Codec::H264) {
      vcl = t >= 1 && t <= 5;
      first_slice = vcl && nal.size() > 1 && (nal[1] & 0x80);
      prefix = (t >= 6 && t <= 9) || (t >= 14 && t <= 18);
    } else {
      vcl = t < 32;
      first_slice = vcl && nal.size() > 2 && (nal[2] & 0x80);
      prefix = (t >= 32 && t <= 35) || t == 39 || (t >= 41 && t <= 44) || (t >= 48 && t <= 55);
    }
    if (has_vcl && (prefix || first_slice)) {
      aus.push_back(std::move(cur));
      cur.clear();
      has_vcl = false;
    }
    cur.push_back(nal);
    has_vcl = has_vcl || vcl;
  }
  if (!cur.empty()) aus.push_back(std::move(cur));
  return aus;
}

// 원시 스트림 → 30fps 시각의 프레임(key 프레임은 앞에 파라미터셋이 붙어 있다).
std::vector<nvr::Frame> toFrames(Codec codec, const Bytes& raw) {
  std::vector<nvr::Frame> frames;
  nvr::nal::ParamSets ps;
  for (const auto& au : splitAccessUnits(codec, raw)) {
    nvr::Frame f;
    f.codec = codec;
    f.ts_us = kBaseUs + static_cast<int64_t>(frames.size()) * 1'000'000 / 30;
    for (auto nal : au) {
      constexpr uint8_t kStartCode[] = {0, 0, 0, 1};
      f.data.insert(f.data.end(), std::begin(kStartCode), std::end(kStartCode));
      f.data.insert(f.data.end(), nal.begin(), nal.end());
    }
    nvr::nal::collectParamSets(codec, f.data, ps);
    f.key = nvr::nal::isKeyframe(codec, f.data);
    // 인코더가 이미 붙였으면 그대로
    if (f.key) f.data = nvr::nal::prependParamSets(codec, ps, f.data);
    frames.push_back(std::move(f));
  }
  return frames;
}

std::vector<Bytes> nalsOfAnnexB(std::span<const uint8_t> au) {
  std::vector<Bytes> out;
  for (auto n : nvr::nal::splitAnnexB(au)) out.emplace_back(n.begin(), n.end());
  return out;
}

// mp4 패킷은 4바이트 길이 접두 NAL 들이다.
std::vector<Bytes> nalsOfLengthPrefixed(std::span<const uint8_t> pkt) {
  std::vector<Bytes> out;
  size_t i = 0;
  while (i + 4 <= pkt.size()) {
    const size_t n = (size_t(pkt[i]) << 24) | (size_t(pkt[i + 1]) << 16) | (size_t(pkt[i + 2]) << 8) | pkt[i + 3];
    i += 4;
    if (n > pkt.size() - i) break;
    out.emplace_back(pkt.begin() + i, pkt.begin() + i + n);
    i += n;
  }
  EXPECT_EQ(i, pkt.size()) << "길이 접두 형식이 패킷 끝과 맞지 않는다";
  return out;
}

#ifndef _WIN32
// systemd-creds 공급자를 흉내 낸다: KWK 를 <dir>/nvr-kwk 에 두고, nvr-export 에는 CREDENTIALS_DIRECTORY 로 알린다
// (서비스 유닛의 LoadCredentialEncrypted 가 풀어 주는 자리와 같다).
class CredDirKwk : public IKwkProvider {
 public:
  explicit CredDirKwk(fs::path dir) : dir_(std::move(dir)) {}
  std::string name() const override { return "systemd-creds"; }
  kcrypto::SecretBytes create(const KwkScope&, std::string& kdf) override {
    kdf.clear();
    kcrypto::SecretBytes kwk(32);
    if (kc_random(kwk.data(), kwk.size()) != KC_OK) throw std::runtime_error("kc_random 실패");
    fs::create_directories(dir_);
    writeBytes(dir_ / "nvr-kwk", Bytes(kwk.data(), kwk.data() + kwk.size()));
    return kwk;
  }
  kcrypto::SecretBytes load(const KwkScope&, const std::string&) override {
    const Bytes b = readBytes(dir_ / "nvr-kwk");
    if (b.size() != 32) throw std::runtime_error("nvr-kwk 가 없다");
    return kcrypto::SecretBytes(b.data(), b.size());
  }
  void destroy(const KwkScope&) override { fs::remove(dir_ / "nvr-kwk"); }

 private:
  fs::path dir_;
};
#endif

std::shared_ptr<const DataKey> toDataKey(KeyRing::DataKey k) {
  auto d = std::make_shared<DataKey>();
  d->key_id = static_cast<uint64_t>(k.key_id);
  d->suite = static_cast<kc_suite>(k.suite);
  d->day = static_cast<uint32_t>(std::stoul(k.day));
  d->dek = std::move(k.dek);
  return d;
}

// 서버 노드의 키: <data>/keys/keys.db 를 이 플랫폼의 운영 KWK 공급자(Windows DPAPI 머신 범위)로 연다.
// nvr-export 는 서버가 열어 둔 채로 같은 keys.db 를 연다(WAL).
struct Node {
  fs::path data_dir, cred_dir;
  std::unique_ptr<IKwkProvider> kwk;
  std::unique_ptr<KeyStore> store;
  std::unique_ptr<KeyRing> ring;

  explicit Node(const fs::path& root) : data_dir(root / "data"), cred_dir(root / "cred") {
#ifdef _WIN32
    kwk = makeDpapiKwkProvider();
#else
    kwk = std::make_unique<CredDirKwk>(cred_dir);
#endif
    store = KeyStore::open(data_dir, *kwk, kNode);
    ring = std::make_unique<KeyRing>(*store);
  }
  std::shared_ptr<const DataKey> dek(const std::string& day) {
    return toDataKey(ring->getOrCreate(DekScope::Rec, kCam, day, KC_SUITE_ARIA256_GCM));
  }
  KeyResolver resolver() {
    return [this](uint64_t id) -> std::shared_ptr<const DataKey> {
      auto k = ring->byId(static_cast<int64_t>(id));
      return k ? toDataKey(std::move(*k)) : nullptr;
    };
  }
  std::map<std::string, std::string> env() const {
#ifdef _WIN32
    return {};
#else
    return {{"CREDENTIALS_DIRECTORY", utf8Path(cred_dir)}};
#endif
  }
};

struct NvbFile {
  fs::path path;
  std::vector<RecordLocation> locations;  // 프레임마다
  FileSummary summary;
};

// frames[from, to) 를 .nvb 하나(세그먼트 하나)로 쓰고 닫는다.
NvbFile writeNvb(Node& node, uint64_t file_id, int64_t created_us, const std::vector<nvr::Frame>& frames, size_t from,
                 size_t to) {
  const Codec codec = frames.front().codec;
  nvr::nal::ParamSets ps;
  nvr::nal::collectParamSets(codec, frames.front().data, ps);
  const std::string day = nvr::dayOf(created_us);
  FileHeaderInfo h;
  h.camera = *nvr::Uuid::parse(kCam);
  h.node = *nvr::Uuid::parse(kNode);
  h.file_id = file_id;
  h.created_us = created_us;
  NvbFile f;
  f.path = recFilePath(node.data_dir / "vol", kCam, day, file_id);
  auto w = BlockWriter::create(f.path, h, node.dek(day));
  w->beginSegment(SegmentInfo{frames[from].ts_us, codec, kWidth, kHeight, 30, nvr::nal::toAnnexB(ps, codec)});
  for (size_t i = from; i < to; ++i) f.locations.push_back(w->writeFrame(frames[i]));
  f.summary = w->close(CloseReason::Stop);
  return f;
}

struct Recording {
  std::shared_ptr<Node> node;
  std::vector<nvr::Frame> frames;
  NvbFile nvb;
};

Recording record(Codec codec, const fs::path& root) {
  Recording r;
  r.node = std::make_shared<Node>(root);
  r.frames = toFrames(codec, encodeRaw(codec));
  r.nvb = writeNvb(*r.node, 1, kBaseUs, r.frames, 0, r.frames.size());
  return r;
}

int runExport(const std::vector<std::string>& args, const fs::path& log, const std::map<std::string, std::string>& env) {
  nvr::test::Process p(fs::path(NVR_EXPORT_EXE), args, log, env);
  const auto rc = p.wait(120000);
  if (!rc) throw std::runtime_error("nvr-export 가 120초 안에 끝나지 않았다");
  return *rc;
}

struct Mp4 {
  AVCodecID codec = AV_CODEC_ID_NONE;
  int width = 0, height = 0;
  std::vector<Bytes> packets;
  std::vector<double> pts_s;
  int keyframes = 0;
};

Mp4 readMp4(const fs::path& path) {
  Mp4 m;
  AVFormatContext* ic = nullptr;
  if (avformat_open_input(&ic, utf8Path(path).c_str(), nullptr, nullptr) < 0) {
    ADD_FAILURE() << "mp4 를 열 수 없다: " << utf8Path(path);
    return m;
  }
  EXPECT_EQ(ic->nb_streams, 1u);
  const AVCodecParameters* par = ic->streams[0]->codecpar;
  m.codec = par->codec_id;
  m.width = par->width;
  m.height = par->height;
  const double tb = av_q2d(ic->streams[0]->time_base);
  AVPacket* pkt = av_packet_alloc();
  while (av_read_frame(ic, pkt) >= 0) {
    m.packets.emplace_back(pkt->data, pkt->data + pkt->size);
    m.pts_s.push_back(static_cast<double>(pkt->pts) * tb);
    if (pkt->flags & AV_PKT_FLAG_KEY) ++m.keyframes;
    av_packet_unref(pkt);
  }
  av_packet_free(&pkt);
  avformat_close_input(&ic);
  return m;
}

std::string sha256Hex(const Bytes& b) {
  uint8_t d[32];
  EXPECT_EQ(kc_sha256(b.data(), b.size(), d), KC_OK);
  return nvr::hexEncode(d);
}

// 서버 감사 DB 의 audit 표에 rec.file_close(앵커) 행을 넣는다.
void writeAuditAnchor(const fs::path& db_path, uint64_t file_id, const FileSummary& s) {
  sqlite3* db = nullptr;
  ASSERT_EQ(sqlite3_open(utf8Path(db_path).c_str(), &db), SQLITE_OK);
  const nlohmann::json detail{{"file_id", file_id},
                              {"camera", kCam},
                              {"key_id", 1},
                              {"last_seq", s.last_seq},
                              {"file_end_tag", nvr::hexEncode(s.file_end_tag)}};
  const std::string sql =
      "CREATE TABLE IF NOT EXISTS audit(id INTEGER PRIMARY KEY AUTOINCREMENT, ts_us INTEGER, user_id TEXT, username TEXT,"
      " action TEXT, target TEXT, detail TEXT, ip TEXT, chain BLOB);"
      "INSERT INTO audit(ts_us, username, action, detail) VALUES(1, 'system', 'rec.file_close', '" + detail.dump() + "');";
  EXPECT_EQ(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr), SQLITE_OK) << sqlite3_errmsg(db);
  sqlite3_close(db);
}

class ExportTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK) << kc_last_error(); }

  std::vector<std::string> args(const Recording& r) const { return args(r, {utf8Path(r.nvb.path)}); }
  std::vector<std::string> args(const Recording& r, const std::vector<std::string>& inputs) const {
    std::vector<std::string> a = {"--data-dir", utf8Path(r.node->data_dir), "-o", utf8Path(out()),
                                  "--report",   utf8Path(report())};
    a.insert(a.end(), inputs.begin(), inputs.end());
    return a;
  }
  int run(const Recording& r, const std::vector<std::string>& a) { return runExport(a, log(), r.node->env()); }
  nlohmann::json reportJson() const { return nlohmann::json::parse(readText(report())); }

  // 원본 .nvb 를 바꾼 사본(t.nvb)
  fs::path variant(const Bytes& b) const {
    const fs::path p = tmp_.path() / "t.nvb";
    writeBytes(p, b);
    return p;
  }

  fs::path out() const { return tmp_.path() / "out.mp4"; }
  fs::path report() const { return tmp_.path() / "report.json"; }
  fs::path log() const { return tmp_.path() / "nvr-export.log"; }

  nvr::test::TempDir tmp_;
};

class ExportCodecTest : public ExportTest, public ::testing::WithParamInterface<Codec> {};

TEST_P(ExportCodecTest, RemuxesWithoutReencoding) {
  const Codec codec = GetParam();
  const Recording r = record(codec, tmp_.path());
  ASSERT_EQ(r.frames.size(), size_t(kFrames));

  ASSERT_EQ(run(r, args(r)), 0) << readText(log());
  const Mp4 m = readMp4(out());
  EXPECT_EQ(m.codec, codec == Codec::H264 ? AV_CODEC_ID_H264 : AV_CODEC_ID_HEVC);
  EXPECT_EQ(m.width, kWidth);
  EXPECT_EQ(m.height, kHeight);
  ASSERT_EQ(m.packets.size(), size_t(kFrames));
  EXPECT_EQ(m.keyframes, kFrames / kGop);
  for (size_t i = 0; i < m.packets.size(); ++i)
    ASSERT_EQ(nalsOfLengthPrefixed(m.packets[i]), nalsOfAnnexB(r.frames[i].data)) << "패킷 " << i;

  const auto j = reportJson();
  EXPECT_EQ(j["ok"], true);
  EXPECT_EQ(j["output_sha256"], sha256Hex(readBytes(out())));
  EXPECT_EQ(j["integrity"]["verdict"], "ok");
  EXPECT_TRUE(j["integrity"]["warnings"].empty());
  ASSERT_EQ(j["files"].size(), 1u);
  EXPECT_EQ(j["files"][0]["verdict"], "ok");
  EXPECT_TRUE(j["files"][0]["issues"].empty());
  EXPECT_EQ(j["frames"], kFrames);
  EXPECT_EQ(j["keyframes"], kFrames / kGop);
}

INSTANTIATE_TEST_SUITE_P(Codecs, ExportCodecTest, ::testing::Values(Codec::H264, Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });

// 3 이 나와도 인증된 레코드는 내보낸다 — victim 프레임만 빠진 mp4 인지 본다.
void expectAllBut(const Mp4& m, const Recording& r, size_t victim) {
  ASSERT_EQ(m.packets.size(), size_t(kFrames - 1));
  EXPECT_EQ(m.keyframes, kFrames / kGop);
  for (size_t i = 0, src = 0; i < m.packets.size(); ++i, ++src) {
    if (src == victim) ++src;
    ASSERT_EQ(nalsOfLengthPrefixed(m.packets[i]), nalsOfAnnexB(r.frames[src].data)) << "패킷 " << i;
  }
}

TEST_F(ExportTest, TamperedRecordIsReportedAndRestIsExported) {
  const Recording r = record(Codec::H264, tmp_.path());
  // 키프레임이 아닌 프레임 하나의 payload 1바이트를 바꾼다.
  const size_t victim = 45;
  ASSERT_FALSE(r.frames[victim].key);
  Bytes b = readBytes(r.nvb.path);
  b[r.nvb.locations[victim].offset + kRecordHeaderSize + 10] ^= 0x01;

  ASSERT_EQ(run(r, args(r, {utf8Path(variant(b))})), 3) << readText(log());
  const auto j = reportJson();
  EXPECT_EQ(j["ok"], false);
  EXPECT_EQ(j["integrity"]["verdict"], "tampered");
  EXPECT_EQ(j["files"][0]["verdict"], "tampered");
  EXPECT_EQ(j["files"][0]["auth_failed"], 1);
  EXPECT_FALSE(j["files"][0]["issues"].empty());
  EXPECT_EQ(j["output_sha256"], sha256Hex(readBytes(out())));
  expectAllBut(readMp4(out()), r, victim);
}

TEST_F(ExportTest, PlaintextDowngradeIsIntegrityProblem) {
  const Recording r = record(Codec::H264, tmp_.path());
  // ENCRYPTED 를 끄고 길이 · 헤더 CRC 를 맞춘 레코드 — 평문으로 바꿔 끼운 것처럼 보인다.
  const size_t victim = 45;
  Bytes b = readBytes(r.nvb.path);
  uint8_t* h = b.data() + r.nvb.locations[victim].offset;
  h[5] &= static_cast<uint8_t>(~kFlagEncrypted);
  const uint32_t len = (h[8] | (h[9] << 8) | (h[10] << 16) | (uint32_t{h[11]} << 24)) + kTagSize;
  for (int i = 0; i < 4; ++i) h[8 + i] = static_cast<uint8_t>(len >> (8 * i));
  const uint32_t crc = nvr::crc32(h, 28);
  for (int i = 0; i < 4; ++i) h[28 + i] = static_cast<uint8_t>(crc >> (8 * i));

  ASSERT_EQ(run(r, args(r, {utf8Path(variant(b))})), 3) << readText(log());
  const auto j = reportJson();
  EXPECT_EQ(j["files"][0]["verdict"], "tampered");
  EXPECT_EQ(j["files"][0]["downgrade"], 1);
  expectAllBut(readMp4(out()), r, victim);
}

TEST_F(ExportTest, DeletedMiddleRecordIsIntegrityProblem) {
  const Recording r = record(Codec::H264, tmp_.path());
  const size_t victim = 45;
  const auto& loc = r.nvb.locations[victim];
  Bytes b = readBytes(r.nvb.path);
  b.erase(b.begin() + static_cast<std::ptrdiff_t>(loc.offset),
          b.begin() + static_cast<std::ptrdiff_t>(loc.offset + loc.length));

  ASSERT_EQ(run(r, args(r, {utf8Path(variant(b))})), 3) << readText(log());
  const auto j = reportJson();
  EXPECT_EQ(j["files"][0]["verdict"], "tampered");
  EXPECT_GT(j["files"][0]["seq_gaps"].get<int>(), 0);
  expectAllBut(readMp4(out()), r, victim);
}

TEST_F(ExportTest, RecoveredFileExportsWithWarning) {
  const Recording r = record(Codec::H264, tmp_.path());
  // 프레임 70 레코드 가운데서 끊긴 파일(전원 차단)을 복구한다 — 프레임 0 ~ 69 가 남는다.
  const Bytes b = readBytes(r.nvb.path);
  const fs::path p = variant(Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(r.nvb.locations[70].offset + 9)));
  recoverFile(p, r.node->resolver());

  ASSERT_EQ(run(r, args(r, {utf8Path(p)})), 0) << readText(log());
  const auto j = reportJson();
  EXPECT_EQ(j["ok"], true);
  EXPECT_EQ(j["files"][0]["verdict"], "recovered");
  EXPECT_EQ(j["integrity"]["verdict"], "recovered");
  ASSERT_EQ(j["integrity"]["warnings"].size(), 1u);
  EXPECT_NE(j["integrity"]["warnings"][0].get<std::string>().find("전원 차단 복구"), std::string::npos);
  EXPECT_NE(readText(log()).find("경고"), std::string::npos);
  EXPECT_EQ(readMp4(out()).packets.size(), 70u);
}

TEST_F(ExportTest, ShreddedDekIsKeyMissingFailure) {
  const Recording r = record(Codec::H264, tmp_.path());
  ASSERT_TRUE(r.node->ring->shred(DekScope::Rec, kCam, nvr::dayOf(kBaseUs), "", ShredReason::Manual));

  EXPECT_EQ(run(r, args(r)), 1) << readText(log());
  EXPECT_FALSE(fs::exists(out()));
  const auto j = reportJson();
  EXPECT_EQ(j["ok"], false);
  EXPECT_TRUE(j.contains("error"));
  EXPECT_EQ(j["files"][0]["verdict"], "key_missing");
  EXPECT_EQ(j["integrity"]["verdict"], "key_missing");
}

TEST_F(ExportTest, VerifyUsesAuditAnchor) {
  const Recording r = record(Codec::H264, tmp_.path());
  const fs::path audit = tmp_.path() / "nvr.db";
  writeAuditAnchor(audit, 1, r.nvb.summary);
  // FILE_END 를 잘라 내 "열린 파일인 척" 한 사본 — 앵커가 없으면 incomplete, 앵커가 있으면 tampered.
  const auto& last = r.nvb.locations.back();
  const Bytes b = readBytes(r.nvb.path);
  const fs::path cut = variant(Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(last.offset + last.length)));
  auto verify = [&](const fs::path& in, bool anchored) {
    std::vector<std::string> a = {"verify", "--data-dir", utf8Path(r.node->data_dir), "--report", utf8Path(report())};
    if (anchored) a.insert(a.end(), {"--audit-db", utf8Path(audit)});
    a.push_back(utf8Path(in));
    const int rc = run(r, a);
    const auto j = reportJson();
    return std::make_pair(rc, j["files"][0]["verdict"].get<std::string>());
  };
  EXPECT_EQ(verify(r.nvb.path, false), std::make_pair(0, std::string("ok"))) << readText(log());
  EXPECT_EQ(verify(r.nvb.path, true), std::make_pair(0, std::string("ok"))) << readText(log());
  EXPECT_EQ(reportJson()["files"][0]["anchor"], true);
  EXPECT_EQ(verify(cut, false), std::make_pair(3, std::string("incomplete"))) << readText(log());
  EXPECT_EQ(verify(cut, true), std::make_pair(3, std::string("tampered"))) << readText(log());
  EXPECT_FALSE(fs::exists(out()));  // verify 는 mp4 를 만들지 않는다
}

TEST_F(ExportTest, RangeStartsAtFirstKeyframe) {
  const Recording r = record(Codec::H264, tmp_.path());
  // [프레임 10, 프레임 70) → 첫 키프레임인 프레임 30 부터 69 까지
  auto a = args(r);
  for (const auto& s : {std::string("--from"), std::to_string(r.frames[10].ts_us), std::string("--to"),
                        std::to_string(r.frames[70].ts_us)})
    a.push_back(s);
  ASSERT_EQ(run(r, a), 0) << readText(log());
  const Mp4 m = readMp4(out());
  ASSERT_EQ(m.packets.size(), 40u);
  EXPECT_EQ(m.keyframes, 2);
  EXPECT_EQ(nalsOfLengthPrefixed(m.packets.front()), nalsOfAnnexB(r.frames[30].data));
  EXPECT_EQ(nalsOfLengthPrefixed(m.packets.back()), nalsOfAnnexB(r.frames[69].data));
  const auto j = reportJson();
  EXPECT_EQ(j["start_us"], r.frames[30].ts_us);
  EXPECT_EQ(j["end_us"], r.frames[69].ts_us);
}

TEST_F(ExportTest, FilesInStartOrderAndDiscontinuityRebasesTime) {
  Recording r;
  r.node = std::make_shared<Node>(tmp_.path());
  r.frames = toFrames(Codec::H264, encodeRaw(Codec::H264));
  // 카메라 재시작으로 프레임 60(키프레임)부터 시각이 100초 앞으로 돌아갔다 — DISCONTINUITY 를 달고 다음 파일에 쓴다.
  for (size_t i = 60; i < r.frames.size(); ++i) r.frames[i].ts_us -= 100'000'000;
  ASSERT_TRUE(r.frames[60].key);
  r.frames[60].discontinuity = true;
  const NvbFile a = writeNvb(*r.node, 1, kBaseUs, r.frames, 0, 60);
  const NvbFile b = writeNvb(*r.node, 2, kBaseUs + 2'000'000, r.frames, 60, r.frames.size());

  // 입력 순서 · ts_us 가 아니라 (파일 시작 시각, file_id) 순서로 잇는다.
  ASSERT_EQ(run(r, args(r, {utf8Path(b.path), utf8Path(a.path)})), 0) << readText(log());
  const Mp4 m = readMp4(out());
  ASSERT_EQ(m.packets.size(), size_t(kFrames));
  for (size_t i = 0; i < m.packets.size(); ++i)
    ASSERT_EQ(nalsOfLengthPrefixed(m.packets[i]), nalsOfAnnexB(r.frames[i].data)) << "패킷 " << i;
  for (size_t i = 1; i < m.pts_s.size(); ++i) {
    const double d = m.pts_s[i] - m.pts_s[i - 1];
    EXPECT_GT(d, 0.0) << "패킷 " << i;
    EXPECT_LT(d, 0.1) << "패킷 " << i << " — DISCONTINUITY 에서 시각 기준을 다시 잡지 않았다";
  }
}

TEST_F(ExportTest, RejectsBFrames) {
  // 재정렬하는 B 프레임 스트림: kvazaar 기본 GOP(B-GOP 8 — period 는 그 배수여야 한다) 또는 libx264 -bf 2. 둘 다 없으면 건너뛴다.
  const std::vector<std::tuple<Codec, std::string, std::vector<std::string>>> candidates = {
      {Codec::H265, "libkvazaar", {"-kvazaar-params", "preset=ultrafast,period=32,vps-period=1", "-pix_fmt", "yuv420p"}},
      {Codec::H264, "libx264", {"-preset", "ultrafast", "-g", "30", "-bf", "2", "-pix_fmt", "yuv420p"}}};
  Recording r;
  for (const auto& [codec, enc, extra] : candidates) {
    try {
      r.frames = toFrames(codec, encodeRaw(codec, enc, extra));
      break;
    } catch (const std::exception&) {
    }
  }
  if (r.frames.empty()) GTEST_SKIP() << "B 프레임 스트림을 만들 인코더(libkvazaar · libx264)가 없다";
  r.node = std::make_shared<Node>(tmp_.path());
  r.nvb = writeNvb(*r.node, 1, kBaseUs, r.frames, 0, r.frames.size());

  EXPECT_EQ(run(r, args(r)), 1) << readText(log());
  EXPECT_FALSE(fs::exists(out()));
  EXPECT_NE(reportJson()["error"].get<std::string>().find("B 프레임"), std::string::npos);
}

TEST_F(ExportTest, UsageHasNoPasswordOptions) {
  const Recording r = record(Codec::H264, tmp_.path());
  ASSERT_EQ(runExport({}, log(), {}), 1);
  const std::string usage = readText(log());
  EXPECT_NE(usage.find("사용법"), std::string::npos) << usage;
  for (const char* banned : {"passphrase", "password", "--kek", "비밀번호", "패스프레이즈"})
    EXPECT_EQ(usage.find(banned), std::string::npos) << banned << "\n" << usage;

  // 없앤 옵션 · 환경 변수로는 키를 얻지 못한다.
  auto a = args(r);
  a.insert(a.begin(), {"--passphrase", "x"});
  EXPECT_EQ(run(r, a), 1);
  EXPECT_NE(readText(log()).find("모르는 옵션"), std::string::npos);
  auto env = r.node->env();
  env["NVR_KEK_PASSPHRASE"] = "x";
  auto no_keys = args(r);
  no_keys[1] = utf8Path(tmp_.path() / "elsewhere");  // keys.db 가 없는 data-dir
  EXPECT_EQ(runExport(no_keys, log(), env), 1);
  EXPECT_NE(readText(log()).find("keys.db"), std::string::npos);
}

// --data-dir 를 주지 않으면 판의 서버 데이터 폴더(--instance)에서 키를 찾고, 다른 판의 데이터 폴더는 거부한다.
TEST_F(ExportTest, DataDirComesFromEditionAndOtherEditionIsRejected) {
  // 키를 먼저 열고 입력은 그 뒤에 읽으므로 입력 파일은 없어도 된다.
  const std::string nvb = utf8Path(tmp_.path() / "none.nvb");
  const std::map<std::string, std::string> env;
  const nvr::Edition& ed = nvr::Edition::current();
  const nvr::Edition other(ed.isDev() ? nvr::EditionKind::Installed : nvr::EditionKind::Dev, tmp_.path());

  if (ed.isDev()) {
    // 없는 인스턴스라 keys.db 가 없다 — 오류에 판이 고른 경로가 보인다.
    EXPECT_EQ(runExport({"verify", "--instance", "export-test-none", nvb}, log(), env), 1);
    EXPECT_NE(readText(log()).find(utf8Path(ed.defaultDataDir("export-test-none") / "keys" / "keys.db")), std::string::npos)
        << readText(log());
    EXPECT_EQ(runExport({"verify", "--instance", "../up", nvb}, log(), env), 1);
    EXPECT_NE(readText(log()).find("인스턴스"), std::string::npos) << readText(log());
  } else {
    EXPECT_EQ(runExport({"verify", "--instance", "a", nvb}, log(), env), 1);
    EXPECT_NE(readText(log()).find("--instance"), std::string::npos) << readText(log());
  }
  EXPECT_EQ(runExport({"verify", "--data-dir", utf8Path(other.defaultDataDir("a")), nvb}, log(), env), 1);
  EXPECT_NE(readText(log()).find(ed.isDev() ? "설치판 폴더" : "개발 판 데이터"), std::string::npos) << readText(log());
}

// ── --mux-stdio(서버 내보내기 하위 프로세스, R22.5 · E3-4b) ──────────────────────────────

// frames[from, to) 를 NVMX/1 BEGIN_FILE … END_FILE 하나로. shift_us 만큼 시각을 민다.
void nvmxFile(nvr::exports::nvmx::Writer& w, int n, const std::string& name, const std::vector<nvr::Frame>& frames,
              size_t from, size_t to, int64_t shift_us) {
  nvr::exports::nvmx::BeginFile b;
  b.n = n;
  b.name = name;
  b.codec = frames.front().codec;
  b.creation_time_us = frames[from].ts_us + shift_us;
  b.camera = "Cam 1";
  b.subtitles = true;
  b.watermark = "subtitle";
  b.watermark_text = "exported-by-tester";
  b.tz_offset_min = 9 * 60;
  w.beginFile(b);
  for (size_t i = from; i < to; ++i) {
    nvr::exports::ExportFrame f;
    f.ts_us = frames[i].ts_us + shift_us;
    f.key = frames[i].key;
    f.annexb = frames[i].data;
    w.frame(f);
  }
  w.endFile();
}

// 표준 입력 · 출력을 파일로 돌려 nvr-export --mux-stdio 를 돌린다(시험 도우미 Process 는 표준 입력을 받지 않는다).
int runMuxStdio(const fs::path& in, const fs::path& out_dir, const fs::path& stdout_file) {
  const std::string cmd = "\"\"" + utf8Path(fs::path(NVR_EXPORT_EXE)) + "\" --mux-stdio --out-dir \"" + utf8Path(out_dir) +
                          "\" < \"" + utf8Path(in) + "\" > \"" + utf8Path(stdout_file) + "\"\"";
#ifdef _WIN32
  return std::system(cmd.c_str());
#else
  const int st = std::system(cmd.substr(1, cmd.size() - 2).c_str());
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
}

struct MuxedMp4 {
  int streams = 0;
  AVCodecID subtitle = AV_CODEC_ID_NONE;
  std::string creation_time, comment;
  int video_packets = 0;
};

MuxedMp4 inspect(const fs::path& path) {
  MuxedMp4 m;
  AVFormatContext* ic = nullptr;
  if (avformat_open_input(&ic, utf8Path(path).c_str(), nullptr, nullptr) < 0) {
    ADD_FAILURE() << "mp4 를 열 수 없다: " << utf8Path(path);
    return m;
  }
  avformat_find_stream_info(ic, nullptr);
  m.streams = static_cast<int>(ic->nb_streams);
  int video = -1;
  for (unsigned i = 0; i < ic->nb_streams; ++i) {
    const AVCodecParameters* par = ic->streams[i]->codecpar;
    if (par->codec_type == AVMEDIA_TYPE_VIDEO) video = static_cast<int>(i);
    if (par->codec_type == AVMEDIA_TYPE_SUBTITLE) m.subtitle = par->codec_id;
  }
  if (const AVDictionaryEntry* e = av_dict_get(ic->metadata, "creation_time", nullptr, 0)) m.creation_time = e->value;
  if (const AVDictionaryEntry* e = av_dict_get(ic->metadata, "comment", nullptr, 0)) m.comment = e->value;
  AVPacket* pkt = av_packet_alloc();
  while (av_read_frame(ic, pkt) >= 0) {
    if (pkt->stream_index == video) ++m.video_packets;
    av_packet_unref(pkt);
  }
  av_packet_free(&pkt);
  avformat_close_input(&ic);
  return m;
}

// NVMX 로 프레임 두 묶음(3초 공백) → mp4 두 개 · 자막 트랙(mov_text) · creation_time · 워터마크 comment · file_done 두 줄
TEST_F(ExportTest, MuxStdioWritesOneMp4PerFile) {
  const auto frames = toFrames(Codec::H264, encodeRaw(Codec::H264));
  ASSERT_EQ(frames.size(), size_t(kFrames));
  Bytes in;
  {
    nvr::exports::nvmx::Writer w([&](std::span<const uint8_t> b) { in.insert(in.end(), b.begin(), b.end()); });
    nvmxFile(w, 0, "Cam 1_a.mp4", frames, 0, 60, 0);
    nvmxFile(w, 1, "Cam 1_b.mp4", frames, 60, 90, 3'000'000);  // 프레임 60 은 키프레임(GOP 30)
    w.end();
  }
  const fs::path dir = tmp_.path() / "exports";
  fs::create_directories(dir);
  writeBytes(tmp_.path() / "in.nvmx", in);
  ASSERT_EQ(runMuxStdio(tmp_.path() / "in.nvmx", dir, tmp_.path() / "stdout.txt"), 0);

  EXPECT_EQ(readText(tmp_.path() / "stdout.txt"),
            "file_done {\"n\":0,\"name\":\"Cam 1_a.mp4\"}\nfile_done {\"n\":1,\"name\":\"Cam 1_b.mp4\"}\n");
  const MuxedMp4 a = inspect(dir / "Cam 1_a.mp4"), b = inspect(dir / "Cam 1_b.mp4");
  EXPECT_EQ(a.streams, 2);
  EXPECT_EQ(a.subtitle, AV_CODEC_ID_MOV_TEXT);
  EXPECT_EQ(a.video_packets, 60);
  EXPECT_EQ(b.video_packets, 30);
  EXPECT_EQ(a.creation_time.substr(0, 19), nvr::isoUtc(frames[0].ts_us).substr(0, 19));
  EXPECT_EQ(b.creation_time.substr(0, 19), nvr::isoUtc(frames[60].ts_us + 3'000'000).substr(0, 19));
  EXPECT_EQ(a.comment, "exported-by-tester");
}

// 잘린 입력(END 없이 끝남) → 종료 1, 이번에 만든 파일은 끝낸 것까지 모두 지운다
TEST_F(ExportTest, MuxStdioTruncatedInputFailsAndRemovesFiles) {
  const auto frames = toFrames(Codec::H264, encodeRaw(Codec::H264));
  Bytes in;
  {
    nvr::exports::nvmx::Writer w([&](std::span<const uint8_t> b) { in.insert(in.end(), b.begin(), b.end()); });
    nvmxFile(w, 0, "first.mp4", frames, 0, 30, 0);
    nvmxFile(w, 1, "second.mp4", frames, 30, 90, 0);
  }
  in.resize(in.size() - 100);  // 둘째 파일 가운데서 끊김
  const fs::path dir = tmp_.path() / "exports";
  fs::create_directories(dir);
  writeBytes(tmp_.path() / "in.nvmx", in);
  EXPECT_EQ(runMuxStdio(tmp_.path() / "in.nvmx", dir, tmp_.path() / "stdout.txt"), 1);
  EXPECT_TRUE(fs::is_empty(dir)) << "남은 파일이 있다";
}

}  // namespace
