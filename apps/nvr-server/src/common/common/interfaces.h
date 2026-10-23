#pragma once
// 서버 영역 사이의 인터페이스(계약 3). 구현 쪽이 서로의 헤더를 보지 않고 이것만으로 이어진다.
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "nvrcore/types.h"

namespace nvr::server {

// 수집(ingest)이 내보내는 프레임을 받는 쪽(Recorder · LiveHub). stream 0 은 main(녹화 채널), 1 은 sub(라이브 채널)이다.
struct IFrameSink {
  virtual ~IFrameSink() = default;
  virtual void onStreamInfo(const std::string& camera_id, int stream, const nvr::StreamParams& params) = 0;
  virtual void onFrame(const std::string& camera_id, int stream, std::shared_ptr<const nvr::Frame> frame) = 0;
  virtual void onChannelDown(const std::string& /*camera_id*/, int /*stream*/) {}
};

// 라이브 채널을 시청자가 있을 때만 연다. 참조 계수로 동작하며, 마지막 release 뒤 30초 유지는 구현하는 쪽 책임이다.
struct ILiveChannelControl {
  virtual ~ILiveChannelControl() = default;
  virtual void acquireLive(const std::string& camera_id, int stream) = 0;
  virtual void releaseLive(const std::string& camera_id, int stream) = 0;
};

// 작은 비밀(카메라 비밀번호 등)을 KEK 로 감싼다. aad 는 용도 문자열(예 "nvr-cred|<camera_id>")이다.
struct ISecretBox {
  virtual ~ISecretBox() = default;
  virtual std::vector<uint8_t> seal(std::string_view aad, std::span<const uint8_t> plain) = 0;
  virtual std::optional<std::vector<uint8_t>> open(std::string_view aad, std::span<const uint8_t> sealed) = 0;
};

}  // namespace nvr::server
