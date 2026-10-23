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
  auto f = decodeFrame(msg->header, msg->payload);
  ASSERT_TRUE(f.has_value());
  EXPECT_EQ(f->first.ts_us, meta.ts_us);
  EXPECT_EQ(f->first.frame_flags, meta.frame_flags);
  EXPECT_EQ(f->first.codec, Codec::H265);
  EXPECT_FALSE(f->first.times);
  EXPECT_EQ(Bytes(f->second.begin(), f->second.end()), au);
  EXPECT_FALSE(decodeFrame(Header{MsgType::Frame}, Bytes(15)).has_value());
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
  uint32_t len = kMaxS2CPayload + 1;
  for (int i = 0; i < 4; ++i) m[8 + i] = static_cast<uint8_t>(len >> (8 * i));
  Decoder d;
  d.feed(m.data(), m.size());
  EXPECT_FALSE(d.next().has_value());
  EXPECT_TRUE(d.failed());

  // kMaxS2CPayload(기본 상한) 딱 맞는 길이는 받는다(헤더만 보고 기다린다).
  Bytes ok = encode(MsgType::Frame, 1, {});
  for (int i = 0; i < 4; ++i) ok[8 + i] = static_cast<uint8_t>(kMaxS2CPayload >> (8 * i));
  Decoder d2;
  d2.feed(ok.data(), ok.size());
  EXPECT_FALSE(d2.next().has_value());
  EXPECT_FALSE(d2.failed());

  EXPECT_THROW(encode(MsgType::Frame, 1, Bytes(kMaxS2CPayload + 1)), std::length_error);
}

// ---------------------------------------------------------------- FRAME 오프셋 표(PRD R13.3.1)

namespace {

const Bytes kAu = {0, 0, 0, 1, 0x65};

// 메시지에서 헤더를 뗀 payload
Bytes payloadOf(const Bytes& m) { return Bytes(m.begin() + kHeaderSize, m.end()); }

}  // namespace

TEST(MediaProtocol, FrameWithoutTimesFixedBytes) {
  FrameMeta meta{0x0102030405060708LL, kFrameKey | kFrameCatchUp, Codec::H264};
  Bytes m = encodeFrame(0x0A0B0C0D, meta, kAu);
  const Bytes header = {0x4E, 0x4D, 21, 0x00, 0x0D, 0x0C, 0x0B, 0x0A, 16 + 5, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_EQ(Bytes(m.begin(), m.begin() + 16), header);
  const Bytes payload = {
      0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,  // 0  ts_us
      0x11, 0x00, 0x00, 0x00,                          // 8  frame_flags = KEY | CATCH_UP
      0x01, 0x00, 0x00, 0x00,                          // 12 codec H264 · reserved
      0x00, 0x00, 0x00, 0x01, 0x65,                    // 16 Annex-B(확장 없음)
  };
  EXPECT_EQ(payloadOf(m), payload);

  Header h{MsgType::Frame, m[3], 0x0A0B0C0D, static_cast<uint32_t>(payload.size())};
  auto f = decodeFrame(h, payload);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->first.ts_us, meta.ts_us);
  EXPECT_EQ(f->first.frame_flags, meta.frame_flags);
  EXPECT_EQ(f->first.codec, Codec::H264);
  EXPECT_FALSE(f->first.times);
  EXPECT_EQ(Bytes(f->second.begin(), f->second.end()), kAu);
}

TEST(MediaProtocol, FrameWithTimesFixedBytes) {
  FrameMeta meta{-2, kFrameKey, Codec::H265, std::pair<int64_t, int64_t>{0x1112131415161718LL, 0x2122232425262728LL}};
  Bytes m = encodeFrame(9, meta, kAu);
  const Bytes header = {0x4E, 0x4D, 21, kMsgFlagFrameTimes, 9, 0, 0, 0, 32 + 5, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_EQ(Bytes(m.begin(), m.begin() + 16), header);
  const Bytes payload = {
      0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  // 0  ts_us = -2
      0x01, 0x00, 0x00, 0x00,                          // 8  frame_flags = KEY
      0x02, 0x00, 0x00, 0x00,                          // 12 codec H265 · reserved
      0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11,  // 16 rx_us
      0x28, 0x27, 0x26, 0x25, 0x24, 0x23, 0x22, 0x21,  // 24 tx_us
      0x00, 0x00, 0x00, 0x01, 0x65,                    // 32 Annex-B
  };
  EXPECT_EQ(payloadOf(m), payload);
  // 송신 직전에 고쳐 쓰는 tx_us 자리는 메시지 오프셋 16 + 24 다.
  EXPECT_EQ(kFrameTxOffset, 40u);
  EXPECT_EQ(Bytes(m.begin() + kFrameTxOffset, m.begin() + kFrameTxOffset + 8),
            Bytes(payload.begin() + 24, payload.begin() + 32));

  Decoder d;
  d.feed(m.data(), m.size());
  auto msg = d.next();
  ASSERT_TRUE(msg);
  EXPECT_EQ(msg->header.flags, kMsgFlagFrameTimes);
  auto f = decodeFrame(msg->header, msg->payload);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->first.ts_us, -2);
  EXPECT_EQ(f->first.frame_flags, kFrameKey);
  EXPECT_EQ(f->first.codec, Codec::H265);
  EXPECT_EQ(f->first.times, meta.times);
  EXPECT_EQ(Bytes(f->second.begin(), f->second.end()), kAu);
}

// bit0 이면 32B, 아니면 16B 보다 짧은 payload 는 프로토콜 오류다.
TEST(MediaProtocol, FrameShorterThanMetaIsRejected) {
  const Header with_times{MsgType::Frame, kMsgFlagFrameTimes};
  EXPECT_FALSE(decodeFrame(with_times, Bytes(31)));
  auto f = decodeFrame(with_times, Bytes(32));
  ASSERT_TRUE(f);
  EXPECT_TRUE(f->first.times);
  EXPECT_TRUE(f->second.empty());

  const Header plain{MsgType::Frame, 0};
  EXPECT_FALSE(decodeFrame(plain, Bytes(15)));
  auto g = decodeFrame(plain, Bytes(16));
  ASSERT_TRUE(g);
  EXPECT_FALSE(g->first.times);
  EXPECT_TRUE(g->second.empty());
}

// 예약 비트는 받는 쪽이 무시한다 — 지우지도, 다른 뜻으로 읽지도 않는다.
TEST(MediaProtocol, UnknownFlagBitsArePreserved) {
  const uint32_t flags = 0xFFFFFFE0u | kFrameKey;  // bit5~31 예약
  Bytes m = encodeFrame(1, {7, flags, Codec::H264}, kAu);
  EXPECT_EQ(Bytes(m.begin() + kHeaderSize + 8, m.begin() + kHeaderSize + 12), (Bytes{0xE1, 0xFF, 0xFF, 0xFF}));
  auto f = decodeFrame(Header{MsgType::Frame}, payloadOf(m));
  ASSERT_TRUE(f);
  EXPECT_EQ(f->first.frame_flags, flags);

  // 헤더 flags bit1~7 은 Decoder 가 그대로 두고, decodeFrame 은 bit0 만 본다.
  Bytes odd = encode(MsgType::Frame, 1, payloadOf(m), 0xFE);
  Decoder d;
  d.feed(odd.data(), odd.size());
  auto msg = d.next();
  ASSERT_TRUE(msg);
  EXPECT_EQ(msg->header.flags, 0xFE);
  auto g = decodeFrame(msg->header, msg->payload);
  ASSERT_TRUE(g);
  EXPECT_FALSE(g->first.times);
  EXPECT_EQ(Bytes(g->second.begin(), g->second.end()), kAu);

  Bytes timed = encodeFrame(1, {7, flags, Codec::H264, std::pair<int64_t, int64_t>{3, 4}}, kAu);
  auto h = decodeFrame(Header{MsgType::Frame, 0xFF}, payloadOf(timed));
  ASSERT_TRUE(h);
  EXPECT_EQ(h->first.times, (std::pair<int64_t, int64_t>{3, 4}));
  EXPECT_EQ(h->first.frame_flags, flags);
}

// 상한(R13.4)마다 payload_len == 상한은 기다리고, 상한 + 1 은 실패한다.
TEST(MediaProtocol, DecoderFailsAboveEachLimit) {
  for (uint32_t max : {kMaxPreAuthPayload, kMaxC2SPayload, kMaxS2CPayload}) {
    for (uint32_t len : {max, max + 1}) {
      Bytes m = encode(MsgType::Hello, 0, {});
      for (int i = 0; i < 4; ++i) m[8 + i] = static_cast<uint8_t>(len >> (8 * i));
      Decoder d;
      d.setMaxPayload(max);
      d.feed(m.data(), m.size());
      EXPECT_FALSE(d.next().has_value());
      EXPECT_EQ(d.failed(), len > max) << max << " " << len;
    }
  }
  EXPECT_EQ(kMaxPreAuthPayload, 4096u);
  EXPECT_EQ(kMaxC2SPayload, 65536u);
  EXPECT_EQ(kMaxS2CPayload, 16u << 20);

  // 상한은 그 뒤에 자르는 메시지부터 걸린다(서버: 인증 전 4 KiB → 인증 뒤 64 KiB).
  Bytes big = encode(MsgType::Control, 0, Bytes(5 * 1024, 0x20));
  Decoder d;
  d.setMaxPayload(kMaxC2SPayload);
  d.feed(big.data(), big.size());
  EXPECT_TRUE(d.next().has_value());
  d.setMaxPayload(kMaxPreAuthPayload);
  d.feed(big.data(), big.size());
  EXPECT_FALSE(d.next().has_value());
  EXPECT_TRUE(d.failed());
}
