# PLAN — M3: GOP 캐시 상한 · CATCH_UP · 라이브 prefetch/CONTROL · STREAM_INFO.reorder

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) M3:
- 캐시된 GOP 가 `gop_cache_max_ms` 를 넘으면 key 하나만 표시용으로 보내고 다음 key 를 기다린다.
- CATCH_UP 은 `backlog_since_`(라이브 송신 대기 300 ms 시계)를 시작시키지 않는다(2 MiB 큐 상한에는 센다).
- `OPEN_LIVE{prefetch:true}` 는 구독 · 프레임 버림 · STREAM_INFO 는 보냄.
- 라이브 sid 의 `CONTROL{play|pause}`: 새 구독을 먼저 만들고 옛 구독을 해제.
- SPS 재정렬 수 → STREAM_INFO `reorder`.

## 진행
- [x] `libs/nvrcore` `nal::spsMaxReorder()` — H.264 VUI bitstream_restriction 의 max_num_reorder_frames,
      H.265 SPS 의 sps_max_num_reorder_pics(가장 높은 하위 계층). `h264Resolution`/`h265Resolution` 을 `h264Sps`/`h265Sps`(SpsInfo{size, reorder})로 바꿔 한 번에 파싱.
- [x] `live/live_hub.*` — 생성자 `gop_cache_max_ms`(기본 2000), `Sub::key_only`. `subscribeDelivery` 에서 key~마지막 프레임 ts 차가 상한을 넘으면 catch_up 없이 key 만, `run` 에서 그 key 뒤 `skipping=true`.
- [x] `media/media_server.cpp` — `Out::realtime()` 로 backlog 시계에서 catch_up 제외, `liveInfo` 에 reorder, `Live` 구조체(sub · camera · channel · step), `subscribeLive(sid, lv, paused)`, `controlLive`(play/pause 교체, 그 밖 op 은 bad_request), 열리지 않은 sid 는 not_found.
- [x] 시험: `libs/nvrcore/tests/nal_test.cpp`(H264/H265 SpsMaxReorder), `tests/live/live_hub_test.cpp`(LongCachedGopSendsOnlyKeyThenNextKey · CachedGopWithinLimitIsSentWhole), `tests/media/media_live_control_test.cpp`(새 파일: 장GOP 조인 · 조인 버스트 · prefetch→play · 라이브 pause/play · reorder), `tests/media/media_perf_test.cpp`(prefetch→play p95 < 100 ms, 라벨 perf).
- [x] 빌드 · 시험 · check.ps1 (아래 "검증" 에 결과)
- [x] 기존 `media_tls_test.cpp` `OneTicketConnectionOpensTwoCamerasWithPerOpenTickets` 의 순서 경합 수정 — 두 스트림의 STREAM_INFO 는 다른 구독 스레드가 보내 순서가 없는데 sid 1 → 2 순으로 `next` 하며 앞서 온 sid 2 를 버려 10회 중 2회 실패했다. 순서 없이 둘 다 모으게 고쳤다(단언은 같다).

## 새로 온 사람이 알 것
- H.265 시험 SPS 는 nvr-deps 의 ffmpeg(libkvazaar)로 `-kvazaar-params gop=8` / `gop=lp-g4d3t1`, 320x240 으로 만들었다. ffprobe `has_b_frames` 가 7 · 0 으로 같은 값을 냈다.
- H.264 시험 SPS 는 시험 안의 `SpsWriter` 로 짓는다(이 PC 의 ffmpeg 에 libx264 가 없어 B-프레임 H.264 를 만들 수 없다).
- 설정값 `live.gop_cache_max_ms` 를 허브에 넘기는 한 줄은 소유 밖(server.cpp) — DECISIONS 1.
- 줄 끝은 CRLF(저장소 기존 파일과 같게).

## 검증
- `cmake --build build/check --config Release --parallel 2 --target nvrcore_test nvrsrv_live_test nvrsrv_media_test nvrsrv_media_perf_test` → 성공
- `bin/Release/nvrcore_test.exe --gtest_filter=Nal.*` → 9 통과
- `bin/Release/nvrsrv_live_test.exe` → 10 통과
- `bin/Release/nvrsrv_media_test.exe` → 29 통과 · 1 실패(위의 기존 순서 경합, 수정함)
- `bin/Release/nvrsrv_media_perf_test.exe --gtest_filter=*Prefetch*` → p95 4 ms, 통과
- `scripts/check.ps1` 첫 실행은 다른 작업과 겹쳐 컴파일러 힙 부족(C1060)으로 빌드 실패(코드와 무관). `cmake --build build/check --config Release --parallel 1` 뒤 `scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 686`
- Linux GCC 13 빌드는 이 PC 에서 돌리지 않았다(int64/long long 혼용 min/max · 중첩 구조체 기본 인자 없음을 눈으로 확인).

## 이번 재시도(t-20261024-194610-9e1c)
앞 시도(t-20261024-181238-f413, 커밋 8501c0d)는 통합 브랜치에 병합한 뒤 check 에서 1건이 실패해 되돌려졌다(ca78154).
실패한 시험 이름은 보고에 잘려 남지 않았다.
- [x] 앞 시도의 변경(208a256 의 apps · libs 부분)을 그대로 다시 적용(`git diff ca78154 208a256 -- apps libs | git apply`).
- [x] c08 이 들어간 지금 기준에서 빌드 · `scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 706`.
  (첫 실행은 다른 작업과 겹쳐 C1060 힙 부족으로 빌드 실패 — 코드와 무관. `cmake --build build/check --config Release -- /m:2` 뒤 다시 돌림.)
- [x] 부하 속 반복으로 흔들리는 시험 찾기: `nvrsrv_media_test --gtest_repeat=15` 3개 동시 + `nvrsrv_live_test --gtest_repeat=50`.
  새 시험(M3)은 모두 통과. 기존 `MediaTlsTest.ClientMessageFloodIsRateLimited` 가 45회 중 1회 실패("sent 1000 pongs 1000") —
  부하가 크면 클라이언트가 PING 1000건을 초당 보충량(100)보다 느리게 보내 상한에 걸리지 않는다. 병합 뒤 실패도 이것일 가능성이 높다.
  보낼 수 상한을 10000 으로 올렸다(끊기면 바로 멈추므로 단언은 그대로).
- [x] 고친 뒤 `nvrsrv_media_test --gtest_repeat=10` 4개 동시(큰 부하): `ClientMessageFloodIsRateLimited` 실패 없음.
  기존 `StreamIdRangeAndStreamLimits` 가 약 40회 중 3회 266행(닫은 뒤 15초 안 PONG)에서 실패 — 256 구독의 해제가
  구독 스레드 256개를 깨우는 기존 경로(`LiveHub::unsubscribe`, 이 카드가 바꾸지 않음)가 4배 부하에서 느린 것이고 시험 주석에도
  적혀 있다. check 는 ctest 를 하나씩 돌리므로 그 조건으로 `nvrsrv_media_test --gtest_repeat=10` 단독 → 10회 모두 30/30 통과.
- [x] `scripts/check.ps1` → 종료 코드 0, 706/706 통과(위, media_tls_test 수정 전. 수정은 시험 한 줄의 상한).

## 남은 일
- 소유 밖: `server.cpp` 의 `live::LiveHub hub(sessions);` → `live::LiveHub hub(sessions, cfg.live.gop_cache_max_ms);` (DECISIONS 1).
