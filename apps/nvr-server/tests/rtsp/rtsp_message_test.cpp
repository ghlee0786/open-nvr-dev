#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "rtsp/rtsp_message.h"

using namespace nvr::server::rtsp;

namespace {

std::string interleaved(uint8_t ch, const std::vector<uint8_t>& data) {
  std::string s = {'$', static_cast<char>(ch), static_cast<char>(data.size() >> 8), static_cast<char>(data.size() & 0xFF)};
  s.append(data.begin(), data.end());
  return s;
}

}  // namespace

TEST(RtspMessage, ResponseHeadersIgnoreCaseAndBodyUsesContentLength) {
  StreamParser p;
  p.feed(
      "RTSP/1.0 200 OK\r\ncseq: 3\r\ncontent-base: rtsp://h/main/\r\nCONTENT-LENGTH: 5\r\n"
      "WWW-Authenticate: Basic realm=\"a\"\r\nwww-authenticate: Digest realm=\"a\", nonce=\"n\"\r\n\r\nv=0\r\nRTSP");
  ASSERT_EQ(p.next(), StreamParser::Item::Message);
  const auto& m = p.message();
  EXPECT_FALSE(m.request);
  EXPECT_EQ(m.status, 200);
  EXPECT_EQ(m.reason, "OK");
  EXPECT_EQ(m.cseq(), 3);
  EXPECT_EQ(m.header("Content-Base"), "rtsp://h/main/");
  EXPECT_EQ(m.headerAll("WWW-AUTHENTICATE").size(), 2u);
  EXPECT_EQ(m.body, "v=0\r\n");
  // 남은 "RTSP" 는 다음 메시지의 앞부분이다.
  EXPECT_EQ(p.next(), StreamParser::Item::NeedMore);
  p.feed("/1.0 404 Not Found\r\nCSeq: 4\r\n\r\n");
  ASSERT_EQ(p.next(), StreamParser::Item::Message);
  EXPECT_EQ(p.message().status, 404);
  EXPECT_EQ(p.message().reason, "Not Found");
  EXPECT_TRUE(p.message().body.empty());
}

TEST(RtspMessage, RequestLine) {
  StreamParser p;
  p.feed("GET_PARAMETER rtsp://10.0.0.1/stream RTSP/1.0\r\nCSeq: 9\r\nSession: abc\r\n\r\n");
  ASSERT_EQ(p.next(), StreamParser::Item::Message);
  EXPECT_TRUE(p.message().request);
  EXPECT_EQ(p.message().method, "GET_PARAMETER");
  EXPECT_EQ(p.message().uri, "rtsp://10.0.0.1/stream");
  EXPECT_EQ(p.message().header("session"), "abc");
}

TEST(RtspMessage, InterleavedMixedWithResponsesByteByByte) {
  std::vector<uint8_t> rtp(300), rtcp = {0x80, 200, 0, 6};
  for (size_t i = 0; i < rtp.size(); ++i) rtp[i] = static_cast<uint8_t>(i);
  // '$' 프레임 안에 "RTSP/1.0" 처럼 보이는 바이트가 있어도 길이만큼 건너뛰어야 한다.
  std::vector<uint8_t> tricky = {'R', 'T', 'S', 'P', '/', '1', '.', '0', ' ', '2', '0', '0', '\r', '\n', '\r', '\n'};
  std::string stream = interleaved(0, rtp) + "RTSP/1.0 200 OK\r\nCSeq: 5\r\nContent-Length: 2\r\n\r\nok" +
                       interleaved(1, rtcp) + interleaved(0, tricky) + "RTSP/1.0 200 OK\nCSeq: 6\n\n";

  StreamParser p;
  std::vector<std::string> seen;
  for (char c : stream) {
    p.feed(std::string_view(&c, 1));
    for (;;) {
      auto item = p.next();
      if (item == StreamParser::Item::NeedMore) break;
      ASSERT_NE(item, StreamParser::Item::Error);
      if (item == StreamParser::Item::Message) {
        seen.push_back("msg" + std::to_string(p.message().cseq()) + ":" + p.message().body);
      } else {
        seen.push_back("ch" + std::to_string(p.channel()) + ":" + std::to_string(p.payload().size()));
        if (p.channel() == 0 && p.payload().size() == rtp.size())
          EXPECT_TRUE(std::equal(rtp.begin(), rtp.end(), p.payload().begin()));
      }
    }
  }
  EXPECT_EQ(seen, (std::vector<std::string>{"ch0:300", "msg5:ok", "ch1:4", "ch0:16", "msg6:"}));
}

TEST(RtspMessage, SkipsGarbageBeforeMessage) {
  StreamParser p;
  p.feed(std::string("\x00\x17garbage", 9) + "RTSP/1.0 200 OK\r\nCSeq: 1\r\n\r\n");
  ASSERT_EQ(p.next(), StreamParser::Item::Message);
  EXPECT_EQ(p.message().cseq(), 1);
}

TEST(RtspMessage, OversizedHeaderIsError) {
  StreamParser p;
  p.feed("RTSP/1.0 200 OK\r\nX: " + std::string(70 * 1024, 'a'));
  EXPECT_EQ(p.next(), StreamParser::Item::Error);
}

namespace {

// 머리(시작 줄 + 헤더 + 빈 줄)가 정확히 size 바이트인 응답
std::string headOfSize(size_t size) {
  const std::string start = "RTSP/1.0 200 OK\r\nCSeq: 1\r\nX-Pad: ", end = "\r\n\r\n";
  return start + std::string(size - start.size() - end.size(), 'a') + end;
}

StreamParser::Item parseOnce(const std::string& s) {
  StreamParser p;
  p.feed(s);
  return p.next();
}

}  // namespace

// PRD R23: 시작 줄 + 헤더 16 KiB — 상한은 통과, 상한 + 1 은 한꺼번에 와도 · 나눠 와도 거절한다.
TEST(RtspMessage, HeadLimitBoundary) {
  EXPECT_EQ(parseOnce(headOfSize(kMaxRtspHead)), StreamParser::Item::Message);
  EXPECT_EQ(parseOnce(headOfSize(kMaxRtspHead + 1)), StreamParser::Item::Error);

  const std::string ok = headOfSize(kMaxRtspHead), over = headOfSize(kMaxRtspHead + 1);
  StreamParser a, b;
  a.feed(ok.substr(0, ok.size() - 1));
  EXPECT_EQ(a.next(), StreamParser::Item::NeedMore);
  a.feed(ok.substr(ok.size() - 1));
  EXPECT_EQ(a.next(), StreamParser::Item::Message);
  b.feed(over.substr(0, kMaxRtspHead - 1));
  EXPECT_EQ(b.next(), StreamParser::Item::NeedMore);
  b.feed(over.substr(kMaxRtspHead - 1));
  EXPECT_EQ(b.next(), StreamParser::Item::Error);
  EXPECT_EQ(b.next(), StreamParser::Item::Error);
}

// PRD R23: 헤더 100개(CSeq 포함) 통과, 101개 거절
TEST(RtspMessage, HeaderCountLimitBoundary) {
  auto withHeaders = [](size_t n) {
    std::string s = "RTSP/1.0 200 OK\r\nCSeq: 1\r\n";
    for (size_t i = 1; i < n; ++i) s += "X-" + std::to_string(i) + ": v\r\n";
    return s + "\r\n";
  };
  StreamParser p;
  p.feed(withHeaders(kMaxRtspHeaders));
  ASSERT_EQ(p.next(), StreamParser::Item::Message);
  EXPECT_EQ(p.message().headers.size(), kMaxRtspHeaders);
  EXPECT_EQ(parseOnce(withHeaders(kMaxRtspHeaders + 1)), StreamParser::Item::Error);
}

// PRD R23: 본문(SDP) 64 KiB 통과, 64 KiB + 1 거절(본문이 다 오기 전에 Content-Length 로 판정)
TEST(RtspMessage, BodyLimitBoundary) {
  auto withBody = [](size_t n, bool send_body) {
    std::string s = "RTSP/1.0 200 OK\r\nCSeq: 2\r\nContent-Length: " + std::to_string(n) + "\r\n\r\n";
    return send_body ? s + std::string(n, 'v') : s;
  };
  StreamParser p;
  p.feed(withBody(kMaxRtspBody, true));
  ASSERT_EQ(p.next(), StreamParser::Item::Message);
  EXPECT_EQ(p.message().body.size(), kMaxRtspBody);
  EXPECT_EQ(parseOnce(withBody(kMaxRtspBody + 1, false)), StreamParser::Item::Error);
}
