#pragma once
// 스트림 하나의 수신 → 지터 버퍼 → 디코딩 → 최신 프레임 슬롯(계약 9, PRD R18.3).
// 디코더 스레드는 파이프라인(= 스트림)마다 하나다. 공유 풀은 쓰지 않는다 — 한 스트림의 느린 디코딩이 다른 타일을
// 밀지 않고, 과부하(I-ONLY)도 스트림 단위로 판단한다. 신호는 디코더 스레드에서 나가므로 GUI 쪽은 큐 연결로 받는다.
#include <memory>

#include <QObject>
#include <QString>

#include "common/media_types.h"
#include "video/latency_stats.h"
#include "video/video_decoder.h"
#include "video/video_frame.h"

namespace nvr::client::video {

class LivePipeline : public QObject {
  Q_OBJECT
 public:
  enum class Mode { Live, Playback };
  // 시험 주입점: 하드웨어 실패 흉내
  using HwFault = VideoDecoder::HwFault;

  explicit LivePipeline(Mode mode = Mode::Live, QObject* parent = nullptr);
  ~LivePipeline() override;

  Mode mode() const;
  // codec · extradata 가 바뀌면 다음 키 프레임에서 디코더를 다시 연다.
  void setStreamInfo(const StreamInfo& info);
  // 아무 스레드에서. timing.recv_us 가 0 이면 지금 시각을 넣는다.
  void pushFrame(const EncodedFrame& frame);
  // 대기 프레임 · 디코더 상태 · 통계를 버리고 슬롯을 비운다(다음 키 프레임부터 다시).
  // 이미 소프트웨어로 내려간 디코더는 그대로 소프트웨어다.
  void reset();
  FrameSlot* slot();
  bool hardwareActive() const;
  QString decoderName() const;
  // T8: 디코더 과부하로 키 프레임만 디코딩하는 중
  bool iOnly() const;
  LatencyStats latency() const;
  // 표시 직후 부른다(표시 시각 기록 · 지연 창에 더함). 같은 프레임을 두 번 세지 않는다.
  void markDisplayed(const VideoFrame& frame);

  // 시험 주입점: 디코딩마다 ms 만큼 늦춘다(디코더가 실시간을 못 따라가는 상황).
  void setDecodeDelayForTest(int ms);
  // 시험 주입점: 다음에 여는 디코더부터 적용된다(첫 프레임 전에 부른다).
  void setHwFaultForTest(HwFault fault);

 signals:
  void frameReady();
  void decoderChanged(QString name, bool hw);
  void overloadChanged(bool i_only);
  void firstFrame();
  void decodeError(QString message);

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

}  // namespace nvr::client::video
