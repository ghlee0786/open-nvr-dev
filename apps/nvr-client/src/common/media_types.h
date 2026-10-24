#pragma once
// Media 수신(media) → 디코딩(video) 사이를 오가는 값. 와이어 형식은 nvrcore/media_protocol.h 가 정한다.
#include <cstdint>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QMetaType>
#include <QString>

#include "nvrcore/types.h"

namespace nvr::client {

// 메시지 헤더 flags bit0: payload 의 16B 메타 뒤에 i64 rx_us · i64 tx_us(서버 단조 시계)가 있다.
inline constexpr uint8_t kMsgFlagFrameTimes = 1;
// frame_flags bit4: GOP 캐시의 오래된 프레임 — 디코딩만 하고 표시하지 않는다.
inline constexpr uint32_t kFrameCatchUp = 16;

struct StreamInfo {
  uint32_t stream_id = 0;
  QString camera;
  nvr::Codec codec = nvr::Codec::Unknown;
  int width = 0, height = 0;
  QByteArray extradata;
  QString profile;
};

// 서버 시계와 클라이언트 시계는 비교하지 않는다(서버 내부 = tx−rx, 클라이언트 = 수신→디코딩→표시).
struct FrameTiming {
  int64_t server_rx_us = 0, server_tx_us = 0;  // 서버 단조 시계, 0=없음
  int64_t recv_us = 0, decode_start_us = 0, decoded_us = 0, displayed_us = 0;  // 클라이언트 monoUs
};

struct EncodedFrame {
  uint32_t stream_id = 0;
  int64_t ts_us = 0;
  uint32_t frame_flags = 0;
  nvr::Codec codec = nvr::Codec::Unknown;
  bool key = false, catch_up = false;
  std::shared_ptr<const std::vector<uint8_t>> data;  // Annex-B
  FrameTiming timing;
};

// StreamInfo · EncodedFrame · ResourceSnapshot 을 등록한다. main 과 시험 main 이 QApplication 뒤에 부른다.
void registerMetaTypes();

}  // namespace nvr::client

Q_DECLARE_METATYPE(nvr::client::StreamInfo)
Q_DECLARE_METATYPE(nvr::client::EncodedFrame)
