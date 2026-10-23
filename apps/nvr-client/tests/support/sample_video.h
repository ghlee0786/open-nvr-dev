#pragma once
// 시험용 인코딩 영상. #include "support/sample_video.h"
#include <vector>

#include "common/media_types.h"
#include "nvrcore/types.h"

namespace nvr::client::test {

// ffmpeg testsrc 를 nvr_test_support 가 고른 인코더(B 프레임 없음 · gop 마다 IDR)로 원시 Annex-B 로 인코딩해
// 액세스 유닛마다 EncodedFrame 하나로 자른다. key 프레임은 앞에 파라미터셋이 붙어 있다(계약 2).
// ts_us 는 0 부터 30 fps 간격, stream_id 1, timing 은 비어 있다. 같은 인자는 프로세스 안에서 한 번만 인코딩한다.
// 인코더 · ffmpeg 가 없거나 인코딩이 실패하면 std::runtime_error — 시험은 건너뛰지 않고 실패한다.
std::vector<EncodedFrame> makeSampleStream(nvr::Codec codec, int w, int h, int frames, int gop);

}  // namespace nvr::client::test
