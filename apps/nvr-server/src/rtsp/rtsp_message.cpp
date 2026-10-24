#include "rtsp/rtsp_message.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>

namespace nvr::server::rtsp {

namespace {


std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

bool parseInt(std::string_view s, int& out) {
  s = trim(s);
  auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
  return ec == std::errc() && p == s.data() + s.size();
}

// 시작 줄과 헤더를 읽는다. 시작 줄이 RTSP 가 아니면 false.
bool parseHead(std::string_view head, RtspMessage& m) {
  m = RtspMessage{};
  size_t eol = head.find('\n');
  std::string_view first = trim(head.substr(0, eol));
  if (first.rfind("RTSP/", 0) == 0) {
    size_t sp = first.find(' ');
    if (sp == std::string_view::npos) return false;
    std::string_view rest = first.substr(sp + 1);
    size_t sp2 = rest.find(' ');
    if (!parseInt(rest.substr(0, sp2), m.status) || m.status < 100 || m.status > 999) return false;
    if (sp2 != std::string_view::npos) m.reason = std::string(trim(rest.substr(sp2 + 1)));
  } else {
    size_t sp = first.find(' ');
    size_t sp2 = first.rfind(' ');
    if (sp == std::string_view::npos || sp2 == sp || first.substr(sp2 + 1).rfind("RTSP/", 0) != 0) return false;
    for (char c : first.substr(0, sp))
      if (!(std::isupper(static_cast<unsigned char>(c)) || c == '_')) return false;
    m.request = true;
    m.method = std::string(first.substr(0, sp));
    m.uri = std::string(trim(first.substr(sp + 1, sp2 - sp - 1)));
  }
  while (eol != std::string_view::npos) {
    size_t start = eol + 1;
    eol = head.find('\n', start);
    std::string_view line = head.substr(start, eol == std::string_view::npos ? std::string_view::npos : eol - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    if ((line.front() == ' ' || line.front() == '\t') && !m.headers.empty()) {  // 이어지는 줄
      m.headers.back().second += " " + std::string(trim(line));
      continue;
    }
    size_t colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    m.headers.emplace_back(std::string(trim(line.substr(0, colon))), std::string(trim(line.substr(colon + 1))));
  }
  return true;
}

}  // namespace

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}

std::string RtspMessage::header(std::string_view name) const {
  for (const auto& [k, v] : headers)
    if (iequals(k, name)) return v;
  return {};
}

std::vector<std::string> RtspMessage::headerAll(std::string_view name) const {
  std::vector<std::string> out;
  for (const auto& [k, v] : headers)
    if (iequals(k, name)) out.push_back(v);
  return out;
}

int RtspMessage::cseq() const {
  int v = -1;
  return parseInt(header("CSeq"), v) ? v : -1;
}

std::span<uint8_t> StreamParser::prepare(size_t n) {
  if (begin_ == end_) begin_ = end_ = 0;
  if (buf_.size() - end_ < n) {
    if (begin_ > 0) {
      std::memmove(buf_.data(), buf_.data() + begin_, end_ - begin_);
      end_ -= begin_;
      begin_ = 0;
    }
    if (buf_.size() - end_ < n) buf_.resize(end_ + n);
  }
  return {buf_.data() + end_, n};
}

void StreamParser::commit(size_t n) { end_ += n; }

void StreamParser::feed(const uint8_t* p, size_t n) {
  auto dst = prepare(n);
  if (n) std::memcpy(dst.data(), p, n);
  commit(n);
}

StreamParser::Item StreamParser::next() {
  payload_ = {};
  while (!failed_) {
    const size_t avail = end_ - begin_;
    if (avail == 0) return Item::NeedMore;
    const uint8_t* p = buf_.data() + begin_;
    if (p[0] == '$') {
      if (avail < 4) return Item::NeedMore;
      size_t len = static_cast<size_t>(p[2]) << 8 | p[3];
      if (avail < 4 + len) return Item::NeedMore;
      channel_ = p[1];
      payload_ = {p + 4, len};
      begin_ += 4 + len;
      return Item::Interleaved;
    }
    // 메시지는 대문자(응답 "RTSP/", 요청 메서드)로 시작한다. 그 밖의 바이트는 깨진 데이터로 보고 건너뛰어 다시 맞춘다.
    if (!std::isupper(p[0])) {
      ++begin_;
      continue;
    }
    // 상한 안에서만 끝(빈 줄)을 찾는다 — 상한 + 1 바이트째에 끝나는 머리는 한꺼번에 와도 거절한다.
    const size_t scan = std::min(avail, kMaxRtspHead);
    size_t head_len = 0;
    for (size_t i = 0; i < scan; ++i) {
      if (p[i] != '\n') continue;
      if (i + 1 < scan && p[i + 1] == '\n') {
        head_len = i + 2;
        break;
      }
      if (i + 2 < scan && p[i + 1] == '\r' && p[i + 2] == '\n') {
        head_len = i + 3;
        break;
      }
    }
    if (head_len == 0) {
      if (avail >= kMaxRtspHead) {
        failed_ = true;
        break;
      }
      return Item::NeedMore;
    }
    if (!parseHead(std::string_view(reinterpret_cast<const char*>(p), head_len), msg_)) {
      ++begin_;
      continue;
    }
    if (msg_.headers.size() > kMaxRtspHeaders) {
      failed_ = true;
      break;
    }
    int content_length = 0;
    if (std::string cl = msg_.header("Content-Length"); !cl.empty() && !parseInt(cl, content_length))
      content_length = 0;
    if (content_length < 0 || static_cast<size_t>(content_length) > kMaxRtspBody) {
      failed_ = true;
      break;
    }
    if (avail < head_len + content_length) return Item::NeedMore;
    msg_.body.assign(reinterpret_cast<const char*>(p) + head_len, content_length);
    begin_ += head_len + content_length;
    return Item::Message;
  }
  return Item::Error;
}

}  // namespace nvr::server::rtsp
