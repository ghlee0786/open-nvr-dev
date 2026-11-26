#include "nvrexport/mp4_muxer.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include "nvrcore/nal.h"
#include "nvrcore/time.h"

// FFmpeg 헤더는 /W4 에서 경고를 내므로 그 범위만 끈다.
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace fs = std::filesystem;

namespace nvr::exports {
namespace {

constexpr AVRational kTimeBase{1, 90000};

// 3GPP TS 26.245 TextSampleEntry 의 SampleEntry 머리 뒤 부분 — mp4 muxer 는 mov_text 의 extradata 를 그대로 tx3g 에 쓴다.
// 가운데 · 아래 정렬, 투명 배경, 흰 글자 18pt, 글꼴 표 1개("Serif"). FFmpeg mov_text 인코더의 기본값과 같다.
constexpr uint8_t kTx3gSampleEntry[] = {
    0x00, 0x00, 0x00, 0x00,                          // displayFlags
    0x01, 0xFF,                                      // 가로 · 세로 정렬(가운데 · 아래)
    0x00, 0x00, 0x00, 0x00,                          // 배경 RGBA
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // BoxRecord
    0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x12, 0xFF, 0xFF, 0xFF, 0xFF,  // StyleRecord
    0x00, 0x00, 0x00, 0x12, 'f',  't',  'a',  'b',  0x00, 0x01,              // FontTableBox
    0x00, 0x01, 0x05, 'S',  'e',  'r',  'i',  'f',                           // FontRecord
};

std::string avError(int rc) {
  char buf[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(rc, buf, sizeof buf);
  return buf;
}

std::string toUtf8(const fs::path& p) {
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}

int64_t floorDiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

}  // namespace

struct Mp4Muxer::Impl {
  struct Pending {
    int64_t pts = 0;
    bool key = false;
    std::vector<uint8_t> data;
  };

  fs::path out;
  Mp4Options opt;
  AVFormatContext* oc = nullptr;
  AVStream* video = nullptr;
  AVStream* subs = nullptr;
  AVCodecParserContext* parser = nullptr;
  AVCodecContext* parser_ctx = nullptr;
  AVPacket* pkt = nullptr;
  bool file_opened = false, finished = false;
  Mp4Result res;

  int max_poc = 0;
  std::vector<uint8_t> parse_buf;
  int64_t base_ts = 0, base_pts = 0, step = kTimeBase.den / 30, last_pts = 0, last_duration = kTimeBase.den / 30;
  std::optional<Pending> pending;  // 길이(다음 pts − pts)를 알 때까지 한 프레임 미룬다
  bool cue_open = false;
  int64_t cue_pts = 0, cue_second = 0;
  std::string cue_text;

  ~Impl() {
    av_parser_close(parser);
    avcodec_free_context(&parser_ctx);
    av_packet_free(&pkt);
    if (oc != nullptr) {
      if (oc->pb != nullptr) avio_closep(&oc->pb);
      avformat_free_context(oc);
    }
    std::error_code ec;
    if (file_opened && !finished) fs::remove(out, ec);  // 반쯤 쓴 mp4 를 남기지 않는다
  }

  void start(const ExportFrame& f) {
    res.codec = f.codec;
    nvr::nal::ParamSets ps;
    nvr::nal::collectParamSets(f.codec, f.annexb, ps);
    if (!ps.complete(f.codec)) throw Mp4InputError("첫 키프레임에 파라미터셋(SPS/PPS/VPS)이 없다");
    const auto size = nvr::nal::spsResolution(f.codec, ps.sps);
    if (!size) throw Mp4InputError("SPS 에서 해상도를 읽을 수 없다");
    res.width = size->first;
    res.height = size->second;
    const std::vector<uint8_t> extradata = nvr::nal::toAnnexB(ps, f.codec);

    const std::string out_utf8 = toUtf8(out);  // FFmpeg 는 Windows 에서도 경로를 UTF-8 로 받는다.
    if (avformat_alloc_output_context2(&oc, nullptr, "mp4", out_utf8.c_str()) < 0 || oc == nullptr)
      throw std::runtime_error("FFmpeg mp4 출력을 준비할 수 없다");
    // mp4 muxer 는 Annex-B extradata 를 보고 avcC/hvcC 를 만들고 패킷을 길이 접두 형식으로 바꾼다 — 재인코딩은 없다.
    video = avformat_new_stream(oc, nullptr);
    if (video == nullptr) throw std::bad_alloc();
    video->time_base = kTimeBase;
    AVCodecParameters* par = video->codecpar;
    par->codec_type = AVMEDIA_TYPE_VIDEO;
    par->codec_id = f.codec == nvr::Codec::H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    par->width = res.width;
    par->height = res.height;
    setExtradata(par, extradata.data(), extradata.size());

    if (opt.subtitles || !opt.watermark_text.empty()) {
      subs = avformat_new_stream(oc, nullptr);
      if (subs == nullptr) throw std::bad_alloc();
      subs->time_base = kTimeBase;
      subs->codecpar->codec_type = AVMEDIA_TYPE_SUBTITLE;
      subs->codecpar->codec_id = AV_CODEC_ID_MOV_TEXT;
      setExtradata(subs->codecpar, kTx3gSampleEntry, sizeof kTx3gSampleEntry);
    }
    // mvhd · tkhd 의 creation_time. watermark 는 메타데이터(©cmt)에도 넣는다.
    const int64_t created = opt.creation_time_us != 0 ? opt.creation_time_us : f.ts_us;
    av_dict_set(&oc->metadata, "creation_time", nvr::isoUtc(created).c_str(), 0);
    if (!opt.watermark_text.empty()) av_dict_set(&oc->metadata, "comment", opt.watermark_text.c_str(), 0);

    // file: 프로토콜만 허용한다 — 이름이 "proto:" 처럼 보여도 네트워크로 나가지 않는다.
    AVDictionary* io_opts = nullptr;
    av_dict_set(&io_opts, "protocol_whitelist", "file", 0);
    const int rc = avio_open2(&oc->pb, ("file:" + out_utf8).c_str(), AVIO_FLAG_WRITE, nullptr, &io_opts);
    av_dict_free(&io_opts);
    if (rc < 0) throw Mp4OutputError("출력 파일을 열 수 없다: " + out_utf8 + " — " + avError(rc));
    file_opened = true;
    output(avformat_write_header(oc, nullptr), "mp4 헤더 쓰기");

    parser = av_parser_init(f.codec == nvr::Codec::H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264);
    parser_ctx = avcodec_alloc_context3(nullptr);
    pkt = av_packet_alloc();
    if (parser == nullptr || parser_ctx == nullptr || pkt == nullptr) throw std::runtime_error("FFmpeg 파서를 만들 수 없다");
    parser->flags |= PARSER_FLAG_COMPLETE_FRAMES;  // 레코드 하나가 액세스 유닛 하나다
    res.start_us = f.ts_us;
  }

  static void setExtradata(AVCodecParameters* par, const uint8_t* data, size_t n) {
    par->extradata = static_cast<uint8_t*>(av_mallocz(n + AV_INPUT_BUFFER_PADDING_SIZE));
    if (par->extradata == nullptr) throw std::bad_alloc();
    std::memcpy(par->extradata, data, n);
    par->extradata_size = static_cast<int>(n);
  }

  static void output(int rc, const char* what) {
    if (rc < 0) throw Mp4OutputError(std::string("FFmpeg ") + what + " 실패: " + avError(rc));
  }

  // pts = dts 로 리먹스하므로 표시 순서가 디코딩 순서와 다른(재정렬하는) B 프레임은 담을 수 없다. FFmpeg 파서로 그림 순서
  // 번호(POC)만 읽어(디코딩 없음) 키프레임 뒤에서 POC 가 앞 그림보다 작아지면 B 프레임으로 본다. 슬라이스 종류로 보지 않는 것은
  // H.265 인코더가 재정렬 없는 P 그림도 B 슬라이스(low-delay B)로 내기 때문이다.
  void rejectBFrame(const ExportFrame& f) {
    parse_buf.assign(f.annexb.begin(), f.annexb.end());
    parse_buf.resize(f.annexb.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);  // 파서는 끝 너머 채움을 읽는다
    uint8_t* po = nullptr;
    int po_size = 0;
    av_parser_parse2(parser, parser_ctx, &po, &po_size, parse_buf.data(), static_cast<int>(f.annexb.size()),
                     AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
    const int poc = parser->output_picture_number;
    if (!f.key && poc < max_poc) throw Mp4InputError("B 프레임이 있다 — 재인코딩 없이 리먹스할 수 없어 거부한다");
    max_poc = f.key ? poc : std::max(max_poc, poc);  // IDR 은 POC 를 0 으로 되돌린다
  }

  void write(AVStream* st, const uint8_t* data, size_t n, int64_t pts, int64_t duration, bool key) {
    if (av_new_packet(pkt, static_cast<int>(n)) < 0) throw std::bad_alloc();
    std::memcpy(pkt->data, data, n);
    pkt->stream_index = st->index;
    pkt->pts = pkt->dts = pts;
    pkt->duration = duration;
    if (key) pkt->flags |= AV_PKT_FLAG_KEY;
    av_packet_rescale_ts(pkt, kTimeBase, st->time_base);  // write_header 가 time_base 를 바꿨을 수 있다
    // 자막 큐는 다음 큐에서(길이를 알 때) 쓰므로 영상보다 늦게 온다 — 섞어 쓰기(interleave)가 dts 순서로 맞춘다.
    output(av_interleaved_write_frame(oc, pkt), "패킷 쓰기");
  }

  void flushPending(int64_t next_pts) {
    if (!pending) return;
    last_duration = next_pts - pending->pts;
    write(video, pending->data.data(), pending->data.size(), pending->pts, last_duration, pending->key);
    pending.reset();
  }

  // 큐 하나는 mov_text 표본(u16 BE 길이 + UTF-8)이다.
  void closeCue(int64_t end_pts) {
    if (!cue_open) return;
    std::vector<uint8_t> sample{static_cast<uint8_t>(cue_text.size() >> 8), static_cast<uint8_t>(cue_text.size())};
    sample.insert(sample.end(), cue_text.begin(), cue_text.end());
    write(subs, sample.data(), sample.size(), cue_pts, std::max<int64_t>(1, end_pts - cue_pts), false);
    cue_open = false;
  }

  // 자막은 실제 시각의 초가 바뀔 때(또는 불연속에서) 새 큐를 연다.
  void cue(const ExportFrame& f, int64_t pts) {
    const int64_t local_us = f.ts_us + int64_t{opt.tz_offset_min} * 60'000'000;
    const int64_t second = floorDiv(local_us, 1'000'000);
    if (cue_open && second == cue_second && !f.discontinuity) return;
    closeCue(pts);
    std::string text;
    if (opt.subtitles) {
      text = nvr::isoUtc(second * 1'000'000).substr(0, 19);  // "YYYY-MM-DDTHH:MM:SS"
      text[10] = ' ';
    }
    if (!opt.watermark_text.empty()) text += (text.empty() ? "" : "\n") + opt.watermark_text;
    if (text.size() > 0xFFFF) text.resize(0xFFFF);  // 표본 길이는 u16
    cue_open = true;
    cue_pts = pts;
    cue_second = second;
    cue_text = std::move(text);
  }

  void add(const ExportFrame& f) {
    if (f.track != 0 || (f.codec != nvr::Codec::H264 && f.codec != nvr::Codec::H265)) return;
    if (oc == nullptr) {
      if (!f.key || (opt.codec != nvr::Codec::Unknown && f.codec != opt.codec)) return;
      start(f);
    } else if (f.codec != res.codec) {
      return;  // 가운데서 코덱이 바뀌면 한 트랙에 담을 수 없으므로 첫 키프레임의 코덱만 남긴다
    }
    rejectBFrame(f);

    // B 프레임은 거부했으므로 pts = dts 이다. 시각은 기준 프레임으로부터의 경과이고, DISCONTINUITY(카메라 재시작 · 시계
    // 점프)에서는 앞 프레임 바로 뒤를 새 기준으로 잡는다. mp4 는 dts 가 늘어나야 하므로 같거나 앞선 시각이면 1 tick 민다.
    int64_t pts = 0;
    if (res.frames == 0) {
      base_ts = f.ts_us;
    } else {
      if (f.discontinuity) {
        base_ts = f.ts_us;
        base_pts = last_pts + step;
      }
      pts = base_pts + av_rescale(f.ts_us - base_ts, kTimeBase.den, 1'000'000);
      if (pts <= last_pts) pts = last_pts + 1;
      if (!f.discontinuity) step = pts - last_pts;
    }
    flushPending(pts);
    if (subs != nullptr) cue(f, pts);
    pending = Pending{pts, f.key, f.annexb};
    last_pts = pts;
    ++res.frames;
    if (f.key) ++res.keyframes;
    res.end_us = f.ts_us;
  }

  Mp4Result finish() {
    if (oc == nullptr) throw Mp4InputError("키프레임이 없어 내보낼 것이 없다");
    const int64_t end_pts = last_pts + last_duration;
    flushPending(end_pts);
    closeCue(end_pts);
    output(av_write_trailer(oc), "mp4 끝맺기");
    output(avio_closep(&oc->pb), "출력 파일 닫기");
    finished = true;
    return res;
  }
};

Mp4Muxer::Mp4Muxer(fs::path out, Mp4Options options) : impl_(std::make_unique<Impl>()) {
  av_log_set_level(AV_LOG_ERROR);  // muxer 의 정보 · 경고 줄이 표준 오류의 진단을 덮지 않게
  impl_->out = std::move(out);
  impl_->opt = std::move(options);
}

Mp4Muxer::~Mp4Muxer() = default;

void Mp4Muxer::add(const ExportFrame& f) { impl_->add(f); }

Mp4Result Mp4Muxer::finish() { return impl_->finish(); }

}  // namespace nvr::exports
