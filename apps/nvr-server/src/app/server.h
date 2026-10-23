#pragma once
// 서버 조립과 수명(계약 10): 영역 객체를 만들어 잇고, stop 이 true 가 될 때까지 돌다가 거꾸로 멈춘다.
#include <atomic>
#include <string>

#include "app/config.h"

namespace nvr::server::app {

// nvr::log::init 과 kc_init 은 이미 끝났어야 한다. 정상 종료면 0, 띄우지 못하면 1 을 돌려준다.
int runServer(const Config& cfg, const std::string& passphrase, const std::atomic<bool>& stop);

}  // namespace nvr::server::app
