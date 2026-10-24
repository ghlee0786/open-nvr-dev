#include "support/sample_video.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>

#include "nvrcore/nal.h"
#include "support/test_support.h"

namespace nvr::client::test {

namespace fs = std::filesystem;

namespace {

std::vector<uint8_t> readBytes(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::string readText(const fs::path& p) {
  const auto b = readBytes(p);
  return {b.begin(), b.end()};
}

int nalType(nvr::Codec codec, std::span<const uint8_t> nal) {
  return codec == nvr::Codec::H264 ? nal[0] & 0x1F : (nal[0] >> 1) & 0x3F;
}

// NAL 들을 액세스 유닛으로 묶는다(apps/nvr-export/tests/export_test.cpp 와 같은 규칙).
// 앞 AU 에 이미 VCL 이 있으면 AUD · 파라미터셋 · prefix SEI 나 '그림의 첫 슬라이스'가 새 AU 를 연다 —
// zerolatency libx264 는 한 그림을 여러 슬라이스로 나누므로 VCL 마다 자르면 안 된다.
std::vector<std::vector<std::span<const uint8_t>>> splitAccessUnits(nvr::Codec codec,
                                                                    std::span<const uint8_t> stream) {
  std::vector<std::vector<std::span<const uint8_t>>> aus;
  std::vector<std::span<const uint8_t>> cur;
  bool has_vcl = false;
  for (auto nal : nvr::nal::splitAnnexB(stream)) {
    if (nal.empty()) continue;
    const int t = nalType(codec, nal);
    bool vcl, first_slice, prefix;
    if (codec == nvr::Codec::H264) {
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

std::vector<uint8_t> encodeRaw(nvr::Codec codec, int w, int h, int frames, int gop) {
  const std::string enc = nvr::test::pickEncoder(codec);
  nvr::test::TempDir dir;
  const fs::path out = dir.path() / (codec == nvr::Codec::H264 ? "sample.h264" : "sample.h265");
  std::vector<std::string> args = {"-hide_banner", "-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                                   "testsrc=size=" + std::to_string(w) + "x" + std::to_string(h) + ":rate=30",
                                   "-frames:v", std::to_string(frames), "-c:v", enc};
  for (auto& a : nvr::test::encoderArgs(enc, gop)) args.push_back(a);
  for (const char* a : {"-f", codec == nvr::Codec::H264 ? "h264" : "hevc"}) args.emplace_back(a);
  args.push_back(nvr::test::utf8Path(out));
  const fs::path log = dir.path() / "ffmpeg.log";
  nvr::test::Process p(nvr::test::ffmpegExe(), args, log);
  const auto rc = p.wait(120000);
  if (rc != 0) throw std::runtime_error("ffmpeg(" + enc + ") 인코딩 실패: " + readText(log));
  auto raw = readBytes(out);
  if (raw.empty()) throw std::runtime_error("ffmpeg(" + enc + ") 가 빈 스트림을 만들었다");
  return raw;
}

}  // namespace

std::vector<EncodedFrame> makeSampleStream(nvr::Codec codec, int w, int h, int frames, int gop) {
  static std::mutex mu;
  static std::map<std::tuple<nvr::Codec, int, int, int, int>, std::vector<EncodedFrame>> cache;
  std::lock_guard lk(mu);
  const auto key = std::make_tuple(codec, w, h, frames, gop);
  if (auto it = cache.find(key); it != cache.end()) return it->second;

  const auto raw = encodeRaw(codec, w, h, frames, gop);
  std::vector<EncodedFrame> out;
  nvr::nal::ParamSets ps;
  for (const auto& au : splitAccessUnits(codec, raw)) {
    std::vector<uint8_t> data;
    for (auto nal : au) {
      constexpr uint8_t kStartCode[] = {0, 0, 0, 1};
      data.insert(data.end(), std::begin(kStartCode), std::end(kStartCode));
      data.insert(data.end(), nal.begin(), nal.end());
    }
    nvr::nal::collectParamSets(codec, data, ps);
    EncodedFrame f;
    f.stream_id = 1;
    f.codec = codec;
    f.ts_us = static_cast<int64_t>(out.size()) * 1'000'000 / 30;
    f.key = nvr::nal::isKeyframe(codec, data);
    if (f.key) data = nvr::nal::prependParamSets(codec, ps, data);
    f.data = std::make_shared<const std::vector<uint8_t>>(std::move(data));
    out.push_back(std::move(f));
  }
  if (out.empty() || !out.front().key)
    throw std::runtime_error("인코딩한 시험 영상이 키 프레임으로 시작하지 않는다");
  return cache[key] = out;
}

}  // namespace nvr::client::test
