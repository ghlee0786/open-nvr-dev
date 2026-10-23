// nvr-export 시험(계약 11): ffmpeg lavfi testsrc 90프레임 · GOP 30 → Annex-B → AU → ARIA256-GCM .nvb
// → nvr-export 실행 → avformat 으로 mp4 검사(코덱 · 해상도 · 패킷 · 키프레임 · NAL 바이트) · 보고 JSON.
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <vector>

#include <kcrypto/kcrypto.h>
#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"
#include "nvrcore/time.h"
#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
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
constexpr uint32_t kIter = 1000;  // 시험은 PBKDF2 반복 수를 작게
constexpr int64_t kBaseUs = 1'792'000'000'000'000;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kPass = "export-test-pass";

using Bytes = std::vector<uint8_t>;

Bytes readBytes(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string readText(const fs::path& p) {
  const Bytes b = readBytes(p);
  return {b.begin(), b.end()};
}

// lavfi testsrc 를 TestCamera 와 같은 인코더 · 인자로 Annex-B 원시 파일로 만든다(코덱마다 한 번).
Bytes encodeRaw(Codec codec) {
  static std::map<Codec, Bytes> cache;
  static nvr::test::TempDir dir;
  if (auto it = cache.find(codec); it != cache.end()) return it->second;
  const std::string enc = nvr::test::pickEncoder(codec);
  const fs::path out = dir.path() / (codec == Codec::H264 ? "src.h264" : "src.h265");
  std::vector<std::string> args = {"-hide_banner", "-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                                   "testsrc=size=" + std::to_string(kWidth) + "x" + std::to_string(kHeight) + ":rate=30",
                                   "-frames:v", std::to_string(kFrames), "-c:v", enc};
  for (auto& a : nvr::test::encoderArgs(enc, kGop)) args.push_back(a);
  for (const char* a : {"-f", codec == Codec::H264 ? "h264" : "hevc"}) args.emplace_back(a);
  args.push_back(utf8Path(out));
  const fs::path log = dir.path() / (enc + ".log");
  nvr::test::Process p(nvr::test::ffmpegExe(), args, log);
  const auto rc = p.wait(120000);
  if (rc != 0) throw std::runtime_error("ffmpeg(" + enc + ") 인코딩 실패: " + readText(log));
  return cache[codec] = readBytes(out);
}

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

struct Recording {
  fs::path data_dir, nvb;
  std::vector<nvr::Frame> frames;
  std::vector<RecordLocation> locations;
};

// 임시 data-dir 에 KeyStore · RecIndex · KeyRing 을 만들고 ARIA256-GCM .nvb 를 쓴다.
Recording record(Codec codec, const fs::path& root) {
  Recording r;
  r.data_dir = root / "data";
  const Bytes raw = encodeRaw(codec);
  nvr::nal::ParamSets ps;
  for (const auto& au : splitAccessUnits(codec, raw)) {
    nvr::Frame f;
    f.codec = codec;
    f.ts_us = kBaseUs + static_cast<int64_t>(r.frames.size()) * 1'000'000 / 30;
    for (auto nal : au) {
      constexpr uint8_t kStartCode[] = {0, 0, 0, 1};
      f.data.insert(f.data.end(), std::begin(kStartCode), std::end(kStartCode));
      f.data.insert(f.data.end(), nal.begin(), nal.end());
    }
    nvr::nal::collectParamSets(codec, f.data, ps);
    f.key = nvr::nal::isKeyframe(codec, f.data);
    // 계약 2: key 프레임은 앞에 파라미터셋이 붙어 있다(인코더가 이미 붙였으면 그대로).
    if (f.key) f.data = nvr::nal::prependParamSets(codec, ps, f.data);
    r.frames.push_back(std::move(f));
  }

  auto index = RecIndex::open(r.data_dir / "recindex.db");
  auto store = KeyStore::openOrCreate(r.data_dir / "keys" / "kek.bin", kPass, kIter);
  KeyRing ring(*index, *store);
  const std::string day = nvr::dayOf(kBaseUs);
  const auto dk = ring.getOrCreate(kCam, day, KC_SUITE_ARIA256_GCM);

  FileHeaderInfo h;
  h.camera = *nvr::Uuid::parse(kCam);
  h.file_id = 1;
  h.key_id = static_cast<uint64_t>(dk.key_id);
  h.created_us = kBaseUs;
  r.nvb = recFilePath(r.data_dir / "vol", kCam, day, h.file_id);
  BlockWriter w(r.nvb, h, dk.aead.get());
  w.beginSegment(SegmentInfo{kBaseUs, codec, kWidth, kHeight, 30, nvr::nal::toAnnexB(ps, codec)});
  for (const auto& f : r.frames) r.locations.push_back(w.writeFrame(f));
  w.close();
  return r;
}

int runExport(const std::vector<std::string>& args, const fs::path& log) {
  nvr::test::Process p(fs::path(NVR_EXPORT_EXE), args, log);
  const auto rc = p.wait(120000);
  if (!rc) throw std::runtime_error("nvr-export 가 120초 안에 끝나지 않았다");
  return *rc;
}

struct Mp4 {
  AVCodecID codec = AV_CODEC_ID_NONE;
  int width = 0, height = 0;
  std::vector<Bytes> packets;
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
  AVPacket* pkt = av_packet_alloc();
  while (av_read_frame(ic, pkt) >= 0) {
    m.packets.emplace_back(pkt->data, pkt->data + pkt->size);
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

class ExportTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK) << kc_last_error(); }

  std::vector<std::string> args(const Recording& r, const std::string& pass) const {
    return {"--data-dir", utf8Path(r.data_dir), "--passphrase", pass, "-o", utf8Path(out()),
            "--report",   utf8Path(report()), utf8Path(r.nvb)};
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

  ASSERT_EQ(runExport(args(r, kPass), log()), 0) << readText(log());
  const Mp4 m = readMp4(out());
  EXPECT_EQ(m.codec, codec == Codec::H264 ? AV_CODEC_ID_H264 : AV_CODEC_ID_HEVC);
  EXPECT_EQ(m.width, kWidth);
  EXPECT_EQ(m.height, kHeight);
  ASSERT_EQ(m.packets.size(), size_t(kFrames));
  EXPECT_EQ(m.keyframes, kFrames / kGop);
  for (size_t i = 0; i < m.packets.size(); ++i)
    ASSERT_EQ(nalsOfLengthPrefixed(m.packets[i]), nalsOfAnnexB(r.frames[i].data)) << "패킷 " << i;

  const auto j = nlohmann::json::parse(readText(report()));
  EXPECT_EQ(j["ok"], true);
  EXPECT_EQ(j["output_sha256"], sha256Hex(readBytes(out())));
  EXPECT_EQ(j["auth_failed"], 0);
  EXPECT_EQ(j["header_mac_ok"], true);
  EXPECT_EQ(j["truncated"], false);
  EXPECT_EQ(j["frames"], kFrames);
  EXPECT_EQ(j["keyframes"], kFrames / kGop);
}

INSTANTIATE_TEST_SUITE_P(Codecs, ExportCodecTest, ::testing::Values(Codec::H264, Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });

TEST_F(ExportTest, TamperedRecordIsReportedAndRestIsExported) {
  const Recording r = record(Codec::H264, tmp_.path());
  // 키프레임이 아닌 프레임 하나의 payload 1바이트를 바꾼다.
  const int victim = 45;
  ASSERT_FALSE(r.frames[victim].key);
  {
    std::fstream f(r.nvb, std::ios::binary | std::ios::in | std::ios::out);
    const auto at = static_cast<std::streamoff>(r.locations[victim].offset + kRecordHeaderSize + 10);
    f.seekg(at);
    const char c = static_cast<char>(f.get() ^ 0x01);
    f.seekp(at);
    f.put(c);
    ASSERT_TRUE(f.good());
  }

  ASSERT_EQ(runExport(args(r, kPass), log()), 3) << readText(log());
  const auto j = nlohmann::json::parse(readText(report()));
  EXPECT_EQ(j["ok"], false);
  EXPECT_EQ(j["auth_failed"], 1);
  EXPECT_EQ(j["header_mac_ok"], true);
  EXPECT_EQ(j["truncated"], false);
  EXPECT_EQ(j["output_sha256"], sha256Hex(readBytes(out())));

  const Mp4 m = readMp4(out());
  ASSERT_EQ(m.packets.size(), size_t(kFrames - 1));
  EXPECT_EQ(m.keyframes, kFrames / kGop);
  for (size_t i = 0, src = 0; i < m.packets.size(); ++i, ++src) {
    if (src == victim) ++src;
    ASSERT_EQ(nalsOfLengthPrefixed(m.packets[i]), nalsOfAnnexB(r.frames[src].data)) << "패킷 " << i;
  }
}

TEST_F(ExportTest, RangeStartsAtFirstKeyframe) {
  const Recording r = record(Codec::H264, tmp_.path());
  // [프레임 10, 프레임 70) → 첫 키프레임인 프레임 30 부터 69 까지
  auto a = args(r, kPass);
  for (const auto& s : {std::string("--from"), std::to_string(r.frames[10].ts_us), std::string("--to"),
                        std::to_string(r.frames[70].ts_us)})
    a.push_back(s);
  ASSERT_EQ(runExport(a, log()), 0) << readText(log());
  const Mp4 m = readMp4(out());
  ASSERT_EQ(m.packets.size(), 40u);
  EXPECT_EQ(m.keyframes, 2);
  EXPECT_EQ(nalsOfLengthPrefixed(m.packets.front()), nalsOfAnnexB(r.frames[30].data));
  EXPECT_EQ(nalsOfLengthPrefixed(m.packets.back()), nalsOfAnnexB(r.frames[69].data));
  const auto j = nlohmann::json::parse(readText(report()));
  EXPECT_EQ(j["start_us"], r.frames[30].ts_us);
  EXPECT_EQ(j["end_us"], r.frames[69].ts_us);
}

TEST_F(ExportTest, WrongPassphraseFails) {
  const Recording r = record(Codec::H264, tmp_.path());
  EXPECT_EQ(runExport(args(r, "wrong-pass"), log()), 1) << readText(log());
  EXPECT_FALSE(fs::exists(out()));
  const auto j = nlohmann::json::parse(readText(report()));
  EXPECT_EQ(j["ok"], false);
  EXPECT_TRUE(j.contains("error"));
}

}  // namespace
