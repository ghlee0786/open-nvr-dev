#include "rtsp/depacketizer.h"

#include "rtsp/frame_pool.h"

namespace nvr::server::rtsp {

namespace {

constexpr uint8_t kStartCode[4] = {0, 0, 0, 1};

}  // namespace

std::optional<RtpPacket> parseRtp(std::span<const uint8_t> b) {
  if (b.size() < 12 || (b[0] >> 6) != 2) return std::nullopt;
  RtpPacket p;
  const bool padding = b[0] & 0x20, ext = b[0] & 0x10;
  size_t off = 12 + 4 * static_cast<size_t>(b[0] & 0x0F);
  p.marker = b[1] & 0x80;
  p.payload_type = b[1] & 0x7F;
  p.seq = static_cast<uint16_t>(b[2] << 8 | b[3]);
  p.timestamp = static_cast<uint32_t>(b[4]) << 24 | b[5] << 16 | b[6] << 8 | b[7];
  p.ssrc = static_cast<uint32_t>(b[8]) << 24 | b[9] << 16 | b[10] << 8 | b[11];
  if (ext) {
    if (off + 4 > b.size()) return std::nullopt;
    off += 4 + 4 * (static_cast<size_t>(b[off + 2]) << 8 | b[off + 3]);
  }
  size_t end = b.size();
  if (padding) {
    size_t pad = b.back();
    if (pad == 0 || pad > end) return std::nullopt;
    end -= pad;
  }
  if (off > end) return std::nullopt;
  p.payload = b.subspan(off, end - off);
  return p;
}

Depacketizer::Depacketizer(nvr::Codec codec, nvr::nal::ParamSets sdp_params, Sink sink, FramePool* pool)
    : codec_(codec),
      ps_(std::move(sdp_params)),
      sink_(std::move(sink)),
      pool_(pool),
      required_ps_(codec == nvr::Codec::H265 ? kVps | kSps | kPps : kSps | kPps) {
  if (pool_) au_ = pool_->acquire();
}

void Depacketizer::push(const RtpPacket& p, int64_t rx_us) {
  if (!started_) {
    started_ = true;
    expected_seq_ = p.seq;
  }
  auto d = static_cast<int16_t>(static_cast<uint16_t>(p.seq - expected_seq_));
  if (d < 0) {
    if (d > -kMaxMisorder) return;  // 조금 늦었거나 중복 — 빈 자리는 이미 손실로 셌다
    // 크게 뒤로 간 번호가 이어지면(인코더 재시작 등) 시퀀스를 새로 시작한 것으로 본다(RFC 3550 A.1).
    // 그러지 않으면 기대 번호를 따라잡을 때까지 모든 패킷을 버리면서도 RTP 는 오고 있어 timeout 도 나지 않는다.
    if (!has_bad_seq_ || p.seq != bad_seq_) {
      has_bad_seq_ = true;
      bad_seq_ = static_cast<uint16_t>(p.seq + 1);
      return;
    }
    resetAu();
    waiting_key_ = true;
    d = 0;
  }
  has_bad_seq_ = false;
  expected_seq_ = static_cast<uint16_t>(p.seq + 1);
  const bool gap = d > 0;
  if (gap) lost_ += static_cast<uint64_t>(d);

  // 마커를 주지 않는 카메라: 다음 타임스탬프의 첫 패킷이 오면 앞 AU 가 끝난 것이다.
  if (in_au_ && p.timestamp != au_ts_) {
    if (gap) resetAu();  // 잃은 패킷에 이 AU 의 끝이 있었을 수 있다
    else flush();
  }
  if (!in_au_) {
    in_au_ = true;
    au_ts_ = p.timestamp;
  }
  au_rx_us_ = rx_us;
  // 잃은 패킷이 지금 AU 의 앞부분일 수도 있으므로 이 AU 도 버린다.
  if (gap) markBroken();
  if (!au_broken_) {
    if (codec_ == nvr::Codec::H264) appendH264(p.payload);
    else appendH265(p.payload);
    if (au_.size() > kMaxAuBytes || au_nals_ > kMaxAuNals) markBroken();
  }
  if (p.marker) flush();
}

// NAL 하나를 시작한다(시작 코드까지 쓴다). 첫 IRAP 이면 AU 에 없는 파라미터셋을 그 앞에 먼저 넣는다.
void Depacketizer::beginNal(int type) {
  const bool h264 = codec_ == nvr::Codec::H264;
  const bool vcl = h264 ? (type >= 1 && type <= 5) : type <= 31;
  const bool irap = h264 ? type == 5 : (type >= 16 && type <= 21);
  if (irap && !au_key_) {
    au_key_ = true;
    addMissingParamSets();
  }
  au_vcl_ = au_vcl_ || vcl;
  ++au_nals_;
  nal_start_ = au_.size();
  au_.insert(au_.end(), kStartCode, kStartCode + 4);
}

// beginNal 뒤로 쓴 NAL 이 끝났다. 파라미터셋이면 기억해 둔다(다음 키프레임 · on_stream_info 용).
void Depacketizer::endNal() {
  std::span<const uint8_t> nal(au_.data() + nal_start_ + 4, au_.size() - nal_start_ - 4);
  if (nal.empty()) return;
  const int type = codec_ == nvr::Codec::H264 ? nal[0] & 0x1F : (nal[0] >> 1) & 0x3F;
  const int sps = codec_ == nvr::Codec::H264 ? 7 : 33, pps = codec_ == nvr::Codec::H264 ? 8 : 34;
  if (codec_ == nvr::Codec::H265 && type == 32) {
    ps_.vps.assign(nal.begin(), nal.end());
    au_ps_ |= kVps;
  } else if (type == sps) {
    ps_.sps.assign(nal.begin(), nal.end());
    au_ps_ |= kSps;
  } else if (type == pps) {
    ps_.pps.assign(nal.begin(), nal.end());
    au_ps_ |= kPps;
  }
}

void Depacketizer::addMissingParamSets() {
  auto add = [&](uint8_t bit, const std::vector<uint8_t>& nal) {
    if ((au_ps_ & bit) || nal.empty() || !(required_ps_ & bit)) return;
    au_.insert(au_.end(), kStartCode, kStartCode + 4);
    au_.insert(au_.end(), nal.begin(), nal.end());
    au_ps_ |= bit;
  };
  add(kVps, ps_.vps);
  add(kSps, ps_.sps);
  add(kPps, ps_.pps);
}

void Depacketizer::appendNal(std::span<const uint8_t> nal) {
  if (nal.empty()) return;
  beginNal(codec_ == nvr::Codec::H264 ? nal[0] & 0x1F : (nal[0] >> 1) & 0x3F);
  au_.insert(au_.end(), nal.begin(), nal.end());
  endNal();
}

void Depacketizer::appendH264(std::span<const uint8_t> pl) {
  if (pl.empty()) return;
  const int type = pl[0] & 0x1F;
  if (type >= 1 && type <= 23) {
    appendNal(pl);
  } else if (type == 24) {  // STAP-A: [헤더] (크기16 NAL)*
    for (size_t i = 1; i + 2 <= pl.size();) {
      size_t n = static_cast<size_t>(pl[i]) << 8 | pl[i + 1];
      i += 2;
      if (i + n > pl.size()) return markBroken();
      appendNal(pl.subspan(i, n));
      i += n;
    }
  } else if (type == 28) {  // FU-A: [FU indicator][FU header] 조각
    if (pl.size() < 2) return markBroken();
    const uint8_t ind = pl[0], hdr = pl[1];
    if (hdr & 0x80) {
      if (in_fu_) return markBroken();
      beginNal(hdr & 0x1F);
      au_.push_back(static_cast<uint8_t>((ind & 0xE0) | (hdr & 0x1F)));
      in_fu_ = true;
    } else if (!in_fu_) {
      return markBroken();  // 시작 조각을 못 받았다
    }
    au_.insert(au_.end(), pl.begin() + 2, pl.end());
    if (hdr & 0x40) {
      in_fu_ = false;
      endNal();
    }
  } else {
    markBroken();  // STAP-B · MTAP · FU-B 는 interleaved 모드 전용이라 받지 않는다
  }
}

void Depacketizer::appendH265(std::span<const uint8_t> pl) {
  if (pl.size() < 2) return markBroken();
  const int type = (pl[0] >> 1) & 0x3F;
  if (type < 48) {
    appendNal(pl);
  } else if (type == 48) {  // AP: [PayloadHdr 2] (크기16 NAL)*  — DONL 은 쓰지 않는다(sprop-max-don-diff=0)
    for (size_t i = 2; i + 2 <= pl.size();) {
      size_t n = static_cast<size_t>(pl[i]) << 8 | pl[i + 1];
      i += 2;
      if (i + n > pl.size()) return markBroken();
      appendNal(pl.subspan(i, n));
      i += n;
    }
  } else if (type == 49) {  // FU: [PayloadHdr 2][FU header 1] 조각
    if (pl.size() < 3) return markBroken();
    const uint8_t fu = pl[2];
    if (fu & 0x80) {
      if (in_fu_) return markBroken();
      beginNal(fu & 0x3F);
      au_.push_back(static_cast<uint8_t>((pl[0] & 0x81) | (fu & 0x3F) << 1));
      au_.push_back(pl[1]);
      in_fu_ = true;
    } else if (!in_fu_) {
      return markBroken();
    }
    au_.insert(au_.end(), pl.begin() + 3, pl.end());
    if (fu & 0x40) {
      in_fu_ = false;
      endNal();
    }
  } else {
    markBroken();  // PACI 등
  }
}

void Depacketizer::markBroken() {
  au_broken_ = true;
  waiting_key_ = true;
}

void Depacketizer::flush() {
  if (in_fu_) markBroken();  // 끝 조각 없이 AU 가 끝났다
  // 파라미터셋 · SEI 만 있는 AU 는 프레임으로 내지 않는다(파라미터셋은 기억해 두었다가 다음 키프레임에 붙인다).
  if (!au_broken_ && au_vcl_) {
    // 키프레임이라도 파라미터셋을 다 붙이지 못했으면 디코딩할 수 없으므로 계속 기다린다.
    const bool usable = au_key_ ? (au_ps_ & required_ps_) == required_ps_ : !waiting_key_;
    if (usable) {
      waiting_key_ = false;
      AccessUnit out;
      out.rtp_ts = au_ts_;
      out.key = au_key_;
      out.rx_us = au_rx_us_;
      out.data = std::move(au_);
      au_ = pool_ ? pool_->acquire() : std::vector<uint8_t>{};
      sink_(std::move(out));
    }
  }
  resetAu();
}

void Depacketizer::resetAu() {
  in_au_ = false;
  au_broken_ = false;
  au_key_ = au_vcl_ = false;
  au_ps_ = 0;
  au_nals_ = 0;
  in_fu_ = false;
  au_.clear();
}

}  // namespace nvr::server::rtsp
