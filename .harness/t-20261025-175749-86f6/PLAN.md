# PLAN — N4 PullPoint 이벤트 구독 (factory f-20261025-175151-03a8 카드 c2)

## 목표
작업 목록 N4 · PRD R5.4 · R5.2(3단계): 카메라별 PullPoint 구독기, 조사 3단계의 Events GetServiceCapabilities 저장,
OnvifManager 의 구독기 수명 관리(lease · 녹화 대상 주입 지점), 고정 XML 시험. `scripts/check.ps1` 종료 코드 0.
고칠 수 있는 경로: `apps/nvr-server/src/onvif/**` · `apps/nvr-server/tests/onvif/**` 뿐(server.cpp · ingest · docs 는 읽기 전용).

## 진행
- [x] `onvif/parsers.*` — `parseEventServiceCapabilities` · `parseCreatePullPointSubscription` · `parseRenew` · `parsePullMessages`(+ 내부 xs:dateTime 파서)
- [x] `onvif/soap.*` — `SoapClient::call(url, body, auth, header_xml)`: 보안 헤더 뒤에 WS-Addressing 헤더를 덧붙인다(Digest 재시도 때도)
- [x] `onvif/probe.cpp` 3단계(stepServices) — services.events 가 있으면 `<tev:GetServiceCapabilities/>` → `capabilities.events = {ws_pullpoint, max_pullpoints}`. 8단계(stepEvents)는 덮어쓰지 않고 `update` 로 합친다
- [x] `onvif/pullpoint.h/.cpp` — `PullPointOptions`(기본 PRD 값) · `PullPointTarget` · `PullPointSubscriber`
- [x] `onvif/onvif_manager.*` — `setLeaseHolder` · `setRecordingFilter` · `setEventSink` · `setPullPointOptions` · `reconcileSubscriptions` · `eventStatus`; startupCheck 가 맞춤 스레드를 띄우고 소멸자가 모두 Unsubscribe
- [x] 시험 `tests/onvif/pullpoint_test.cpp` + 고정 XML `tests/onvif/data/pullpoint/*.xml` · `data/hikvision/tev_GetServiceCapabilities.xml`, probe_test 에 단언 추가
- [x] 빌드 · 시험 · check.ps1 (아래 "검증" 에 결과)

## 구조(새로 온 사람용)
- `PullPointSubscriber`(pullpoint.cpp `run`): 남은 구독(stale_subscription)이 있으면 Unsubscribe → Create(InitialTerminationTime=termination)
  → persist({address, reference_parameters}) → SetSynchronizationPoint → [renew_at 이 되면 Renew, 아니면 PullMessages(Timeout=min(pull_timeout, renew_at−now), MessageLimit)] 반복.
  renew_at = 지금 + (TerminationTime − CurrentTime, 카메라 시계) − renew_before. 실패(Create · Renew · Pull) → Unsubscribe 시도 → `camera.event_unavailable`(바뀔 때 한 번 · 로그는 매번) → backoff 대기 → 처음부터.
  멈춤(requestStop/소멸) → 진행 중 Pull 이 돌아오면 Unsubscribe, 성공하면 persist(null).
- 구독 주소로 가는 요청은 wsa:Action · wsa:To(카메라가 알린 주소 그대로) · ReferenceParameters 를 헤더에 싣고, HTTP 는 events 주소의 host:port 로 바꿔 보낸다(`reachable`).
- `OnvifManager::reconcileSubscriptions`: lease(기본 true)가 없으면 모두 멈춤. 있으면 `enabled && filter(id)(기본 true) && capabilities.events.ws_pullpoint && services.events` 인 카메라만 구독. 대상 · 자격 증명이 바뀌면 다시 띄운다. 구독기의 persist 는 `saveSubscription` 이 `capabilities.events.last_subscription` 을 `caps_mu_` 아래에서 읽고-고쳐-쓴다. probeCamera 는 capabilities 를 통째로 바꾸므로 같은 잠금 아래에서 last_subscription 을 옮겨 둔다.
- startupCheck 가 `reconciler_` 스레드(reconcile_interval=5초)를 띄운다. 소멸자: reconciler 멈춤 → 모든 구독기 requestStop → 거둠(Unsubscribe 가 동시에 나간다).

## 바깥에서 할 일(경로 밖 — DECISIONS.md 4 · 1 · 9)
- `ingest/routes.cpp` 진단 라우트에 `onvif.eventStatus(id)` 를 붙인다.
- 서버 조립이 `onvif.setEventSink(...)` 로 events.db 에 잇는다. H1 이 `setLeaseHolder(holdsLease)` 를 잇는다.
- PRD R5.3 capabilities 주석에 `events.last_subscription` 을 적는다.

## 검증
- 구성: 처음에 `-G "Visual Studio 17 2022"` 로 잘못 구성했다(이 PC 에는 VS 2026 만 있다). build/check 를 지울 수 없어(경로 제한)
  `cmake --fresh -S . -B build/check -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:\workspace_cpp\nvr-deps` 로 캐시를 다시 썼다 → 성공(vcpkg 잠금 대기로 약 21분)
- `cmake --build build/check --config Release --target nvrsrv_onvif_test` → 성공, 새 파일에서 경고 없음
- `nvrsrv_onvif_test.exe` 3회 → 매번 `[ PASSED ] 43 tests`
- 부하: 같은 실행 파일 6개를 동시에 `--gtest_repeat=3` → 18/18 회 `[ PASSED ] 43 tests`
  (처음 부하 실행에서 시험 도우미가 null 인 last_subscription 에 value() 를 불러 예외 — 시험 쪽 대기 조건을 고쳤다)
- 처음 돌렸을 때 실패 3건과 처리:
  - `OnvifProbeTest.RestartDoesNotProbeAgain…`: 조사한 hikvision 카메라를 이제 PullPoint 로 구독해 요청 수가 1 늘었다. 이 시험은 요청 수로 "다시 조사하지 않음" 을 보므로 그 관리자에 `setLeaseHolder(false)` 를 줘 구독을 껐다(단언은 그대로)
  - `FailureEmitsUnavailableAndBacksOff`: 다시 시도할 때 state 가 starting 으로 바뀌어 이벤트가 두 번 나갔다 → `unavailable_reported_` 플래그로 고쳤다(구현 버그)
  - `RestartUnsubscribesLeftoverSubscriptionFirst`: 시험의 find 기대값 오류(`<` 때문에 1) → 고쳤다
- `scripts/check.ps1` 1회차: 983개 중 982개 통과. `RtspClientUdp.StreamsOverUdp` 1건 실패("UDP 를 연 mediamtx 를 띄우지 못했다" — 다른 작업자와 동시에 돌 때의 포트 문제. 이 작업은 rtsp 를 건드리지 않았다).
  `ctest -R RtspClientUdp --repeat until-fail:3` 단독 → 3/3 통과
- `scripts/check.ps1` 2회차: exit 8 — 다시 983개 중 `RtspClientUdp.StreamsOverUdp` 1건만 실패(같은 이유: mediamtx 가 UDP 리스너를 열지 못하고 바로 끝남).
  `ctest -R ^Rtsp`(rtsp 시험 묶음 전체)로 돌려도 이것만 실패하고, 단독으로는 통과한다 — 순서 · 환경에 따라 흔들린다.
  `nvr_rtsp_test` 는 `nvrsrv_rtsp` 만 링크한다(tests/rtsp/CMakeLists.txt) — 이 작업의 onvif 코드와 무관하다.
  앞 작업 t-20261024-063714-9850 · t-20261024-041614-c7a8 의 PLAN 에도 같은 시험이 같은 식으로 실패한 기록이 있다(원래 있던 흔들림).
  이 작업은 rtsp 시험을 고칠 수 없는 경로라 손대지 않았다.

## 추가 지시 반영(시험 exe 직접 실행 금지)
- 앞에서는 `nvrsrv_onvif_test.exe` 를 PATH 에 ffmpeg\bin 만 넣고 직접 실행했다(Qt 를 링크하지 않는 실행 파일이라 오류 창은 뜨지 않았다).
  확인: `Get-Process | ? Path -like "*t-20261025-175749-86f6*"` → 남은 프로세스 없음.
- 이후 시험은 ctest 로만 돌린다(PATH 에 nvr-deps\ffmpeg\bin · nvr-deps\Qt\6.8.3\msvc2022_64\bin, `QT_QPA_PLATFORM=offscreen`):
  `ctest --test-dir build/check -C Release -R "Onvif|PullPoint" --timeout 300` → `100% tests passed, 0 tests failed out of 43`
- 이어서 하는 사람도 같은 방식으로: 하나만 돌릴 때는 `ctest --test-dir build/check -C Release -R <이름>`.

## 하지 않은 것
- 실 카메라(cameras.local.json) 구독 확인은 하지 않았다 — 선택 사항이고, 이 경로에서 실연결 시험을 하려면 따로 도구를 만들어야 한다. 고정 XML 시험으로 완료 기준을 덮었다.
