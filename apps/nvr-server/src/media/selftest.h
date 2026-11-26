#pragma once
// media 영역의 자체시험 제공자(V8) — 수신 소켓 열림 · 세션(연결) 표. MediaServer 가 제공자보다 오래 살아야 한다.
#include <memory>

#include "media/media_server.h"
#include "selftest/provider.h"

namespace nvr::server::media {

inline std::unique_ptr<selftest::SelfTestProvider> makeSelfTestProvider(const MediaServer& media) {
  return selftest::makeSelfTest("media", [&media] {
    selftest::SelfTestResult r;
    r.ok = media.selfTest(&r.detail);
    return r;
  });
}

}  // namespace nvr::server::media
