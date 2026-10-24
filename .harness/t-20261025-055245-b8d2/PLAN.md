# PLAN — c13 S7 스트림 진단 · 지연 측정 / S18 시스템 상태

## 목표
Diagnostics.dc.html · Health.dc.html · 설계 문서 S7 · S18 대로 만든다.
- S7(objectName `S7`): 진단 작업 공간(`setWorkspacePage(Diagnostics)`), 의도 `camera.diagnose {camera}` · 라이브 타일 오른쪽 클릭.
  스트림 정보(서버 `GET /api/v1/cameras/{id}/diagnostics`) · 지연 측정(`LivePipeline::latency()` 를 읽기만).
- S18(objectName `S18`): 의도 `system.health` · 별도 창(`addToolWindow` 자리), `GET /api/v1/system/health` + sysmon
  (`fromHealthJson` · `LocalResourceSampler` 읽기만)으로 노드 · 볼륨 · 디코더 · 암호 모듈 · 녹화 n/N. 없는 항목은 ServerPending.
- 시험 `tests/screens_health/`, 시나리오 `e2e/scenarios/s7-*.json` · `s18-*.json`, 비교 이미지 S7 · S18.

## 진행
- [x] `health_logic` — 진단 응답 해석 · 시도 요약 · 단계 워터폴 · 지연 줄과 판정 · 건강 응답 · 녹화 무결성 칸 · 표기
- [x] `health_widgets` — 상태 카드(StatCard) · 카드 틀 · 색조(tone) 속성 · 구획 단추 · 화면 QSS
- [x] `live_probe` — 열린 라이브 타일의 파이프라인 찾기(주 창 · 분리 창) · 그리드 오른쪽 클릭 메뉴(TileMenuFilter)
- [x] `diagnostics_page`(S7) — 머리(카메라 · 채널 · 연결/지연 · 갱신 · 로그 내보내기) · S7-02 6지표 · S7-03 워터폴 2개 · S7-04 권고(서버 준비 중)
      · S7-05 시도 기록(전체 / 실패 · 끊김, 끊김 → 녹화 무결성 보기) · 라이브 채널 닫힘 · S7-06 지연 카드 · 구간 표 · 분포(빈 상태)
- [x] `health_page`(S18) — 머리(문제 n건 · 갱신 · 진단 패키지) · 서버 응답 없음 띠(1·2·4·8초 재시도) · S18-07 암호 모듈 ERROR 띠
      · S18-02 카드 6개 · S18-01 녹화 무결성(칸 클릭 → playback.open, 정상 접기, 첫 문제 카메라 스트림 진단) · S18-04 · S18-03(서버 준비 중)
      · S18-05 암호 모듈 · S18-06 이 클라이언트
- [x] `install.cpp` — 진단 작업 공간 · camera.diagnose · system.health · 별도 창 `health` · 타일 메뉴 필터
- [x] 빌드 · 시험 `nvr_client_screens_health_test`
- [x] E2E `s7-diagnostics` · `s18-health` + 비교 이미지 보고
- [x] 전체 검사 `scripts/check.ps1`

## 코드 위치
- `apps/nvr-client/src/screens/health/` — health_logic · health_widgets · live_probe · diagnostics_page(S7) · health_page(S18) · install
- `apps/nvr-client/tests/screens_health/` — health_logic_test · health_page_test
- `apps/nvr-client/e2e/scenarios/s7-diagnostics.json` · `s18-health.json`

## 발견
- 서버 `GET /api/v1/cameras/:id/diagnostics`(camera.manage) = `{camera_id, channels:{record|live:{state, attempts[{attempt, started_us, ok,
  stages[{stage, t_ms(시도 시작부터 누적), ok, skipped, detail}]}], stats{bitrate_kbps, fps, lost, jitter_ms, clock_skew_ms?}}}}`
  (`apps/nvr-server/src/ingest/camera_session_manager.cpp`). 실패는 실패 단계(ok=false) 뒤에 `FAILED`(detail "단계: 원인"), 스트리밍 뒤 끊김도 `FAILED`.
- 서버 `GET /api/v1/system/health` = `{kcrypto_state, cameras, recording, role, epoch}` 뿐(`apps/nvr-server/src/app/server.cpp`). volumes · cpu 는 없다.
- `GET /api/v1/recordings/timeline?cameras=a,b&from&to&res_ms` = `{cameras:[{id, spans:[[b,e,kind]], events}]}` — 닫힌 세그먼트 색인 구간.
- 타일에는 오른쪽 클릭 메뉴가 없다(gridview · live). `MainWindow::addToolWindow/openToolWindow` 로 메뉴 없이 별도 창을 쓸 수 있다(창 objectName = id).
- tests/app 이 주 메뉴 하위 메뉴 수를 2개로 고정 → "창" 메뉴를 넣지 못했다(DECISIONS 1).

## 결정
DECISIONS.md 1–8(창 메뉴 보류 · 타일 메뉴 필터 · p95/분포/초기화 · 네트워크 줄 · 무결성 판정 · S18 서버 준비 중 항목 · S7 서버 준비 중 항목 · 시도 경로 이름).

## 검증(이 세션)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` →
  `cmake --build build/check --config Release --target nvr_client_screens_health_test` — 이 카드 파일에서 오류 · 경고 없음.
- `build/check/bin/Release/nvr_client_screens_health_test.exe`(offscreen, PATH 에 Qt · ffmpeg bin) — 11/11 통과, `--gtest_repeat=3` 도 통과.
  처음 1건 실패는 시험 기댓값 잘못(일반 경로 마지막 시도 = 실패한 #2, 2000 ms) → 기댓값을 고쳤다.
- E2E(헤디드, 실서버 + 더미 카메라): `cmake --preset e2e` · `cmake --build --preset e2e`(NVR_DEPS 설정),
  `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s7-*.json" -ApiPort 27680 -MediaPort 27681 -DriverPort 27690` → s7-diagnostics 30/30,
  같은 포트로 `s18-*.json` → s18-health 22/22.
- 비교 이미지 `data/e2e/compare/s7-diagnostics-S7.png` · `s18-health-S18.png` 를 열어 봤다.
  - 고친 것: 카메라 시계 차이 0 이 "−0.0초" 로 보임 → 0.05초 미만은 "0.0초". S18 카드 설명이 좁은 카드에서 잘림 → 줄바꿈.
  - S7 남은 차이: 카드 값이 실서버 값(1.9 Mbps · 16.3 fps · 손실 0개 · 녹화 큐 '—'), 패킷 손실이 % 대신 누적 개수,
    빠른 재연결 기록이 없어 오른쪽 워터폴은 안내 글, 권고 띠가 캔버스의 한 줄 대신 '서버 준비 중' 카드(높이 큼), 단계 이름에 detail(→ 401 · Digest) 없음.
    지연 보기는 그리드에 이 카메라 타일이 없어 빈 상태(data/e2e/s7-diagnostics/latency.png).
  - S18 남은 차이: 별도 창이라 AppBar · 메뉴가 없음, 카메라 시계 띠 · '예시 상태' 전환 없음, 카메라 연결 · 라이선스 · 저장(볼륨 없음)이 '—',
    시각 오차 · 디스크가 '서버 준비 중' 카드, 암호 모듈은 이 노드만. 무결성 칸은 데모 서버가 최근 24시간 중 약 34분만 녹화해서 모든 카메라가
    ✕(공백 1406분)로 나온다 — 색인 구간 그대로이며 가짜 데이터가 아니다. '? 시각 신뢰 낮음' · '스케줄 외' 구분 없음.
- 전체 검사 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 771`
  (screens_health 11건 포함).

## 남은 일
- 서버 필요 항목(DECISIONS 6 · 7)이 생기면 해당 구역의 ServerPending 을 내용으로 바꾼다.
- video/ 에 p95 · 분포 · 통계 초기화가 생기면 S7-06 을 채운다(DECISIONS 3).
- tests/app 메뉴 단언이 풀리면 "창 › 시스템 상태"(DECISIONS 1), 타일 메뉴가 생기면 그 메뉴로 옮기기(DECISIONS 2).
