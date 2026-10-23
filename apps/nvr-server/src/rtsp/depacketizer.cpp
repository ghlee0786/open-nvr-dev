#include "rtsp/depacketizer.h"

namespace nvr::server::rtsp {

namespace {

constexpr uint8_t kStartCode[4] = {0, 0, 0, 1};

// 파라미터셋 · SEI 만 있는 AU 는 프레임으로 내지 않는다(파라미터셋은 모아 두고 다음 키프레임에 붙인다).
bool hasVcl(nvr::Codec codec, std::span<const uint8_t> au) {
  for (auto nal : nvr::nal::splitAnnexB(au)) {
    if (nal.empty()) continue;
    if (codec == nvr::Codec::H264) {
      int t = nal[0] & 0x1F;
      if (t >= 1 && t <= 5) return true;
    } else {
      int t = (nal[0] >> 1) & 0x3F;
      if (t <= 31) return true;
    }
  }
  return false;
}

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

Depacketizer::Depacketizer(nvr::Codec codec, nvr::nal::ParamSets sdp_params, Sink sink)
    : codec_(codec), ps_(std::move(sdp_params)), sink_(std::move(sink)) {}

void Depacketizer::push(const RtpPacket& p) {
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

  if (in_au_ && p.timestamp != au_ts_) {
    if (gap) resetAu();  // 잃은 패킷에 이 AU 의 끝이 있었을 수 있다
    else flush();
  }
  if (!in_au_) {
    in_au_ = true;
    au_ts_ = p.timestamp;
  }
  // 잃은 패킷이 지금 AU 의 앞부분일 수도 있으므로 이 AU 도 버린다.
  if (gap) markBroken();
  if (!au_broken_) {
    if (codec_ == nvr::Codec::H264) appendH264(p.payload);
    else appendH265(p.payload);
  }
  if (p.marker) flush();
}

void Depacketizer::appendNal(std::span<const uint8_t> nal) {
  if (nal.empty()) return;
  au_.insert(au_.end(), kStartCode, kStartCode + 4);
  au_.insert(au_.end(), nal.begin(), nal.end());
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
      au_.insert(au_.end(), kStartCode, kStartCode + 4);
      au_.push_back(static_cast<uint8_t>((ind & 0xE0) | (hdr & 0x1F)));
      in_fu_ = true;
    } else if (!in_fu_) {
      return markBroken();  // 시작 조각을 못 받았다
    }
    au_.insert(au_.end(), pl.begin() + 2, pl.end());
    if (hdr & 0x40) in_fu_ = false;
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
      au_.insert(au_.end(), kStartCode, kStartCode + 4);
      au_.push_back(static_cast<uint8_t>((pl[0] & 0x81) | (fu & 0x3F) << 1));
      au_.push_back(pl[1]);
      in_fu_ = true;
    } else if (!in_fu_) {
      return markBroken();
    }
    au_.insert(au_.end(), pl.begin() + 3, pl.end());
    if (fu & 0x40) in_fu_ = false;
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
  if (!au_broken_ && !au_.empty()) {
    std::span<const uint8_t> au(au_);
    nvr::nal::collectParamSets(codec_, au, ps_);
    const bool key = nvr::nal::isKeyframe(codec_, au);
    // 키프레임이라도 파라미터셋을 모두 얻기 전에는 디코딩할 수 없으므로 계속 기다린다.
    const bool usable = key ? ps_.complete(codec_) : !waiting_key_;
    if (usable && hasVcl(codec_, au)) {
      waiting_key_ = false;
      AccessUnit out;
      out.rtp_ts = au_ts_;
      out.key = key;
      out.data = key ? nvr::nal::prependParamSets(codec_, ps_, au) : std::move(au_);
      sink_(std::move(out));
    }
  }
  resetAu();
}

void Depacketizer::resetAu() {
  in_au_ = false;
  au_broken_ = false;
  in_fu_ = false;
  au_.clear();
}

}  // namespace nvr::server::rtsp
