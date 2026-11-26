#pragma once
// 재생 · Media 시험용 합성 녹화. 카메라 없이 nvrstore 로 임시 볼륨에 가짜 H.264 AU(시작 코드 + NAL 헤더만 맞춘 바이트)를
// 30fps · IDR 30프레임마다 · 세그먼트 4초로 쓰고 RecIndex 에 등록한다.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::test {

inline constexpr int64_t kSec = 1'000'000;

// i 번째 프레임 시각(30fps)
inline int64_t frameTs(int64_t start_us, int64_t i) { return start_us + i * kSec / 30; }

struct SynthRecording {
  std::string camera;
  int64_t start_us = 0;
  int64_t end_us = 0;       // 마지막 프레임 시각
  int64_t gap_from_us = 0;  // 공백 앞 마지막 프레임 시각(공백이 없으면 0)
  int64_t gap_to_us = 0;    // 공백 뒤 첫 프레임 시각
};

class SynthStore {
 public:
  // dir 아래에 recindex.db · keys/(시험용 KWK) · 볼륨을 만든다.
  explicit SynthStore(const std::filesystem::path& dir);
  nvr::store::RecIndex& index() { return *index_; }
  nvr::store::KeyRing& keys() { return *keys_; }
  const std::filesystem::path& volume() const { return volume_; }

  // true 면 write 가 옛 BlockWriter(AeadContext*) 생성자로 쓴다(헤더 kdf 0x80 — 이미 배포된 판의 녹화 파일).
  void useLegacyWriter(bool on) { legacy_ = on; }

  // seconds 초 분량. gap_at_s 가 있으면 [gap_at_s, gap_at_s + gap_len_s) 초는 녹화하지 않는다(4의 배수로 준다).
  SynthRecording write(const std::string& camera_id, int64_t start_us, int seconds,
                       std::optional<int> gap_at_s = std::nullopt, int gap_len_s = 0);
  // keys.db 의 감싼 DEK · KEK 바이트(키 자료가 새지 않는지 찾아보는 시험용)
  std::vector<std::vector<uint8_t>> wrappedKeys();

 private:
  std::filesystem::path dir_;
  std::filesystem::path volume_;
  int64_t volume_id_ = 0;
  bool legacy_ = false;
  std::unique_ptr<nvr::store::RecIndex> index_;
  std::unique_ptr<nvr::store::KeyStore> store_;
  std::unique_ptr<nvr::store::KeyRing> keys_;
};

}  // namespace nvr::test
