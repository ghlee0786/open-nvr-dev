#include <gtest/gtest.h>

#include "nvrcore/nal.h"
#include "rtsp/sdp.h"

using namespace nvr::server::rtsp;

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
