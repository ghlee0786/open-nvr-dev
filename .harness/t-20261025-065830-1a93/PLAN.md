# PLAN — c15 S10 카메라 설정 · 녹화 · 세그먼트 / S22 프라이버시 마스킹 · PTZ 제한

## 목표
CameraSettings.dc.html · Privacy.dc.html · 설계 문서 S10 · S22 대로 설정 페이지 두 개를 만든다.
- 페이지 `camera`(objectName `S10`): 카메라 목록 + 상세(이름 · 주소 · 스트림 프로파일 · 녹화 모드/스케줄 · 세그먼트 · 보존 …), 저장 실패 띠, 녹화 끄기 = DangerConfirm.
- 페이지 `privacy`(objectName `S22`): 영상 위 마스크 편집(사각형 · 다각형, 테두리 pu) · 적용 범위 · PTZ 허용 범위. 서버에 없는 것은 ServerPending.
- 시험 `tests/screens_camera_settings/`, 시나리오 `e2e/scenarios/s10-*.json` · `s22-*.json`, 비교 이미지 S10 · S22.

## 진행
- [x] `camera_settings_logic` — 스케줄 7×24 ↔ JSON · 프로파일 표기 · 세그먼트 미리 계산 · 사용량 · 바뀐 항목 · 저장 본문 · 마스크 · PTZ 제한 JSON
- [x] `schedule_grid` — 붓으로 칠하는 7×24 칸(연속 채움 · 이벤트 빗금 · 안 함 점선)
- [x] `mask_canvas` — 선택 · 사각형(끌기 / 누르기 = 기본 크기) · 다각형(첫 점 · 두 번 누름 · Enter 로 닫기, Esc 버림) · Del
- [x] `settings_widgets` — 저장 상태 칩 · 카드 머리 · 페이지 QSS (카드 · 색조는 health_widgets 재사용)
- [x] `camera_settings_page`(S10) — 머리줄 · 실패 띠 · 목록(검색, 바뀐 것이 있으면 잠김) · 머리 카드(REC 상태 · 스트림 진단 · PTZ · 마스킹 · 장치 교체) · 채널/사다리/전송 · 세그먼트(+그룹에 적용) · 녹화 모드/스케줄 · 버퍼 · 보존 · 녹음 잠금 · 암호 · 이중 녹화 · 이벤트 저장 · 사용량 · 일반 · 보안
- [x] `privacy_page`(S22) — 머리줄(카메라 고르기) · 서버 준비 중 띠 · 실패 띠 · 영상 판(라이브 + 마스크) · 적용 범위(원본에 입히기 = DangerConfirm) · 마스크 목록 · 마스크 해제(ServerPending) · PTZ 제한(프리셋은 조사 결과) · 녹음 잠금
- [x] `install.cpp` — 설정 페이지 camera · privacy 등록, [PTZ · 마스킹] → privacy 페이지를 그 카메라로
- [x] 시험 18건 · E2E 2개 · 비교 이미지 · 전체 검사

## 코드 위치
- `apps/nvr-client/src/screens/camera_settings/` — camera_settings_logic · schedule_grid · mask_canvas · settings_widgets · camera_settings_page · privacy_page · install
- `apps/nvr-client/tests/screens_camera_settings/` — camera_settings_logic_test(6) · camera_settings_page_test(12)
- `apps/nvr-client/e2e/scenarios/s10-camera-settings.json` · `s22-privacy.json`

## 발견
- 서버 카메라 JSON(`GET/PUT /api/v1/cameras/{id}`)의 고칠 수 있는 필드: name · host · http_port · username · password(입력 전용) · record_profile · live_profile · rtsp_transport(tcp|udp) ·
  recording{mode, schedule, segment_seconds 1~60, pre_event_s, post_event_s, retention_days, record_audio, cipher_suite ARIA256-GCM|LEA256-GCM, dual_record, event_storage}.
  PUT 은 본문 최상위 키로 덮고(merged) **모르는 키는 조용히 버린 채 200** 을 준다 → S22 저장 판정은 응답 필드 유무로(DECISIONS 5).
- 없는 것: allow_basic_auth · audio_policy · privacy_masks · ptz_limits · /replace · event_targets · UNMASK 권한.
- 프리셋 목록은 `capabilities.ptz.presets[{token,name}]`(기능 조사), PTZ 여부는 `capabilities.ptz.supported`.
- `QTest::keyClicks` 는 글자를 Latin-1 로 보내 한글이 깨지고 → JSON dump 예외로 시험 프로그램이 죽는다(0xC0000409). 시험에서 한글은 setText 로 넣는다.
- e2e.ps1 은 `-Keep` 로 남긴 서버가 있으면 다음 실행이 실패한다 — `-Stop` 뒤에 다시 돌린다.

## 결정
DECISIONS.md 1–10.

## 검증(이 세션)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → `cmake --build build/check --config Release --target nvr_client_screens_camera_settings_test` — 오류 · 경고 없음.
- `build/check/bin/Release/nvr_client_screens_camera_settings_test.exe`(offscreen, PATH 에 Qt · ffmpeg bin) — 18/18 통과, `--gtest_repeat=3` 도 통과.
  처음엔 3건이 죽었다 — 위 keyClicks 한글 문제(시험 입력만 고침).
- E2E(헤디드, 실서버 + 더미 카메라): `cmake --preset e2e` · `cmake --build --preset e2e`(NVR_DEPS),
  `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s10-*.json" -ApiPort 27780 -MediaPort 27781 -DriverPort 27790` → s10-camera-settings 39/39 통과,
  `-Stop` 뒤 같은 포트로 `s22-*.json` → s22-privacy 31/31 통과. S10 시나리오는 세그먼트 +1 저장 뒤 −1 저장으로 데모 값을 되돌린다.
- 비교 이미지 `data/e2e/compare/s10-camera-settings-S10.png` · `s22-privacy-S22.png` 를 열어 봤다.
  - S10 차이: 설정 작업 공간의 왼쪽 목록 + 카메라 목록이 캔버스의 페이지 안 메뉴 자리에 있음(DECISIONS 1). 데모 카메라라 값이 다름(Back Office · h264 1920×1080 · GOP 45),
    스케줄 모드가 아니라 칸이 모두 연속 · 흐림, 그룹이 없어 '그룹 없음' · [그룹에 적용…] 꺼짐. 빠른 시작 · 큰 타일 전환 스위치 없음, 멀티캐스트 꺼짐(서버 준비 중).
    세그먼트 −/+ 단추 글자가 작게 보임. 장치 교체 버튼에 아이콘 없음.
  - S22 차이: 해상도 변경 띠(S22-06) 대신 '▲ 서버 준비 중' 띠, 마스크 해제는 서버 준비 중 카드, 데모 카메라는 PTZ 가 없어 PTZ 제한이 빈 상태
    (PTZ 카메라의 칸 · 프리셋은 화면 시험으로 확인), 지우기는 아이콘 대신 글자. 캡처 순간 라이브 영상 판이 검게 찍힘(영상 위젯은 보였으나 첫 화면 전으로 보임).
    마스크 1개(누르기 = 기본 크기)만 그림 — 다각형은 드라이버의 drag 가 위젯 사이만 지원해 화면 시험에서만 본다.
- 전체 검사 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 806`(screens_camera_settings 18건 포함, 비활성 4건은 원래부터).

## 남은 일
- 서버 필요(DECISIONS 2 · 4 · 5 · 6 · 7)가 생기면 해당 칸의 서버 준비 중을 풀고 저장에 붙인다.
- 세그먼트 −/+ 를 아이콘 버튼으로, 지우기 · 장치 교체 아이콘(res/icons 는 이 카드 경로 밖 — DECISIONS 8).
