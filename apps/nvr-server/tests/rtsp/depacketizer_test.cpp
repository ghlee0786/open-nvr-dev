#include <gtest/gtest.h>

#include <vector>

#include <memory>

#include "rtsp/depacketizer.h"
#include "rtsp/frame_pool.h"

using namespace nvr::server::rtsp;
using Bytes = std::vector<uint8_t>;

namespace {

Bytes annexB(std::initializer_list<Bytes> nals) {
  Bytes out;
  for (const auto& n : nals) {
    out.insert(out.end(), {0, 0, 0, 1});
    out.insert(out.end(), n.begin(), n.end());
  }
  return out;
}

Bytes body(uint8_t h0, size_t n, uint8_t seed) {
  Bytes b = {h0};
  for (size_t i = 0; i < n; ++i) b.push_back(static_cast<uint8_t>(seed + i * 7));
  return b;
}

// RTP 헤더(V=2, PT=96, SSRC 0x11223344)를 붙인 뒤 parseRtp 로 다시 읽어 넣는다.
class Feeder {
 public:
  Feeder(nvr::Codec codec, nvr::nal::ParamSets ps = {})
      : d_(codec, std::move(ps), [this](AccessUnit&& au) { aus.push_back(std::move(au)); }) {}

  void send(uint32_t ts, bool marker, const Bytes& payload) {
    Bytes pkt = {0x80, static_cast<uint8_t>((marker ? 0x80 : 0) | 96), static_cast<uint8_t>(seq_ >> 8),
                 static_cast<uint8_t>(seq_), static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                 static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts), 0x11, 0x22, 0x33, 0x44};
    pkt.insert(pkt.end(), payload.begin(), payload.end());
    ++seq_;
    auto p = parseRtp(pkt);
    ASSERT_TRUE(p);
    ASSERT_EQ(p->timestamp, ts);
    ASSERT_EQ(p->marker, marker);
    d_.push(*p);
  }
  void skip(int n = 1) { seq_ = static_cast<uint16_t>(seq_ + n); }
  void setSeq(uint16_t s) { seq_ = s; }
  uint64_t lost() const { return d_.lost(); }

  std::vector<AccessUnit> aus;

 private:
  Depacketizer d_;
  uint16_t seq_ = 65530;  // 시퀀스 감김도 지나가게
};

// H.264 FU-A 로 NAL 을 세 조각 낸다.
std::vector<Bytes> fuA(const Bytes& nal) {
  const uint8_t ind = (nal[0] & 0xE0) | 28, type = nal[0] & 0x1F;
  Bytes rest(nal.begin() + 1, nal.end());
  size_t third = rest.size() / 3;
  std::vector<Bytes> out;
  for (int i = 0; i < 3; ++i) {
    size_t a = i * third, b = i == 2 ? rest.size() : (i + 1) * third;
    uint8_t hdr = type | (i == 0 ? 0x80 : 0) | (i == 2 ? 0x40 : 0);
    Bytes frag = {ind, hdr};
    frag.insert(frag.end(), rest.begin() + a, rest.begin() + b);
    out.push_back(frag);
  }
  return out;
}

// H.265 FU(PayloadHdr type 49)로 세 조각
std::vector<Bytes> fu265(const Bytes& nal) {
  const uint8_t type = (nal[0] >> 1) & 0x3F;
  const uint8_t ph0 = static_cast<uint8_t>((nal[0] & 0x81) | (49 << 1)), ph1 = nal[1];
  Bytes rest(nal.begin() + 2, nal.end());
  size_t third = rest.size() / 3;
  std::vector<Bytes> out;
  for (int i = 0; i < 3; ++i) {
    size_t a = i * third, b = i == 2 ? rest.size() : (i + 1) * third;
    uint8_t fu = type | (i == 0 ? 0x80 : 0) | (i == 2 ? 0x40 : 0);
    Bytes frag = {ph0, ph1, fu};
    frag.insert(frag.end(), rest.begin() + a, rest.begin() + b);
    out.push_back(frag);
  }
  return out;
}

Bytes aggregate(Bytes header, std::initializer_list<Bytes> nals) {
  for (const auto& n : nals) {
    header.push_back(static_cast<uint8_t>(n.size() >> 8));
    header.push_back(static_cast<uint8_t>(n.size()));
    header.insert(header.end(), n.begin(), n.end());
  }
  return header;
}

const Bytes kSps = {0x67, 0x42, 0xC0, 0x1F, 0x8C}, kPps = {0x68, 0xCE, 0x3C, 0x80};

}  // namespace

TEST(Depacketizer, ParseRtpSkipsCsrcExtensionAndPadding) {
  // CC=1 · X=1 · P=1: 12 + CSRC 4 + 확장(4 + 4) + 페이로드 2 + 패딩 3
  Bytes pkt = {0xB1, 0xE0, 0x00, 0x05, 0, 0, 0, 9, 1, 2, 3, 4, 9, 9, 9, 9, 0xBE, 0xDE, 0, 1, 7, 7, 7, 7, 0xAA, 0xBB,
               0, 0, 3};
  auto p = parseRtp(pkt);
  ASSERT_TRUE(p);
  EXPECT_TRUE(p->marker);
  EXPECT_EQ(p->payload_type, 96);
  EXPECT_EQ(p->seq, 5);
  EXPECT_EQ(p->timestamp, 9u);
  EXPECT_EQ(Bytes(p->payload.begin(), p->payload.end()), (Bytes{0xAA, 0xBB}));
  EXPECT_FALSE(parseRtp(Bytes{0x40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));  // 버전 1
  EXPECT_FALSE(parseRtp(Bytes{0x80, 0}));
}

TEST(Depacketizer, H264StapAFuAAndSingle) {
  Feeder f(nvr::Codec::H264);
  const Bytes idr = body(0x65, 3000, 1), p1 = body(0x41, 100, 2), p2 = body(0x41, 90, 3);
  f.send(1000, false, aggregate({0x78}, {kSps, kPps}));  // STAP-A(NRI 3, type 24)
  auto frags = fuA(idr);
  f.send(1000, false, frags[0]);
  f.send(1000, false, frags[1]);
  f.send(1000, true, frags[2]);
  f.send(4000, true, p1);
  // 마커 없이 타임스탬프가 바뀌어도 AU 가 끝난다.
  f.send(7000, false, p2);
  f.send(10000, false, p1);
  ASSERT_EQ(f.aus.size(), 3u);
  EXPECT_TRUE(f.aus[0].key);
  EXPECT_EQ(f.aus[0].rtp_ts, 1000u);
  EXPECT_EQ(f.aus[0].data, annexB({kSps, kPps, idr}));
  EXPECT_FALSE(f.aus[1].key);
  EXPECT_EQ(f.aus[1].data, annexB({p1}));
  EXPECT_EQ(f.aus[2].rtp_ts, 7000u);
  EXPECT_EQ(f.aus[2].data, annexB({p2}));
  EXPECT_EQ(f.lost(), 0u);
}

TEST(Depacketizer, H264LossDropsUntilNextIdrAndPrependsParamSets) {
  nvr::nal::ParamSets sdp;
  sdp.sps = kSps;
  sdp.pps = kPps;
  Feeder f(nvr::Codec::H264, sdp);
  const Bytes idr = body(0x65, 600, 1), p = body(0x41, 600, 2);
  f.send(1000, true, idr);  // SDP 파라미터셋을 앞에 붙인다
  auto frags = fuA(p);
  f.send(4000, false, frags[0]);
  f.skip();  // 가운데 조각 손실
  f.send(4000, true, frags[2]);
  f.send(7000, true, p);  // 손실 뒤 IDR 전까지는 버린다
  f.send(10000, true, p);
  f.send(13000, true, idr);
  f.send(16000, true, p);
  ASSERT_EQ(f.aus.size(), 3u);
  EXPECT_EQ(f.aus[0].data, annexB({kSps, kPps, idr}));
  EXPECT_TRUE(f.aus[1].key);
  EXPECT_EQ(f.aus[1].rtp_ts, 13000u);
  EXPECT_EQ(f.aus[1].data, annexB({kSps, kPps, idr}));
  EXPECT_EQ(f.aus[2].rtp_ts, 16000u);
  EXPECT_EQ(f.lost(), 1u);
}

TEST(Depacketizer, StartsAtKeyframeAndNeedsParamSets) {
  Feeder f(nvr::Codec::H264);
  const Bytes idr = body(0x65, 600, 1), p = body(0x41, 60, 2);
  auto frags = fuA(idr);
  f.send(1000, false, frags[1]);  // 중간 조각부터 받기 시작
  f.send(1000, true, frags[2]);
  f.send(4000, true, p);
  f.send(7000, true, idr);  // 파라미터셋을 아직 모른다 → 낼 수 없다
  f.send(10000, false, kSps);
  f.send(10000, false, kPps);
  f.send(10000, true, idr);  // 대역 내 파라미터셋과 함께
  f.send(13000, true, p);
  ASSERT_EQ(f.aus.size(), 2u);
  EXPECT_TRUE(f.aus[0].key);
  EXPECT_EQ(f.aus[0].data, annexB({kSps, kPps, idr}));
  EXPECT_FALSE(f.aus[1].key);
}

// AU 는 마지막 패킷의 수신 시각을 들고, 버퍼는 풀에서 와서 참조가 사라지면 풀로 돌아간다(PRD R18).
TEST(Depacketizer, RxTimeAndPooledBuffers) {
  auto pool = std::make_shared<FramePool>(4096, 4);
  std::vector<AccessUnit> aus;
  nvr::nal::ParamSets ps;
  ps.sps = kSps;
  ps.pps = kPps;
  Depacketizer d(nvr::Codec::H264, ps, [&](AccessUnit&& au) { aus.push_back(std::move(au)); }, pool.get());
  auto pkt = [](uint16_t seq, uint32_t ts, bool marker, const Bytes& payload) {
    RtpPacket p;
    p.seq = seq;
    p.timestamp = ts;
    p.marker = marker;
    p.payload = payload;
    return p;
  };
  const Bytes idr = body(0x65, 3000, 1), p1 = body(0x41, 100, 2);
  auto frags = fuA(idr);
  d.push(pkt(1, 1000, false, frags[0]), 100);
  d.push(pkt(2, 1000, false, frags[1]), 200);
  d.push(pkt(3, 1000, true, frags[2]), 300);
  // 마커 없는 카메라: 다음 타임스탬프의 첫 패킷이 오는 즉시 앞 AU 를 낸다.
  d.push(pkt(4, 4000, false, p1), 400);
  ASSERT_EQ(aus.size(), 1u);
  d.push(pkt(5, 7000, false, p1), 500);
  ASSERT_EQ(aus.size(), 2u);
  EXPECT_EQ(aus[0].rx_us, 300);
  EXPECT_EQ(aus[1].rx_us, 400);
  EXPECT_EQ(aus[0].data, annexB({kSps, kPps, idr}));  // 파라미터셋은 IDR 앞에 한 번에 조립

  // 풀 버퍼를 참조 카운트 프레임으로 감싸고, 마지막 참조가 사라지면 같은 버퍼가 풀로 돌아온다.
  EXPECT_GE(aus[0].data.capacity(), 4096u);
  const uint8_t* mem = aus[0].data.data();
  nvr::Frame f;
  f.data = std::move(aus[0].data);
  auto shared = pool->share(std::move(f));
  auto copy = shared;
  shared.reset();
  EXPECT_EQ(pool->freeCount(), 0u);
  copy.reset();
  ASSERT_EQ(pool->freeCount(), 1u);
  EXPECT_EQ(pool->acquire().data(), mem);
}

TEST(Depacketizer, SequenceRestartIsFollowed) {
  nvr::nal::ParamSets sdp;
  sdp.sps = kSps;
  sdp.pps = kPps;
  Feeder f(nvr::Codec::H264, sdp);
  const Bytes idr = body(0x65, 60, 1), p = body(0x41, 60, 2);
  f.send(1000, true, idr);
  f.send(4000, true, p);
  // 송신 쪽이 시퀀스를 한참 뒤 번호로 새로 시작했다(인코더 재시작 등). 첫 패킷은 버리고 이어지는 패킷부터 따른다.
  f.setSeq(65000);  // 기대 번호(65532)보다 532 뒤
  f.send(7000, true, p);
  f.send(10000, true, p);  // 재시작으로 받아들이지만 키프레임을 기다린다
  f.send(13000, true, idr);
  f.send(16000, true, p);
  ASSERT_EQ(f.aus.size(), 4u);
  EXPECT_EQ(f.aus[2].rtp_ts, 13000u);
  EXPECT_TRUE(f.aus[2].key);
  EXPECT_EQ(f.aus[3].rtp_ts, 16000u);
}

TEST(Depacketizer, H265ApFuAndLoss) {
  const Bytes vps = {0x40, 0x01, 0x0C, 0x01}, sps = {0x42, 0x01, 0x01, 0x60}, pps = {0x44, 0x01, 0xC0, 0x62};
  const Bytes idr = body(0x26, 2000, 5), trail = body(0x02, 500, 6);
  Bytes idr_nal = idr, trail_nal = trail;
  idr_nal.insert(idr_nal.begin() + 1, 0x01);  // 2바이트 NAL 헤더
  trail_nal.insert(trail_nal.begin() + 1, 0x01);
  Feeder f(nvr::Codec::H265);
  f.send(1000, false, aggregate({0x60, 0x01}, {vps, sps, pps}));  // AP(type 48)
  auto frags = fu265(idr_nal);
  for (size_t i = 0; i < frags.size(); ++i) f.send(1000, i + 1 == frags.size(), frags[i]);
  f.send(4000, true, trail_nal);
  auto tf = fu265(trail_nal);
  f.send(7000, false, tf[0]);
  f.skip(2);
  f.send(7000, true, tf[2]);
  f.send(10000, true, trail_nal);
  for (size_t i = 0; i < frags.size(); ++i) f.send(13000, i + 1 == frags.size(), frags[i]);
  ASSERT_EQ(f.aus.size(), 3u);
  EXPECT_TRUE(f.aus[0].key);
  EXPECT_EQ(f.aus[0].data, annexB({vps, sps, pps, idr_nal}));
  EXPECT_FALSE(f.aus[1].key);
  EXPECT_EQ(f.aus[1].data, annexB({trail_nal}));
  EXPECT_TRUE(f.aus[2].key);
  EXPECT_EQ(f.aus[2].rtp_ts, 13000u);
  EXPECT_EQ(f.aus[2].data, annexB({vps, sps, pps, idr_nal}));
  EXPECT_EQ(f.lost(), 2u);
}

// PRD R23: AU 16 MiB − 32 바이트(끼워 넣은 파라미터셋 · 시작 코드 포함) 통과, 한 바이트 더 크면 버리고 다음 키프레임까지 건너뛴다.
TEST(Depacketizer, AuSizeLimitBoundary) {
  nvr::nal::ParamSets sdp;
  sdp.sps = kSps;
  sdp.pps = kPps;
  Feeder f(nvr::Codec::H264, sdp);
  const size_t overhead = 4 + kSps.size() + 4 + kPps.size() + 4;
  auto sendIdr = [&](uint32_t ts, size_t au_bytes) {
    auto frags = fuA(body(0x65, au_bytes - overhead - 1, 1));
    for (size_t i = 0; i < frags.size(); ++i) f.send(ts, i + 1 == frags.size(), frags[i]);
  };
  sendIdr(1000, kMaxAuBytes);
  ASSERT_EQ(f.aus.size(), 1u);
  EXPECT_EQ(f.aus[0].data.size(), kMaxAuBytes);
  sendIdr(4000, kMaxAuBytes + 1);
  EXPECT_EQ(f.aus.size(), 1u);
  f.send(7000, true, body(0x41, 100, 2));  // 키프레임을 기다리는 중이라 버린다
  EXPECT_EQ(f.aus.size(), 1u);
  sendIdr(10000, 1000);
  ASSERT_EQ(f.aus.size(), 2u);
  EXPECT_TRUE(f.aus[1].key);
  EXPECT_EQ(f.aus[1].data.size(), 1000u);
}

// PRD R23: AU 안 NAL 1,024개 통과, 1,025개면 그 AU 를 버린다.
TEST(Depacketizer, NalCountLimitBoundary) {
  Feeder f(nvr::Codec::H264);
  auto sendAu = [&](uint32_t ts, size_t nals) {
    Bytes stap = aggregate({0x78}, {kSps, kPps});  // STAP-A 하나에 SPS · PPS · IDR 조각 (nals − 2)개
    for (size_t i = 2; i < nals; ++i) stap.insert(stap.end(), {0x00, 0x02, 0x65, 0x88});
    f.send(ts, true, stap);
  };
  sendAu(1000, kMaxAuNals);
  ASSERT_EQ(f.aus.size(), 1u);
  EXPECT_EQ(f.aus[0].data.size(), annexB({kSps, kPps}).size() + (kMaxAuNals - 2) * 6);
  sendAu(4000, kMaxAuNals + 1);
  EXPECT_EQ(f.aus.size(), 1u);
  sendAu(7000, 10);
  EXPECT_EQ(f.aus.size(), 2u);
}
