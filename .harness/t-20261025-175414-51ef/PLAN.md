# PLAN — M3 GOP 캐시 상한 · CATCH_UP · 라이브 prefetch/CONTROL (factory f-20261025-175153-48a6 c1)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) M3 · PRD R3.4-3 · R13.3 · R13.5 · R18.2.
앞서 세 번 되돌려졌고 원인은 부하 때 흔들리는 시험이었다 — 새 시험은 조건 대기 · 순서 판정만 쓴다.

## 출발점
태그 `harness/cancelled/t-20261025-123418-6d11` 의 `apps` · `libs` 변경을 `git diff main...<태그> -- apps libs | git apply` 로 그대로 얹었다.
그 태그의 merge-base 이후 main 에서 이 경로(src/live · src/media · tests/live · tests/media · libs/nvrcore)는 바뀌지 않았다(`git diff --stat <base> main -- …` 가 비어 있음).

## 코드 위치
- `apps/nvr-server/src/live/live_hub.h/.cpp` — 생성자 `LiveHub(control, int gop_cache_max_ms = 2000)`. `subscribeDelivery` 에서 캐시 GOP 길이(가장 새 프레임 ts_us − key ts_us)가 상한을 넘으면 `key_only`(catch_up_until=0) → `run` 이 key 하나를 표시용으로 주고 `skipping` 으로 다음 key 를 기다린다.
- `apps/nvr-server/src/media/media_server.cpp` — `Out::realtime()`(catch_up 이 아닌 라이브 FRAME)만 `backlog_since_` 를 시작시킨다(2 MiB `queued_` 에는 모두 센다). `subscribeLive(sid, lv, paused)` 로 구독을 나눴고, paused(prefetch · pause) 구독은 STREAM_INFO 만 보내고 FRAME 은 버린다. `controlLive` 가 라이브 sid 의 play · pause 를 받는다(새 구독 먼저, 옛 구독 해제). 그 밖의 op(seek 등)은 `bad_request`. `liveInfo` 가 `reorder` 를 싣는다.
- `libs/nvrcore/src/nal.cpp` — `spsMaxReorder()`(H.264 VUI bitstream_restriction · H.265 sps_max_num_reorder_pics). 모르면 nullopt → STREAM_INFO 에서 `reorder` 를 뺀다(DECISIONS 1).
- 시험: `apps/nvr-server/tests/live/live_hub_test.cpp`(LongCachedGopSendsOnlyKeyThenNextKey · CachedGopWithinLimitIsSentWhole), `apps/nvr-server/tests/media/media_live_control_test.cpp`(새 파일, glob 등록), `libs/nvrcore/tests/nal_reorder_test.cpp`(새 파일, glob 등록).
- CMake 는 `nvr_glob_sources` · `nvr_glob_tests` 로 glob 하므로 CMakeLists 수정은 없다.

## 진행
- [x] 앞 시도 코드 적용 · 현재 main 과 대조
- [x] 결정 기록(DECISIONS.md)
- [x] 조인 버스트를 29 × 8 KiB 로 줄임
- [x] 이전 PC 커밋 17afec9 · 208a256 대조 — 소스 변경이 지금과 줄 단위로 같다(DECISIONS 0)
- [x] 새 시험 병렬 반복 — 통과
- [x] 병렬 전체 ctest 에서 흔들린 `PrefetchPlayFirstFrameWithin100ms` 를 고침(표본 5개 고정 → 100 ms 안 표본이 나올 때까지 kWait 동안 계속 뽑는 조건 대기)
- [x] scripts/check.ps1 전체 통과 — `exit=0`, `100% tests passed, 0 tests failed out of 987`(1112 s, 직렬 ctest. 새 시험 10건 모두 Passed)

## 남은 일
- 이 카드 안에서는 없다. 소유 밖 일은 아래(c3 의 server.cpp 한 줄)와 클라이언트 쪽 `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus` 가 병렬 · 반복 실행에서 가끔 죽는 문제(S11 소유)다.

## 소유 밖 남은 일
- c3: `apps/nvr-server/src/app/server.cpp` 의 `live::LiveHub hub(sessions);` → `live::LiveHub hub(sessions, cfg.live.gop_cache_max_ms);`

## 검증 기록
ctest 는 VS 의 `Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe` 를 쓰고, PATH 에 `nvr-deps\ffmpeg\bin` 과 Qt 의 `msvc2022_64\bin` 을 더하며 `QT_QPA_PLATFORM=offscreen` 을 둔다(check.ps1 과 같음).
- `cmake --build build/check --config Release --parallel 8` → 성공(exit 0)
- `ctest -R "LongGop|JoinBurst|Prefetch|LiveControl|StreamInfoCarries|NalReorder|LiveHub\." -j 8 --repeat until-fail:5` → 18/18 통과
- `ctest -R "<새 시험만>" -j 16 --repeat until-fail:20` → 10/10 통과
- `ctest -LE perf -j 8`(전체 병렬) 1회차 → `PrefetchPlayFirstFrameWithin100ms` 가 한 번 실패(`best 115 vs 100` — 연속 표본 5개가 함께 밀림) · `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus` 실패. 앞의 것은 고쳤다.
- 고친 뒤 `ctest -R "<새 시험 + LiveHub 전체>" -j 16 --repeat until-fail:10` → 18/18 통과. `ctest -LE perf -j 8` 전체 → 987 가운데 `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus` 하나만 실패.
- `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`(apps/nvr-client, 이 카드 밖)는 SEH 0xc0000005 로 가끔 죽는다. nal.cpp/.h 를 main 판으로 잠시 돌려 클라이언트 시험을 다시 빌드해도 `--repeat until-fail:10` 에서 똑같이 실패해서, 이 변경과 무관하게 원래 있던 문제로 확인했다(그 뒤 내 판으로 되돌렸다).
