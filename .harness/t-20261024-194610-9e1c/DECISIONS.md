# 결정 기록 — M3(GOP 캐시 상한 · CATCH_UP · 라이브 prefetch/CONTROL)

## 1. `gop_cache_max_ms` 를 LiveHub 에 어떻게 넘기나
- options: ① `LiveHub(control, int gop_cache_max_ms = 2000)` 생성자 인자 ② 설정 객체를 LiveHub 에 넘김 ③ setter
- chosen: ① — 기본값은 설정 기본값(`config.h` 의 `live.gop_cache_max_ms = 2000`)과 같다.
- why: `apps/nvr-server/src/app/server.cpp`(허브를 만드는 곳)는 이 카드의 소유 밖이다. 기본 인자면 지금 조립 코드가 그대로 빌드되고 기본 동작이 PRD 기본값(2000 ms)과 같다.
- effect: 설정값을 바꿔도 지금은 반영되지 않는다. **고칠 곳(소유 밖)**: `server.cpp` 의 `live::LiveHub hub(sessions);` → `live::LiveHub hub(sessions, cfg.live.gop_cache_max_ms);` 한 줄. server.cpp 를 가진 카드가 하면 된다.

## 2. GOP 길이를 무엇으로 재나
- options: ① 프레임 ts_us(카메라 시각) 차 ② 허브 도착 시각 차
- chosen: ① key 프레임과 캐시의 가장 새 프레임의 `ts_us` 차.
- why: "캐시된 GOP 의 길이" 는 영상 시간이다. 도착 시각은 수집이 몰아서 넣으면(재연결 · 버퍼) 짧게 잡힌다.
- effect: ts 가 거꾸로 가면(음수 차) 상한 안으로 본다. 바꾸려면 `LiveHub::subscribeDelivery` 의 비교 한 줄.

## 3. 상한을 넘은 GOP 의 key 를 CATCH_UP 으로 다나
- options: ① 표시용(CATCH_UP 없음) ② CATCH_UP
- chosen: ① — 작업 목록 완료 기준 "첫 FRAME 은 KEY 이고 CATCH_UP 아님" 그대로.
- effect: 그 key 는 지연 표본(liveLatency)에도 들어간다(오래된 key 라 지연이 크게 잡힐 수 있다).

## 4. CATCH_UP 을 송신 쪽에서 어떻게 가르나
- options: ① `Out` 에 플래그 필드 ② 기존 약속 "rx_us == 0 이면 catch_up" 을 그대로 씀
- chosen: ② `Out::realtime()`(live && rx_us != 0) — backlog_since_ 시작 · 다음 값 계산 모두 이것으로.
- why: `send()` 가 이미 catch_up 이면 rx_us 0 을 넘긴다. 새 인자 없이 끝난다.

## 5. 라이브 pause 의 prefetch 상한
- options: ① pause 도 prefetch 64 에 셈(넘으면 stream_limit) ② 세지 않음
- chosen: ① — pause 한 라이브는 prefetch 와 같은 상태(채널만 잡고 프레임 없음)다. `prefetch_` 집합이 "프레임을 보내지 않는 라이브" 를 뜻하게 했다.
- effect: 64 개를 넘겨 pause 하면 ERROR{stream_limit, fatal:false} 이고 스트림은 계속 재생된다. 같은 상태로 다시 보낸 play · pause 는 아무것도 하지 않는다.

## 6. 라이브에 seek · speed · step 이 오면
- options: ① bad_request ② 무시
- chosen: ① `bad_request`("라이브 스트림은 play · pause 만 받는다"). 열려 있지 않은 sid 는 `not_found`.

## 7. H.264 SPS 에 bitstream_restriction 이 없을 때 reorder
- options: ① 없음(nullopt) ② 규격의 추정값(프로파일 · MaxDpbFrames)
- chosen: ① — PRD 의 "모르면 없음". Baseline 이라 0 이 확실한 경우도 지금은 싣지 않는다.
- effect: `nvr::nal::spsMaxReorder` 안에서 추정을 더하면 바뀐다.

## 8. 병합 뒤 실패한 시험(이름 미상)을 어떻게 다루나
- options: ① 앞 시도를 그대로 다시 냄 ② 부하 속 반복으로 흔들리는 시험을 찾아 고침
- chosen: ② — 새 M3 시험은 부하 속 반복에서 흔들리지 않았다. 기존 `MediaTlsTest.ClientMessageFloodIsRateLimited` 가 부하에서 PING 1000건을 보충량보다 느리게 보내 실패하므로 보낼 수 상한을 10000 으로 올렸다(끊기면 멈추므로 단언은 같다).
- effect: 그래도 병합 뒤 실패가 남으면 그 시험 이름을 보고에 남겨야 다음 시도가 고칠 수 있다. `StreamIdRangeAndStreamLimits` 는 4배 부하에서만 흔들려 손대지 않았다.
