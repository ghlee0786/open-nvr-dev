#pragma once
// RTSP/1.0 메시지와 인터리브 프레임($ · 채널 · 길이 16비트 · 데이터)이 섞인 TCP 스트림 파서.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nvr::server::rtsp {

struct RtspMessage {
  bool request = false;
  std::string method, uri;  // 요청
  int status = 0;           // 응답
  std::string reason;
  std::vector<std::pair<std::string, std::string>> headers;  // 받은 순서 그대로
  std::string body;

  // 이름은 대소문자를 무시한다. 없으면 "".
  std::string header(std::string_view name) const;
  // 같은 이름이 여러 번 온 헤더(WWW-Authenticate 등)
  std::vector<std::string> headerAll(std::string_view name) const;
  // CSeq 가 없거나 숫자가 아니면 -1
  int cseq() const;
};

bool iequals(std::string_view a, std::string_view b);

// 받는 RTSP 메시지 상한(PRD R23): 시작 줄 + 헤더(끝 빈 줄 포함) 16 KiB · 헤더 100개(이어지는 줄은 앞 헤더에 붙는다) ·
// 본문(SDP) 64 KiB. 넘으면 StreamParser 가 Error — 그 시도를 실패로 끝낸다.
inline constexpr size_t kMaxRtspHead = 16 * 1024;
inline constexpr size_t kMaxRtspHeaders = 100;
inline constexpr size_t kMaxRtspBody = 64 * 1024;

class StreamParser {
 public:
  enum class Item { NeedMore, Message, Interleaved, Error };

  // 소켓이 바로 읽어 넣을 n 바이트 자리. 내부 버퍼는 앞을 당겨 다시 쓴다.
  std::span<uint8_t> prepare(size_t n);
  void commit(size_t n);
  void feed(const uint8_t* p, size_t n);
  void feed(std::string_view s) { feed(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
  // 새 연결용으로 비운다. 버퍼 메모리는 그대로 둔다(앞 연결의 취소된 읽기가 가리키던 곳).
  void reset() {
    begin_ = end_ = 0;
    failed_ = false;
    payload_ = {};
  }

  // 다음 항목. Message 면 message(), Interleaved 면 channel() · payload() 를 본다.
  // payload() 는 다음 next · prepare · feed 전까지만 유효하다. Error 는 위 상한을 넘을 때이고 그 뒤로 계속 Error 다.
  Item next();
  const RtspMessage& message() const { return msg_; }
  uint8_t channel() const { return channel_; }
  std::span<const uint8_t> payload() const { return payload_; }

 private:
  std::vector<uint8_t> buf_;
  size_t begin_ = 0, end_ = 0;  // 아직 소비하지 않은 [begin_, end_)
  RtspMessage msg_;
  uint8_t channel_ = 0;
  std::span<const uint8_t> payload_;
  bool failed_ = false;
};

}  // namespace nvr::server::rtsp
