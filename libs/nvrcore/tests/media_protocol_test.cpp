#include <gtest/gtest.h>

#include "nvrcore/media_protocol.h"

using namespace nvr;
using namespace nvr::media;
using Bytes = std::vector<uint8_t>;

TEST(MediaProtocol, HeaderLayoutIsLittleEndian) {
  Bytes payload = {0xAA, 0xBB, 0xCC};
  Bytes m = encode(MsgType::OpenLive, 0x01020304, payload, 0x5A);
  ASSERT_EQ(m.size(), kHeaderSize + 3);
  const Bytes header = {0x4E, 0x4D, 10, 0x5A, 0x04, 0x03, 0x02, 0x01, 3, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_EQ(Bytes(m.begin(), m.begin() + 16), header);
  EXPECT_EQ(Bytes(m.begin() + 16, m.end()), payload);
}

TEST(MediaProtocol, JsonRoundTrip) {
  nlohmann::json j = {{"stream_id", 1}, {"camera", "abc"}, {"stream", "auto"}};
  Bytes m = encodeJson(MsgType::OpenLive, 0, j);
  Decoder d;
  d.feed(m.data(), m.size());
  auto msg = d.next();
  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg->header.type, MsgType::OpenLive);
  EXPECT_EQ(msg->header.stream_id, 0u);
  EXPECT_EQ(msg->header.payload_len, m.size() - kHeaderSize);
  EXPECT_EQ(msg->json(), j);
  EXPECT_FALSE(d.next().has_value());
  EXPECT_FALSE(d.failed());
}

TEST(MediaProtocol, FramePayloadRoundTrip) {
  Bytes au = {0, 0, 0, 1, 0x65, 0x88, 0x84};
  FrameMeta meta{-1234567890123LL, kFrameKey | kFrameDiscontinuity, Codec::H265};
  Bytes m = encodeFrame(7, meta, au);
  ASSERT_EQ(m.size(), kHeaderSize + kFrameMetaSize + au.size());
  // payload 머리 16B: i64 ts · u32 flags · u8 codec · 0 0 0
  EXPECT_EQ(m[kHeaderSize + 12], 2);
  EXPECT_EQ(m[kHeaderSize + 13], 0);
  EXPECT_EQ(m[kHeaderSize + 8], 9);

  Decoder d;
  d.feed(m.data(), m.size());
  auto msg = d.next();
  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg->header.type, MsgType::Frame);
  EXPECT_EQ(msg->header.stream_id, 7u);
  auto f = decodeFrame(msg->payload);
  ASSERT_TRUE(f.has_value());
  EXPECT_EQ(f->first.ts_us, meta.ts_us);
  EXPECT_EQ(f->first.frame_flags, meta.frame_flags);
  EXPECT_EQ(f->first.codec, Codec::H265);
  EXPECT_EQ(Bytes(f->second.begin(), f->second.end()), au);
  EXPECT_FALSE(decodeFrame(Bytes(15)).has_value());
}

TEST(MediaProtocol, DecoderHandlesPartialAndBackToBack) {
  Bytes stream;
  for (uint32_t i = 0; i < 5; ++i) {
    Bytes p(i * 100, static_cast<uint8_t>(i));
    Bytes m = encode(MsgType::Frame, i, p);
    stream.insert(stream.end(), m.begin(), m.end());
  }
  Bytes ping = encode(MsgType::Ping, 0, {});
  stream.insert(stream.end(), ping.begin(), ping.end());

  // 1바이트씩 넣어도, 한 번에 넣어도 같은 메시지가 나온다.
  for (size_t chunk : {size_t(1), size_t(7), stream.size()}) {
    Decoder d;
    std::vector<Message> got;
    for (size_t off = 0; off < stream.size(); off += chunk) {
      d.feed(stream.data() + off, std::min(chunk, stream.size() - off));
      while (auto m = d.next()) got.push_back(std::move(*m));
    }
    ASSERT_EQ(got.size(), 6u) << chunk;
    for (uint32_t i = 0; i < 5; ++i) {
      EXPECT_EQ(got[i].header.stream_id, i);
      EXPECT_EQ(got[i].payload, Bytes(i * 100, static_cast<uint8_t>(i)));
    }
    EXPECT_EQ(got[5].header.type, MsgType::Ping);
    EXPECT_TRUE(got[5].payload.empty());
    EXPECT_EQ(got[5].json(), nullptr);
    EXPECT_FALSE(d.failed());
  }
}

TEST(MediaProtocol, TruncatedInputWaits) {
  Bytes m = encode(MsgType::Eos, 3, Bytes(50, 1));
  Decoder d;
  d.feed(m.data(), 10);  // 헤더도 덜 왔다
  EXPECT_FALSE(d.next().has_value());
  d.feed(m.data() + 10, m.size() - 11);  // 마지막 1바이트가 모자란다
  EXPECT_FALSE(d.next().has_value());
  EXPECT_FALSE(d.failed());
  d.feed(m.data() + m.size() - 1, 1);
  auto msg = d.next();
  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg->payload.size(), 50u);
}

TEST(MediaProtocol, BadMagicFails) {
  Bytes good = encode(MsgType::Pong, 0, {});
  Bytes bad = good;
  bad[0] = 'X';
  Decoder d;
  d.feed(bad.data(), bad.size());
  EXPECT_FALSE(d.next().has_value());
  EXPECT_TRUE(d.failed());
  // 한 번 실패하면 뒤에 정상 메시지가 와도 내지 않는다(스트림 동기가 깨졌다).
  d.feed(good.data(), good.size());
  EXPECT_FALSE(d.next().has_value());
  EXPECT_TRUE(d.failed());
}

TEST(MediaProtocol, OversizedPayloadFails) {
  Bytes m = encode(MsgType::Frame, 1, {});
  uint32_t len = kMaxPayload + 1;
  for (int i = 0; i < 4; ++i) m[8 + i] = static_cast<uint8_t>(len >> (8 * i));
  Decoder d;
  d.feed(m.data(), m.size());
  EXPECT_FALSE(d.next().has_value());
  EXPECT_TRUE(d.failed());

  // kMaxPayload 딱 맞는 길이는 받는다(헤더만 보고 기다린다).
  Bytes ok = encode(MsgType::Frame, 1, {});
  for (int i = 0; i < 4; ++i) ok[8 + i] = static_cast<uint8_t>(kMaxPayload >> (8 * i));
  Decoder d2;
  d2.feed(ok.data(), ok.size());
  EXPECT_FALSE(d2.next().has_value());
  EXPECT_FALSE(d2.failed());

  EXPECT_THROW(encode(MsgType::Frame, 1, Bytes(kMaxPayload + 1)), std::length_error);
}
