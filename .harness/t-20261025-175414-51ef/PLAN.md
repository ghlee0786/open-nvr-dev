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
- [ ] scripts/check.ps1 전체 통과
- [ ] 새 시험 병렬 반복(`ctest -j 8 --repeat until-fail:5`)

## 소유 밖 남은 일
- c3: `apps/nvr-server/src/app/server.cpp` 의 `live::LiveHub hub(sessions);` → `live::LiveHub hub(sessions, cfg.live.gop_cache_max_ms);`

## 검증 기록
(아래에 명령과 결과를 적는다)
