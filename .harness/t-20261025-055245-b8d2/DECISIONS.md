# DECISIONS — c13 S7 스트림 진단 · 지연 측정 / S18 시스템 상태

## 1. "창 › 시스템 상태" 메뉴 항목을 넣을지(addToolWindow)
- options: (a) `host->addToolWindow` 로 "창" 하위 메뉴까지 만든다 · (b) `window->addToolWindow` 로 별도 창만 등록하고 메뉴는 미룬다
- chosen: (b)
- why: `tests/app/app_test.cpp` `ScreensInstalledAfterLoginBuildMenu` 가 주 메뉴의 하위 메뉴 수를 2개로 고정해 둬서 "창" 하위 메뉴가 생기면 전체 검사가 깨진다. c8 · c12 도 같은 까닭으로 메뉴를 미뤘다. 의도 `system.health` 는 그대로 별도 창(objectName `health`)을 연다.
- effect: 지금은 S1 상태 표시줄 [시스템 상태] · `system.health` 의도로만 열린다. 바꿀 곳(이 카드 밖): tests/app 의 하위 메뉴 수 단언을 풀고 `screens/health/install.cpp` 의 `window->addToolWindow` 를 `host->addToolWindow` 로 바꾸면 "창 › 시스템 상태" 가 생긴다(시험 `HealthInstall` 의 마지막 단언도 함께).

## 2. 타일 오른쪽 클릭 [스트림 진단]을 어디서 거나
- options: (a) gridview/live 에 타일 메뉴 신호를 더한다(다른 카드 영역) · (b) 앱 이벤트 필터로 그리드(GridView)까지 올라온 오른쪽 클릭을 잡는다
- chosen: (b) `health::TileMenuFilter`
- why: gridview · live 는 이 카드가 고칠 수 없는 경로다. 타일이 오른쪽 클릭을 처리하지 않으면 QContextMenuEvent 가 부모 GridView 로 올라오므로 그때만 잡는다 — 나중에 타일 · 라이브 화면이 자기 메뉴를 만들면 이벤트가 올라오지 않아 그쪽이 이긴다.
- effect: 타일 메뉴가 생기면 그 메뉴에 "스트림 진단"(camera.diagnose) 항목을 넣고 `installHealth` 의 `installEventFilter` 줄을 지우면 된다.

## 3. 프레임 지연의 p95 · 측정 창(1분 · 10분 · 1시간) · 분포 막대 · 측정 초기화
- options: (a) video/ 에 p95 · 분포 · 창 길이를 더한다(다른 카드 영역, 공개 API 변경) · (b) 지금 공개된 `LivePipeline::latency()`(최근 300 프레임 p50 · p99)만 읽는다
- chosen: (b)
- why: 목표가 "기존 video/latency_stats · 파이프라인 통계 공개 API 를 읽기만" 이다. p95 목표는 p99 < 목표면 ✓, p50 ≥ 목표면 ▲, 그 사이는 ○ 판정 보류로 정직하게 가른다. 측정 초기화는 `LivePipeline::reset()` 이 디코더 · 영상까지 비우므로(읽기 전용이 아님) 단추를 꺼 두었다. 분포 칸은 빈 상태로 이유를 적는다.
- effect: 필요한 것(이 카드 밖): `LatencyStats` 에 p95 · 막대 칸 수, `LatencyWindow` 에 창 길이 선택, 통계만 비우는 `resetStats()`. 생기면 `health_logic::latencyRows` 와 `DiagnosticsPage::buildLatency` 만 바꾸면 된다.

## 4. 네트워크 · 시스템 추가 지연 줄
- options: (a) tx_us 와 PC 수신 시각을 그대로 빼서 보인다 · (b) 시계 오프셋 보정이 생길 때까지 "—"
- chosen: (b)
- why: `latency_stats.h` 가 밝히듯 서버 값과 클라이언트 값은 다른 시계라 더하거나 빼지 않는다. 틀린 값을 보이는 것보다 비워 두는 편이 낫다.
- effect: 연결 때 잰 오프셋이 공개되면 `latencyRows` 의 두 줄을 채운다.

## 5. 녹화 무결성(S18-01)의 판정 근거
- options: (a) 서버 전용 무결성 API 를 기다려 서버 준비 중 · (b) 이미 있는 `GET /api/v1/recordings/timeline`(닫힌 세그먼트 색인 구간)으로 칸을 판정
- chosen: (b)
- why: 설계의 판정 기준("세그먼트가 실제로 닫혀 인덱스에 기록됐는지")이 바로 색인 구간이다. 칸 = 1시간, 칸 안 공백 2초 초과 = ✕, 아직 닫히지 않은 세그먼트 때문에 지금부터 2분은 판정하지 않는다. 24시간 동안 구간이 하나도 없는 카메라는 "– 녹화 기록 없음"(스케줄 외와 구분할 정보가 없다). "? 시각 신뢰 낮음" 은 서버 정보가 없어 쓰지 않는다.
- effect: 스케줄 · 시각 신뢰 정보가 서버에 생기면 `integrityFromTimeline` 에 Cell 종류를 더한다. 공백 허용치 · 유예는 `IntegrityOptions` 로 바꾼다.

## 6. 시스템 상태에서 서버 응답에 없는 항목
- options: (a) 카드 · 구역마다 서버 준비 중 · (b) 가까운 값으로 채운다
- chosen: (a) — 카메라 연결 수 · 라이선스/인증서 · 볼륨(응답에 volumes 가 없을 때) · 시각 오차(S18-04) · 디스크 S.M.A.R.T.(S18-03) · 상대 노드 · 자가시험 · KEK · 암호 모듈 복구 단계(S18-07) · 진단 패키지 내보내기
- why: 가짜 데이터 금지. 지금 `GET /api/v1/system/health` 는 `kcrypto_state · cameras · recording · role · epoch` 만 준다.
- effect: 서버 필요: `GET /api/v1/system/health` 의 `volumes[]`(있으면 sysmon 이 바로 읽는다) · 카메라 연결 수 · 라이선스, `GET /api/v1/system/time`, `GET /api/v1/system/disks`, `GET /api/v1/system/kcrypto`(노드별 · 자가시험 · KEK), `POST /api/v1/system/kcrypto/reinit`, `POST /api/v1/cluster/failover`, `POST /api/v1/system/diagnostic-package`, `POST /api/v1/cameras/ntp`.

## 7. S7 에서 서버에 없는 요소
- options: (a) 서버 준비 중으로 보인다 · (b) 숨긴다
- chosen: (a) — 녹화 큐 카드 · GOP(fps · GOP 의 GOP 자리) · 권고(S7-04) · [시험 연결 열기] · 시청자 수 · [로그 내보내기]
- why: 화면 모양은 캔버스대로 두고 값만 비운다(가짜 데이터 금지).
- effect: 서버 필요: diagnostics 응답의 `gop` · `record_queue` · `viewers` · `advice`, `PUT /api/v1/cameras/{id}/encoder`, `POST /api/v1/cameras/{id}/diagnostics/live-test`, `GET /api/v1/cameras/{id}/diagnostics/log`.

## 8. 시도 경로 · 결과 이름
- options: 서버가 경로 이름을 주지 않으므로 클라이언트가 단계에서 추정
- chosen: 시도 1 = 최초 연결, OPTIONS 가 생략(캐시)된 시도 = 빠른 재연결, 그 밖 = 재연결. 결과는 FAILED 가 STREAMING 뒤면 ▲ 끊김, 앞이면 ✕ 실패, 끝 표시가 없는 마지막 시도는 ○ 진행 중, 그 앞 시도는 ○ 닫힘.
- why: `camera_session_manager.cpp` 의 시도 기록 모양(stages · ok)에서 정확히 가를 수 있는 최소 규칙.
- effect: 서버가 `path` 를 주면 `summarizeAttempt` 에서 그 값을 쓰게 바꾼다.
