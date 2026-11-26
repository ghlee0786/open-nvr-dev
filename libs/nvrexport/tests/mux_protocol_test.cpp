// NVMX/1 시험(PRD R22.5 · E3-3): Writer → Reader 왕복 · 잘린 입력 · 16 MiB 상한 · 순서 · 형식 오류 · 파일 이름 검사.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrexport/mux_protocol.h"

using namespace nvr::exports;
using namespace nvr::exports::nvmx;

namespace {

using Bytes = std::vector<uint8_t>;

// 한 번에 3바이트까지만 내주는 입력 — 짧은 읽기도 이어 붙이는지 본다.
Reader readerOf(const Bytes& b) {
  auto pos = std::make_shared<size_t>(0);
  return Reader([&b, pos](uint8_t* buf, size_t n) {
    const size_t k = std::min({n, size_t{3}, b.size() - *pos});
    std::memcpy(buf, b.data() + *pos, k);
    *pos += k;
    return k;
  });
}

Writer writerTo(Bytes& out) {
  return Writer([&out](std::span<const uint8_t> s) { out.insert(out.end(), s.begin(), s.end()); });
}

BeginFile begin(int n, const std::string& name) {
  BeginFile b;
  b.n = n;
  b.name = name;
  b.codec = nvr::Codec::H265;
  b.creation_time_us = 1'792'000'000'123'456;
  b.camera = "로비 카메라";
  b.watermark = "subtitle";
  b.watermark_text = "반출: tester";
  b.tz_offset_min = 540;
  return b;
}

// 머리 + 메시지 하나(type · len · payload)
Bytes raw(uint8_t type, uint32_t len, const Bytes& payload = {}) {
  Bytes b = {'N', 'V', 'M', 'X', 1, 0, 0, 0, type};
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(len >> (8 * i)));
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}

void expectError(const Bytes& b, int reads = 4) {
  auto r = readerOf(b);
  EXPECT_THROW(
      {
        for (int i = 0; i < reads; ++i) r.next();
      },
      ProtocolError);
}

}  // namespace

TEST(NvmxProtocol, RoundTripKeepsFilesFramesAndFlags) {
  Bytes out;
  auto w = writerTo(out);
  w.beginFile(begin(1, "cam_20261026_090000-090100.mp4"));
  ExportFrame f;
  f.ts_us = 1'792'000'000'500'000;
  f.key = true;
  f.discontinuity = true;
  f.annexb = {0, 0, 0, 1, 0x40, 0x01};
  w.frame(f);
  w.endFile();
  w.end();

  auto r = readerOf(out);
  const auto m1 = r.next();
  ASSERT_EQ(m1.type, MsgType::BeginFile);
  EXPECT_EQ(m1.begin.name, "cam_20261026_090000-090100.mp4");
  EXPECT_EQ(m1.begin.codec, nvr::Codec::H265);
  EXPECT_EQ(m1.begin.camera, "로비 카메라");
  EXPECT_EQ(m1.begin.tz_offset_min, 540);
  const auto m2 = r.next();
  ASSERT_EQ(m2.type, MsgType::Frame);
  EXPECT_EQ(m2.frame.ts_us, f.ts_us);
  EXPECT_TRUE(m2.frame.key);
  EXPECT_TRUE(m2.frame.discontinuity);
  EXPECT_EQ(m2.frame.codec, nvr::Codec::H265);  // 파일의 BEGIN_FILE codec
  EXPECT_EQ(m2.frame.annexb, f.annexb);
  EXPECT_EQ(r.next().type, MsgType::EndFile);
  EXPECT_EQ(r.next().type, MsgType::End);
  EXPECT_THROW(r.next(), ProtocolError);  // END 뒤에 다시 읽기
}

TEST(NvmxProtocol, BrokenLengthOrderAndTrailingBytesAreErrors) {
  expectError({'N', 'V', 'M', 'X', 2, 0, 0, 0});                    // 모르는 판
  expectError(raw(2, 12, Bytes(12)));                               // BEGIN_FILE 앞 FRAME
  expectError(raw(3, 0));                                           // BEGIN_FILE 앞 END_FILE
  expectError(raw(9, 0));                                           // 모르는 메시지
  expectError(raw(1, 100, Bytes(10)));                              // 길이만큼 오지 않음(잘림)
  expectError(raw(1, 2, {'{', '}'}));                               // BEGIN_FILE 필드 없음
  Bytes trailing = raw(0, 0);
  trailing.push_back(0x42);
  expectError(trailing, 1);  // END 뒤 바이트
  Bytes end_with_payload = raw(0, 1, {0});
  expectError(end_with_payload, 1);  // END 의 payload 는 비어야 한다
  // BEGIN_FILE 의 name 이 출력 폴더 밖을 가리킨다(리뷰 e56c MAJOR — 카메라 이름이 자식의 파일 경로가 된다) — 읽기 · 쓰기 둘 다 거절
  for (const char* name : {"../x.mp4", "..\\x.mp4", "a/b.mp4", "a\\b.mp4", "C:x.mp4", "D:\\x.mp4"}) {
    const std::string evil = nlohmann::json{{"n", 1},
                                            {"name", name},
                                            {"codec", "h264"},
                                            {"creation_time_us", 0},
                                            {"camera", "c"},
                                            {"subtitles", true},
                                            {"watermark", "none"},
                                            {"watermark_text", ""},
                                            {"tz_offset_min", 0}}
                                 .dump();
    expectError(raw(1, static_cast<uint32_t>(evil.size()), Bytes(evil.begin(), evil.end())), 1);
    Bytes out;
    auto w = writerTo(out);
    EXPECT_THROW(w.beginFile(begin(1, name)), ProtocolError) << name;
  }
}

TEST(NvmxProtocol, MessagesOver16MiBAreRejected) {
  expectError(raw(1, kMaxMessage + 1), 1);  // 길이만 보고 거절(메모리를 잡지 않는다)
  Bytes out;
  auto w = writerTo(out);
  w.beginFile(begin(1, "a.mp4"));
  ExportFrame big;
  big.annexb.assign(kMaxMessage, 0);  // 머리 10바이트를 더하면 상한을 넘는다
  EXPECT_THROW(w.frame(big), ProtocolError);
}

TEST(NvmxProtocol, WriterRefusesWrongOrder) {
  Bytes out;
  auto w = writerTo(out);
  EXPECT_THROW(w.frame(ExportFrame{}), ProtocolError);
  EXPECT_THROW(w.endFile(), ProtocolError);
  w.beginFile(begin(1, "a.mp4"));
  EXPECT_THROW(w.beginFile(begin(2, "b.mp4")), ProtocolError);
  EXPECT_THROW(w.end(), ProtocolError);
}

TEST(NvmxProtocol, SafeFileNameRejectsPathsAndControlCharacters) {
  EXPECT_TRUE(safeFileName("로비_20261026_090000-090100.mp4"));
  for (const char* bad : {"", "../x.mp4", "a/b.mp4", "a\\b.mp4", "C:x.mp4", "a\x01.mp4", "..", "x..mp4"})
    EXPECT_FALSE(safeFileName(bad)) << bad;
}
