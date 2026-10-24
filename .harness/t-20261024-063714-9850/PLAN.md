# PLAN — factory f-20261024-002920-8040 통합 브랜치에 c4 · c5 · c10 들여오기 + 부하에 약한 시험 고치기

## 목표
1. 서버 시험 안정화(t-20261024-033136-14bc 의 `apps/nvr-server/tests` 변경)를 그대로 적용한다. 제품 코드는 바꾸지 않는다.
2. 통합 검사의 부하성 실패로 되돌려진 카드 c4(서버 연결) · c5(Media 클라이언트) · c10(카메라 타일 · 그리드 뷰)의 완성본을 들여온다.
3. 클라이언트 시험 중 부하에 약한 것(고정 대기 · 짧은 상한 뒤 단언)을 조건 대기 + 넉넉한 상한으로 고친다. 판정 조건은 그대로.
4. `scripts/check.ps1` 종료 코드 0, CPU 부하 프로세스 4개 아래에서 지정한 ctest 묶음 3번 반복 통과.

## 진행
- [x] 1. 서버 시험: `git diff harness/t-20261024-002918-9c20 harness/t-20261024-033136-14bc -- apps/nvr-server/tests` 를 `git apply --3way` 로 적용(9개 파일, 충돌 없음).
      기준(9c20) 이후 이 브랜치에서 `apps/nvr-server/tests` 는 바뀌지 않았다(`git diff --stat harness/t-20261024-002918-9c20 HEAD -- apps/nvr-server/tests` 가 비어 있음).
- [x] 2. 카드 코드: 각 카드 브랜치의 마지막 커밋과 그 부모(= 그 작업이 갈라져 나온 통합 브랜치 지점)의 차이를 `.harness` 를 빼고 적용.
  - c4: `git diff 119ac9b 13b3ab2 -- . ':!.harness'` — `src/net/*`(8) · `tests/net/net_test.cpp` · `tests/support/fake_http_server.*` (11개, 모두 새 파일)
  - c5: `git diff 1582556 82759a8 -- . ':!.harness'` — `src/media/media_connection.*` · `tests/media/media_connection_test.cpp` · `tests/support/fake_media_server.*` (5개, 모두 새 파일)
  - c10: `git diff 2e3b37d 61c3b7f -- . ':!.harness'` — `src/gridview/*`(6) · `tests/gridview/grid_view_test.cpp` (7개, 모두 새 파일)
  - 겹치는 파일 없음: `apps/nvr-client/CMakeLists.txt` 가 `src/**` · `tests/<dir>/` 를 CONFIGURE_DEPENDS glob 으로 모으므로 CMake 를 고칠 필요가 없다(계약 1).
  - 각 카드의 계약 · 결정은 그 브랜치의 `.harness/<id>/PLAN.md` · `DECISIONS.md` (예: `git show "harness/t-20261024-030031-5888:.harness/t-20261024-030031-5888/DECISIONS.md"`). 코드를 그대로 가져왔으므로 결정도 그대로다.
- [x] 3. 클라이언트 시험 부하 내성(아래 "클라이언트 시험 수정")
- [x] 4. 확인(아래 "검증")

## 클라이언트 시험 수정
`apps/nvr-client/tests` 에서 `qWait` · `waitFor(…, 짧은 상한)` · `elapsed` 를 모두 훑었다.
- 고친 것
  - `sysmon/sysmon_test.cpp` `LocalResourceSampler.RealSamples` · `StartStopRepeated` — 표본을 기다리는 곳에서 `startNormalPriority()`(표본 스레드를 보통 우선순위로) + 상한 `kSampleWaitMs = 30000`. 아래 "발견" · DECISIONS 3.
  - `gridview/grid_view_test.cpp` — 디바운스(500ms) 뒤 resize 알림 · 첫 프레임 · 테마 다시 그림을 기다리는 상한 2000ms → 10000ms(6곳).
  - `monitors/monitors_test.cpp` `waitChanged` — 디바운스 뒤 windowsChanged 상한 3000ms → 10000ms.
  - `net/net_test.cpp` `Sse.ReconnectsWithLastEventId` — 1초 뒤 재접속 요청 상한 4000ms → 10000ms(“1초 넘게 기다린 뒤” 판정 `EXPECT_GE(t.elapsed(), 900)` 은 그대로).
  - `video/pipeline_test.cpp` `LivePipeline.OverloadEntersIOnlyAndRecovers` — 회복 뒤 한 바퀴(30장) 넣고 곧바로 "20장 넘게 표시" 를 보던 것을, 같은 조건이 될 때까지 기다리도록(상한 10초). 디코딩이 다른 스레드라 마지막 몇 장이 아직 안 왔을 수 있다.
- 그대로 둔 것(이유)
  - "기다린 뒤 더 오지 않는지" 를 보는 짧은 `qWait`(sysmon 134·156, layout_sync 245·273·343·359·416, media 118·325·381, gridview 212·273·286, net 452) — 늦어져도 거짓 실패를 만들지 않는다(앞 작업 14bc 의 결정 2 와 같은 판단).
  - `net_test` `RestClient.TimeoutAndConnectionLost` 의 `EXPECT_LT(t.elapsed(), 2000)`, `media` `NoResponseDisconnects`(PING 100ms · 한도 1000ms), `layout_sync` `DebounceCoalescesChangesAndUsesIfMatch`(150ms 간격 변경이 디바운스 500ms 안에 묶이는지) — 시간 자체가 판정이라 상한을 늘리면 판정이 약해진다. 지금까지 실패 기록도 없다.

## 발견
- 이 PC 는 4코어 8논리 프로세서다(`Win32_Processor`). 보통 우선순위 무한 루프 4개로는 sysmon 실패가 재현되지 않았고(RealSamples 4.0초 통과), 10개에서 재현됐다.
- `RealSamples` 의 "updated 0회" 는 상한이 짧아서가 아니라 표본 스레드가 돌지 못해서다: `LocalResourceSampler::start` 가 `QThread::LowPriority` 로 띄우므로 코어가 보통 우선순위 일로 다 차면 굶는다. 수정 전 부하 10개: RealSamples 실패 · 234초(상한 8초 뒤 소멸자의 join 이 227초), StartStopRepeated 도 실패. 수정 뒤 같은 부하: 4개 모두 통과(RealSamples 4.7초, 전체 47초).
- 클라이언트 CMake 는 glob 이라 카드 파일을 더해도 CMakeLists 를 고칠 일이 없다.

## 검증
- `cmake --build build/check --config Release --parallel`(처음부터 구성) → 성공, 빌드 로그 `warning C` 0건.
- 부하 10개 + `nvr_client_sysmon_test.exe --gtest_filter=LocalResourceSampler.*`: 수정 전 2 실패 / 수정 뒤 4 통과(위 "발견").
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 474`(비활성 `ProcessHelper.Sleep` · `SpawnAndSleep` 2개 별도), `warning C` 0건.
- 부하 4개(보통 우선순위 `powershell -Command while($true){}`) + `ctest --test-dir build/check -C Release --output-on-failure --timeout 300 -R "nvr_client|LiveHub|PlaybackTest|MediaServerTest|Rtsp|TestCamera|Cluster|Ingest|LocalResourceSampler"` 3번
  (스크립트는 `$TEMP` 에 두었다 지움 — 위 명령을 부하 프로세스 4개를 띄운 채 3번 돌리면 된다):
  - A. 처음 실행 — 이때 다른 작업 트리의 빌드(cl.exe 14개)와 다른 ctest 가 함께 돌아 CPU 100%:
    1회 exit 8(`MediaServerTest.LiveLatencyP99IsRecorded` 표본 212/300 · `RtspClientAuth.CredentialsAndFastReconnectCache` PLAY 10초 시간 초과 · `RtspClientUdp.StreamsOverUdp`),
    2회 exit 8(`MediaServerTest.LiveLatencyP99IsRecorded`), 3회(다른 빌드가 끝난 뒤) exit 0 · 83/83.
  - B. 다른 빌드가 없을 때 다시(회차마다 이 작업의 ctest 말고는 cl/link/ctest 없음을 기록): **3회 모두 exit 0, 83/83 통과**(248 s · 149 s · 155 s).
  - 주의: 이 `-R` 에서 `nvr_client` 는 아무 시험도 잡지 않는다(ctest 시험 이름은 gtest 이름 `GridViewTest.…` 등이다. `ctest -N -R nvr_client` → Total Tests: 0). 83개 = 서버 시험 + `LocalResourceSampler.*`.
- 그래서 클라이언트 시험 실행 파일 10개(`build/check/bin/Release/nvr_client_*_test.exe --gtest_brief=1`)도 같은 부하 4개 아래에서 3번: **3회 모두 10개 실행 파일 exit 0**(actions 17 · common 10 · gridview 13 · layout 38 · media 21 · monitors 15 · net 19 · sysmon 10 · ui 12 · video 22 = 177개, 회당 약 100초).

## 남은 일
- 이 목표 안에서는 없음.
- 알려 둘 것: 다른 작업 트리의 병렬 빌드와 겹치면(부하 4개보다 훨씬 무거움) 서버 시험 `MediaServerTest.LiveLatencyP99IsRecorded`(`c.next(Frame, 5s)` 가 5초 동안 프레임을 못 받아 212/300 에서 끝남) · `RtspClient*`(mediamtx PLAY 응답 10초 초과)가 아직 흔들린다. 서버 시험은 목표 1 에 따라 14bc 의 변경을 "똑같이" 적용만 했으므로 더 고치지 않았다. 고친다면 media_server_test.cpp:689 의 5초 상한 · rtsp_client_test 의 PLAY 대기가 출발점이다.
- 제품 쪽 메모: 표본 스레드의 `QThread::LowPriority` 때문에 바쁜 PC 에서는 리소스 표시가 몇 분씩 갱신되지 않을 수 있다(제품 판단이라 바꾸지 않음, DECISIONS 3).
