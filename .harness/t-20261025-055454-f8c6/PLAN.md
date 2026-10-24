# PLAN — c14 S8 카메라 검색(Discovery) · S9 기능 조사 · 채널 선택

## 목표
Discovery.dc.html · Probe.dc.html · 설계 문서 S8 · S9 대로 camera.add 의도 · Ctrl+Shift+D(· 카메라 › 카메라 추가)가 여는 마법사(objectName S8 → S9)와
설정 페이지 discovery(addSettingsPage)를 만든다. 검색(자동 · IP 범위 · 직접 입력) → 결과 표 → 공통 계정 → 기능 조사(단계 · 프로파일 · 코덱 · 기능)
→ 채널(녹화 · 라이브 프로파일) 선택 → 등록 → settings.open {page:"region_group"}. 서버에 없는 것은 서버 준비 중.
시험 tests/screens_discovery/, 시나리오 e2e/scenarios/s8-*.json · s9-*.json, 비교 이미지 S8 · S9.

## 진행
- [x] `discovery_logic` — 검색 결과 해석(XAddr · Scopes) · 등록 여부(EPR · host:port) · 비고 · 합치기 · IP 범위 · 조사 단계 · 인증 실패 판정 · 프로파일 · GOP/시각 권고 · 기능 요약 · 등록 본문
- [x] `discovery_wizard` — 머리(카메라 추가 · 요약 · 닫기) · 단계 줄(S8-01) · S8(방식 · 검색 위치 · 결과 표 · 공통 계정) · S9(단계 표 · 인증 실패 · 프로파일 사다리 · 권고 · 기능 요약 · 원본 JSON · 이전/다음)
- [x] `install.cpp` — 설정 페이지 discovery · camera.add 의도 · 동작 camera.add(Ctrl+Shift+D, 전역) · 알림 · 의도 전달 · 닫기
- [x] 시험 `tests/screens_discovery`(logic 8 · wizard 8 · install 1 = 17)
- [x] E2E 시나리오 `s8-discovery.json` · `s9-probe.json`
- [x] E2E 실행 · 비교 이미지 확인(아래 검증)
- [x] 전체 검사 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 777`

## 코드 위치
- `apps/nvr-client/src/screens/discovery/` — discovery_logic(순수) · discovery_wizard(위젯) · install
- `apps/nvr-client/tests/screens_discovery/` — discovery_logic_test · discovery_wizard_test(가짜 REST `support/fake_http_server`)
- `apps/nvr-client/e2e/scenarios/s8-discovery.json` · `s9-probe.json`

## 서버 계약(읽은 곳)
- `apps/nvr-server/src/onvif/onvif_manager.cpp` — `POST /api/v1/discovery/scan {timeout_ms}` → 202 `{scan_id}`, `GET /api/v1/discovery/{scan_id}` → `{state: running|done, devices:[{endpoint_ref, ip, xaddrs, scopes, name, hardware, location, profiles, camera_id}]}`(camera_id 는 EPR 또는 host==ip 로 서버가 붙임),
  `POST /api/v1/discovery/probe {host, port | onvif_url, username, password}` → 조사 결과(카메라 열 이름 그대로 + steps[10]{status ok|failed|skipped|pending, error}). 동기 — 진행 · ms 없음.
- `apps/nvr-server/src/api/core_routes.cpp` — `POST /api/v1/cameras`(name · host 필수, 조사 결과를 그대로 실어 등록), 권한 camera.manage.
- 인증 실패: 장치 단계 error 가 "HTTP 401 …" 또는 NotAuthorized fault(`onvif/soap.cpp`).
- 더미 카메라: `tools/onvif-sim/cameras.json`(cam01 = 18081, admin / Cam01!pass). 데모 · e2e 서버는 10대를 모두 등록해 둔다(`.dev/run-demo.ps1`).

## 결정 · 발견
DECISIONS.md 참고(설정 페이지에 둠 · 메뉴 보류 · 채널 = 녹화/라이브 프로파일 · 등록된 줄 · 서버 없는 요소 · IP 범위 · 배치만 · 닫기).

## 검증(이 세션)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → `cmake --build build/check --config Release`(처음 전체, 이후 `--target nvr_client_screens_discovery_test`) — 오류 · 새 경고 없음.
- `build/check/bin/Release/nvr_client_screens_discovery_test.exe`(QT_QPA_PLATFORM=offscreen, PATH 에 nvr-deps 의 Qt · ffmpeg bin) — 17/17 통과, `--gtest_repeat=5` 도 통과.
- E2E(헤디드, 실서버 + 더미 카메라 10대): `cmake --preset e2e` · `cmake --build --preset e2e`(NVR_DEPS=D:\workspace_cpp\nvr-deps),
  `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s[89]-*.json" -ApiPort 27580 -MediaPort 27581 -DriverPort 27590` → s8-discovery 28/28 · s9-probe 36/36.
  - 첫 실행에서 찾아 고친 것: ① 결과 표 갱신 때 모델 신호를 QSignalBlocker 로 막아 뷰에 줄이 안 보였다(오프스크린 시험은 모델만 봐서 못 잡음) → 막지 않음.
    ② `localhost` 직접 입력은 서버 조사가 닿지 않아 '응답 없음' → 시나리오를 `127.0.0.2` 로. ③ 직접 조사한 줄이 자동 검색 줄과 합쳐질 때 camera_id 를 잃어 등록된 카메라가 '신규' 로 보일 수 있었다 → 합칠 때 이어받고 다시 판정(시험 추가).
    ④ 1540px 창에서 단계 표 · 프로파일 표가 가로로 굴러 '상태' · '3단계' 칸이 가려짐 → 칸 폭을 줄이고 단계 머리를 두 줄로.
  - 한 번은 다른 작업이 띄운 onvif-sim 을 함께 쓰는 동안 느려져 s9 가 로그인 단계에서 드라이버 시간 초과로 실패했다 — 다시 돌려 통과(코드 문제 아님).
  - 비교 이미지 `data/e2e/compare/s8-discovery-S8.png` · `s9-probe-S9.png` 를 열어 봤다. 남은 차이(캔버스 ↔ 클라이언트):
    S8 — 이 PC 에서는 멀티캐스트가 닿지 않아 자동 검색 응답 0 → 빈 상태('응답한 카메라가 없습니다' + [IP 범위로 검색]); 캔버스는 9줄 결과. 왼쪽에 설정 목록이 함께 보임(DECISIONS 1).
    상태 미리보기 칩 없음(캔버스 전용), 검색 위치 콤보는 '서버' 하나로 꺼짐(서버 준비 중), Basic 허용은 스위치 대신 꺼진 체크(서버 준비 중), 표 머리의 전체 선택이 오른쪽 위 체크로.
    S9 — 실서버 조사로 10단계 ✓ · 프로파일 3개(Profile_main · sub · third) · 자동 녹화/라이브 · 기능 요약 · 원본 JSON 이 실제 값으로 보인다. 단계 칸 아래 ms 없음(서버가 안 줌),
    프로파일 고르기가 라디오 대신 체크 표시 칸, 3단계 칸 · 카드는 서버 준비 중, 권고는 더미 카메라 GOP 2초 · 시각 오차 0 이라 '권고 없음'(캔버스는 GOP · NTP 카드), 인증 실패 띠는 실패가 없어 숨김.

## 남은 일
- 서버 필요(DECISIONS 3 · 5 · 6): NIC 목록 · Basic 허용 필드 · 3단계 프로파일 필드 · 인코더/NTP 적용 · 조사 진행 · 잠김 응답 · video source 별 프로파일 · 범위 검색.
- tests/app 의 하위 메뉴 수 단언이 풀리면 "카메라" 메뉴에 camera.add(DECISIONS 2).
- 마법사 3 · 4 · 5단계(지역 · 그룹 · 녹화 설정 · 완료)는 region_group 등 다른 카드.
