# 결정 기록 — t-20261024-033136-14bc (부하에 약한 시험 고치기)

## 1. 공용 대기 헬퍼를 어디에 두나
- options: ① `support/test_support.h` 에 `nvr::test::waitUntil` 하나 추가 ② 이미 있는 지역 헬퍼(record_env.h · probe_test.cpp · server_env · media 픽스처)를 하나로 모으기 ③ 시험마다 지역 헬퍼
- chosen: ① — 새로 고치는 곳(live · playback · rtsp UDP · TestCamera)만 이것을 쓴다. 기존 지역 헬퍼는 그대로 둔다.
- why: 목표가 "없으면 시험 지원 코드에 작은 waitUntil 하나만". 기존 지역 헬퍼를 옮기는 것은 이 목표 밖의 리팩터링이다. `using namespace nvr::test` 를 쓰는 시험 파일이 없어 이름이 부딪치지 않는다.
- effect: 이후 시험은 `nvr::test::waitUntil(pred, timeout=30s)` 를 쓰면 된다. 지역 헬퍼를 없애려면 각 파일에서 호출을 바꾸면 된다.

## 2. "기다린 뒤 더 오지 않는지" 를 보던 짧은 sleep 을 어떻게 하나
- options: ① 조건 대기로 완전히 바꾼다(부정 검사 창이 사라짐) ② 조건 대기 뒤에 원래 길이의 짧은 sleep 을 "넘쳐 오지 않는지 보는 창" 으로 남긴다
- chosen: ② (LiveHub.UnsubscribeFromInsideConsumer · CachedFramesAreMarkedCatchUpWithArrivalTime · PlaybackTest.StepForwardAndBackwardWhilePaused 의 step(-1))
- why: 판정(정확히 1회 · 정확히 13개 · 마지막이 pos)을 약하게 하지 않으려면 "더 오지 않음" 을 볼 창이 필요하다. 이 sleep 은 부하에서 늦어져도 거짓 실패를 만들지 않는다(늦으면 넘친 것을 덜 볼 뿐).
- effect: 부하에서 흔들리던 원인(조건이 아직 안 됐는데 단언)은 없어졌다. 창 길이는 각 시험의 `sleep_for` 한 줄.

## 3. MediaServerTest.LiveLatencyP99IsRecorded 의 표본 수
- options: ① 300장만 넣고 300개 표본을 기대(원래) ② 표본 300개가 모일 때까지(최대 60초) 계속 넣는다 ③ 표본 수 기대를 낮춘다
- chosen: ②
- why: 부하로 송신 큐가 300 ms 넘게 밀리면 서버가 다음 IDR 까지 버린다(media_server.cpp `kMaxLiveBacklogUs`, PRD R18 3 — 제품의 정상 동작). 그래서 300장을 넣어도 245개만 오는 일이 생긴다. 목표 4 대로 "측정 대상 수가 다 모일 때까지 기다리는 것" 만 바꾸고, 표본 수 300 · p99 < 100 ms 기준은 그대로 둔다.
- effect: 버려진 프레임은 표본에 들어가지 않는다(버려지는 것 자체가 R18 3 의 동작). 원래처럼 "300장 모두 도착" 을 보려면 feeder 의 조건을 `i < n` 으로 되돌리면 된다.

## 4. PlaybackTest 의 "N초 재생한 뒤 본다" 를 몇 장 기다리기로 바꾸나
- options: ① 단언의 최소값만 넘기면 멈춘다 ② 원래 sleep 이 모으던 분량(또는 검사가 뜻을 갖는 분량)까지 기다린다
- chosen: ② — 1x: 61장(약 2초, `wall_s > 1.5` 와 속도 비교가 뜻을 갖도록), 8x · 32x: 16장(“1초에 15장 이하” 가 걸러낼 수 있는 수), 역 1x: 40장 넘게 + GOP END 3개, 그 밖은 단언의 최소값.
- why: ① 로 하면 표본이 줄어 판정이 사실상 약해진다(예: 32x 에서 9장이면 "1초 15장 이하" 가 늘 참).
- effect: 숫자는 각 `waitFrames(col_, n)` 호출에 있다.

## 5. 시험 카메라 기동 재시도 범위
- options: ① 생성자만 새 포트로 3번 ② 생성자는 새 포트로 3번, 공개 `startPublishers()`(게시자만 다시)는 같은 포트로 3번 ③ 둘 다 내부에서 겹쳐 재시도
- chosen: ② — 생성자는 서버 + 게시자를 새 포트로 다시(최대 3번), `startPublishers()` 는 시험이 이미 URL 을 쥐고 있어 포트를 바꿀 수 없으므로 같은 포트에서 게시자만 다시(최대 3번). 준비 대기는 단계마다 60초.
- why: 겹쳐 재시도하면 최악 9×60초로 ctest 시간 제한(300초)을 훨씬 넘는다. 생성자 쪽 최악은 3×(60+60)초지만 이는 실제로 고장 났을 때만이다.
- effect: `test_support.cpp` 의 `kReadyTimeout` · `kStartAttempts` 두 상수.
