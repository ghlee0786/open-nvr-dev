#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"
#include "rtsp/sdp.h"

using namespace nvr::server::rtsp;

namespace {

constexpr const char* kSdpHead = "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=No Name\r\nt=0 0\r\n";

std::string h264Track(const std::string& fmtp = "packetization-mode=1") {
  return "m=video 0 RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\na=fmtp:96 " + fmtp + "\r\n";
}

// 첫 바이트가 nal_header 이고 n 바이트인 NAL 의 base64
std::string nalB64(uint8_t nal_header, size_t n) {
  std::vector<uint8_t> nal(n, 0x5A);
  nal[0] = nal_header;
  return nvr::base64Encode(std::span<const uint8_t>(nal));
}

}  // namespace

// mediamtx(gortsplib)가 libopenh264 1280x720 게시에 준 SDP
TEST(Sdp, H264Sample) {
  auto s = parseSdp(
      "v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=No Name\r\nc=IN IP4 0.0.0.0\r\nt=0 0\r\n"
      "m=video 0 RTP/AVP 96\r\na=control:trackID=0\r\na=rtpmap:96 H264/90000\r\n"
      "a=fmtp:96 packetization-mode=1; profile-level-id=42C01F; sprop-parameter-sets=Z0LAH4xoBQBbsBAeEQjU,aM48gA==\r\n");
  ASSERT_TRUE(s);
  const SdpMedia* v = s->video();
  ASSERT_NE(v, nullptr);
  EXPECT_EQ(v->codec(), nvr::Codec::H264);
  EXPECT_EQ(v->payload_type, 96);
  EXPECT_EQ(v->clock_rate, 90000);
  EXPECT_EQ(v->control, "trackID=0");
  EXPECT_EQ(v->fmtp.at("packetization-mode"), "1");
  auto ps = v->paramSets();
  ASSERT_TRUE(ps.complete(nvr::Codec::H264));
  EXPECT_EQ(ps.pps, (std::vector<uint8_t>{0x68, 0xCE, 0x3C, 0x80}));
  auto wh = nvr::nal::spsResolution(nvr::Codec::H264, ps.sps);
  ASSERT_TRUE(wh);
  EXPECT_EQ(*wh, std::make_pair(1280, 720));
}

// mediamtx 가 libkvazaar 1280x720 게시에 준 SDP(키 순서도 그대로)
TEST(Sdp, H265Sample) {
  auto s = parseSdp(
      "v=0\no=- 0 0 IN IP4 127.0.0.1\ns=No Name\nc=IN IP4 0.0.0.0\nt=0 0\n"
      "m=audio 0 RTP/AVP 97\na=rtpmap:97 MPEG4-GENERIC/48000/2\na=control:trackID=1\n"
      "m=video 0 RTP/AVP 96\na=control:trackID=0\na=rtpmap:96 H265/90000\na=framerate:29.97\n"
      "a=fmtp:96 sprop-pps=RAHAYkYKZIA=; sprop-sps=QgECAWAAAAMAgAAAAwAAAwC6AACgAoCALRcuSTCsBAQAAAMABAAAAwB4IA==; "
      "sprop-vps=QAEMAv//AWAAAAMAgAAAAwAAAwC6AAAsCQ==\n");
  ASSERT_TRUE(s);
  ASSERT_EQ(s->media.size(), 2u);
  EXPECT_EQ(s->media[0].codec(), nvr::Codec::Unknown);
  const SdpMedia* v = s->video();
  ASSERT_NE(v, nullptr);
  EXPECT_EQ(v->codec(), nvr::Codec::H265);
  EXPECT_DOUBLE_EQ(v->framerate, 29.97);
  auto ps = v->paramSets();
  ASSERT_TRUE(ps.complete(nvr::Codec::H265));
  EXPECT_EQ((ps.vps[0] >> 1) & 0x3F, 32);
  EXPECT_EQ((ps.pps[0] >> 1) & 0x3F, 34);
  auto wh = nvr::nal::spsResolution(nvr::Codec::H265, ps.sps);
  ASSERT_TRUE(wh);
  EXPECT_EQ(*wh, std::make_pair(1280, 720));
}

TEST(Sdp, SessionControlAndNoVideo) {
  auto s = parseSdp("v=0\r\na=control:*\r\nm=audio 0 RTP/AVP 0\r\na=control:track1\r\n");
  ASSERT_TRUE(s);
  EXPECT_EQ(s->control, "*");
  EXPECT_EQ(s->media[0].control, "track1");
  EXPECT_EQ(s->video(), nullptr);
  EXPECT_FALSE(parseSdp("RTSP/1.0 200 OK"));
}

TEST(Sdp, ResolveControl) {
  // 상대: base 뒤에 잇는다(끝 '/' 유무 모두)
  EXPECT_EQ(resolveControl("rtsp://h:554/main/", "trackID=0"), "rtsp://h:554/main/trackID=0");
  EXPECT_EQ(resolveControl("rtsp://h/Streaming/Channels/101", "trackID=1"),
            "rtsp://h/Streaming/Channels/101/trackID=1");
  // 절대(대소문자 무관)
  EXPECT_EQ(resolveControl("rtsp://h/main/", "RTSP://other:8554/x/track1"), "RTSP://other:8554/x/track1");
  // 비었거나 "*" 이면 base(집합 제어 URL)
  EXPECT_EQ(resolveControl("rtsp://h/main/", "*"), "rtsp://h/main/");
  EXPECT_EQ(resolveControl("rtsp://h/main/", ""), "rtsp://h/main/");
}

// PRD R23: 줄 하나 4 KiB(줄바꿈 빼고) 통과, 4 KiB + 1 거절
TEST(Sdp, LineLimitBoundary) {
  auto withLine = [](size_t n) {
    const std::string a = "a=tool:";
    return std::string(kSdpHead) + a + std::string(n - a.size(), 't') + "\r\n" + h264Track();
  };
  EXPECT_TRUE(parseSdp(withLine(kMaxSdpLine)));
  EXPECT_FALSE(parseSdp(withLine(kMaxSdpLine + 1)));
}

// PRD R23: m= 16개 통과, 17개 거절
TEST(Sdp, MediaCountLimitBoundary) {
  auto withMedia = [](size_t n) {
    std::string s = kSdpHead + h264Track();
    for (size_t i = 1; i < n; ++i) s += "m=audio 0 RTP/AVP 0\r\n";
    return s;
  };
  auto ok = parseSdp(withMedia(kMaxSdpMedia));
  ASSERT_TRUE(ok);
  EXPECT_EQ(ok->media.size(), kMaxSdpMedia);
  EXPECT_FALSE(parseSdp(withMedia(kMaxSdpMedia + 1)));
}

// PRD R23: sprop-* 를 디코딩한 파라미터셋 하나 1 KiB 통과, 1 KiB + 1 거절
TEST(Sdp, ParamSetLimitBoundary) {
  auto withSps = [](size_t n) {
    return kSdpHead + h264Track("packetization-mode=1; sprop-parameter-sets=" + nalB64(0x67, n) + "," +
                                nalB64(0x68, 4));
  };
  auto ok = parseSdp(withSps(kMaxSdpParamSet));
  ASSERT_TRUE(ok);
  EXPECT_EQ(ok->video()->paramSets().sps.size(), kMaxSdpParamSet);
  EXPECT_FALSE(parseSdp(withSps(kMaxSdpParamSet + 1)));
}

// PRD R23: 트랙 하나의 sprop-* 합 4 KiB 통과, 4 KiB + 1 거절. 줄 4 KiB 안에 들도록 fmtp 를 여러 줄로 나눈다.
TEST(Sdp, ParamSetTotalLimitBoundary) {
  auto withSets = [](size_t pps_bytes) {
    const std::string two = nalB64(0x40, kMaxSdpParamSet) + "," + nalB64(0x40, kMaxSdpParamSet);
    std::string s = std::string(kSdpHead) + "m=video 0 RTP/AVP 96\r\na=rtpmap:96 H265/90000\r\n";
    s += "a=fmtp:96 sprop-vps=" + two + "\r\n";
    s += "a=fmtp:96 sprop-sps=" + two + "\r\n";
    if (pps_bytes) s += "a=fmtp:96 sprop-pps=" + nalB64(0x44, pps_bytes) + "\r\n";
    return s;
  };
  static_assert(4 * kMaxSdpParamSet == kMaxSdpParamSetsTotal);
  EXPECT_TRUE(parseSdp(withSets(0)));
  EXPECT_FALSE(parseSdp(withSets(1)));
}
