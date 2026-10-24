#include "video/video_decoder.h"

#include <cstring>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace nvr::client::video {

namespace {

QString avError(int r) {
  char buf[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(r, buf, sizeof buf);
  return QString::fromUtf8(buf);
}

}  // namespace

struct VideoDecoder::Impl {
  AVCodecContext* ctx = nullptr;
  AVBufferRef* hw_device = nullptr;
  AVPacket* pkt = nullptr;
  AVFrame* frame = nullptr;
  AVFrame* sw = nullptr;
  SwsContext* sws = nullptr;
  bool hw = false;
  QString codec_name;
  HwFault fault = HwFault::None;

  // 하드웨어면 D3D11 을 고른다. 목록에 없으면(프로파일 미지원 · hwaccel 초기화 실패 뒤 FFmpeg 가 다시 물을 때)
  // 소프트웨어 형식을 고르고 hw 를 내린다 — 파이프라인이 decoderChanged 로 알린다.
  static AVPixelFormat getFormat(AVCodecContext* c, const AVPixelFormat* fmts) {
    auto* self = static_cast<Impl*>(c->opaque);
    if (self->hw)
      for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == AV_PIX_FMT_D3D11) return *p;
    self->hw = false;
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
      const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(*p);
      if (desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return AV_PIX_FMT_NONE;
  }

  void close() {
    avcodec_free_context(&ctx);
    av_buffer_unref(&hw_device);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    av_frame_free(&sw);
    sws_freeContext(sws);
    sws = nullptr;
    hw = false;
  }

  std::shared_ptr<VideoFrame> convert(AVFrame* f, QString* error) {
    AVFrame* src = f;
    if (f->format == AV_PIX_FMT_D3D11) {
      av_frame_unref(sw);
      if (int r = av_hwframe_transfer_data(sw, f, 0); r < 0) {
        if (error) *error = QStringLiteral("하드웨어 프레임 내려받기 실패: %1").arg(avError(r));
        return nullptr;
      }
      src = sw;
    }
    auto vf = std::make_shared<VideoFrame>();
    vf->width = f->width;
    vf->height = f->height;
    vf->ts_us = f->pts == AV_NOPTS_VALUE ? 0 : f->pts;
    const int h = f->height, ch = (f->height + 1) / 2;
    auto copy = [&](int i, int rows) {
      vf->planes[i] = QByteArray(reinterpret_cast<const char*>(src->data[i]), src->linesize[i] * rows);
      vf->strides[i] = src->linesize[i];
    };
    const bool positive = src->linesize[0] > 0 && src->linesize[1] > 0;
    if (src->format == AV_PIX_FMT_NV12 && positive) {
      vf->format = VideoFrame::Format::NV12;
      copy(0, h), copy(1, ch);
    } else if ((src->format == AV_PIX_FMT_YUV420P || src->format == AV_PIX_FMT_YUVJ420P) && positive &&
               src->linesize[2] > 0) {
      vf->format = VideoFrame::Format::YUV420P;
      copy(0, h), copy(1, ch), copy(2, ch);
    } else {
      // 10비트(P010 · yuv420p10) · 4:2:2 등은 표시 쪽 경로를 늘리지 않고 BGRA 로 바꿔 넘긴다.
      sws = sws_getCachedContext(sws, f->width, f->height, static_cast<AVPixelFormat>(src->format), f->width,
                                 f->height, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
      if (!sws) {
        if (error) *error = QStringLiteral("픽셀 형식 변환 불가: %1").arg(av_get_pix_fmt_name(static_cast<AVPixelFormat>(src->format)));
        return nullptr;
      }
      vf->format = VideoFrame::Format::BGRA;
      vf->strides[0] = f->width * 4;
      vf->planes[0] = QByteArray(vf->strides[0] * h, Qt::Uninitialized);
      uint8_t* dst[4] = {reinterpret_cast<uint8_t*>(vf->planes[0].data()), nullptr, nullptr, nullptr};
      int dst_stride[4] = {vf->strides[0], 0, 0, 0};
      sws_scale(sws, src->data, src->linesize, 0, h, dst, dst_stride);
    }
    return vf;
  }
};

VideoDecoder::VideoDecoder() : d_(std::make_unique<Impl>()) {}

VideoDecoder::~VideoDecoder() { d_->close(); }

bool VideoDecoder::open(nvr::Codec codec, const QByteArray& extradata, bool prefer_hw, QString* error) {
  d_->close();
  const AVCodecID id = codec == nvr::Codec::H264 ? AV_CODEC_ID_H264
                       : codec == nvr::Codec::H265 ? AV_CODEC_ID_HEVC
                                                    : AV_CODEC_ID_NONE;
  const AVCodec* c = id == AV_CODEC_ID_NONE ? nullptr : avcodec_find_decoder(id);
  if (!c) {
    if (error) *error = QStringLiteral("지원하지 않는 코덱: %1").arg(QString::fromLatin1(nvr::codecName(codec)));
    return false;
  }
  d_->ctx = avcodec_alloc_context3(c);
  d_->pkt = av_packet_alloc();
  d_->frame = av_frame_alloc();
  d_->sw = av_frame_alloc();
  if (!d_->ctx || !d_->pkt || !d_->frame || !d_->sw) {
    if (error) *error = QStringLiteral("디코더 메모리 할당 실패");
    d_->close();
    return false;
  }
  AVCodecContext* ctx = d_->ctx;
  ctx->opaque = d_.get();
  ctx->get_format = &Impl::getFormat;
  // R18.3: 출력 지연 0 프레임 — 프레임 스레딩은 프레임 수만큼 지연을 더하므로 끄고 슬라이스 스레딩만 쓴다.
  // flags2 FAST 는 표준을 벗어난 지름길이라 정확성을 위해 켜지 않는다.
  ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
  ctx->thread_type = FF_THREAD_SLICE;
  ctx->thread_count = 0;
  ctx->pkt_timebase = AVRational{1, 1000000};
  if (!extradata.isEmpty()) {
    ctx->extradata = static_cast<uint8_t*>(av_mallocz(extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (ctx->extradata) {
      std::memcpy(ctx->extradata, extradata.constData(), extradata.size());
      ctx->extradata_size = static_cast<int>(extradata.size());
    }
  }
  if (prefer_hw && d_->fault != HwFault::OpenFails &&
      av_hwdevice_ctx_create(&d_->hw_device, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0) >= 0) {
    ctx->hw_device_ctx = av_buffer_ref(d_->hw_device);
    d_->hw = ctx->hw_device_ctx != nullptr;
  }
  if (int r = avcodec_open2(ctx, c, nullptr); r < 0) {
    if (d_->hw) return open(codec, extradata, false, error);
    if (error) *error = QStringLiteral("디코더 열기 실패: %1").arg(avError(r));
    d_->close();
    return false;
  }
  d_->codec_name = QString::fromLatin1(c->name);
  return true;
}

void VideoDecoder::close() { d_->close(); }

bool VideoDecoder::isOpen() const { return d_->ctx != nullptr; }

bool VideoDecoder::decode(const uint8_t* data, size_t size, int64_t ts_us,
                          std::vector<std::shared_ptr<VideoFrame>>& out, QString* error) {
  if (!d_->ctx) {
    if (error) *error = QStringLiteral("디코더가 열려 있지 않다");
    return false;
  }
  if (d_->hw && d_->fault == HwFault::DecodeFails) {
    if (error) *error = QStringLiteral("하드웨어 디코딩 실패(시험 주입)");
    return false;
  }
  if (int r = av_new_packet(d_->pkt, static_cast<int>(size)); r < 0) {
    if (error) *error = QStringLiteral("패킷 할당 실패: %1").arg(avError(r));
    return false;
  }
  std::memcpy(d_->pkt->data, data, size);
  d_->pkt->pts = d_->pkt->dts = ts_us;
  const int sent = avcodec_send_packet(d_->ctx, d_->pkt);
  av_packet_unref(d_->pkt);
  if (sent < 0 && sent != AVERROR(EAGAIN)) {
    if (error) *error = QStringLiteral("디코딩 실패: %1").arg(avError(sent));
    return false;
  }
  for (;;) {
    const int r = avcodec_receive_frame(d_->ctx, d_->frame);
    if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
    if (r < 0) {
      if (error) *error = QStringLiteral("디코딩 실패: %1").arg(avError(r));
      return false;
    }
    auto vf = d_->convert(d_->frame, error);
    av_frame_unref(d_->frame);
    if (!vf) return false;
    out.push_back(std::move(vf));
  }
  return true;
}

bool VideoDecoder::hardware() const { return d_->hw; }

QString VideoDecoder::name() const {
  if (!d_->ctx) return {};
  return d_->codec_name + (d_->hw ? QStringLiteral(" D3D11VA") : QStringLiteral(" SW"));
}

void VideoDecoder::setHwFault(HwFault fault) { d_->fault = fault; }

}  // namespace nvr::client::video
