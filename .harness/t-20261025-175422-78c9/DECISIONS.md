# 결정 기록 — c4 S5 내보내기 · 반출 요청 · S23 녹화 다운로드

## 1. S5 · S23 을 어디에 붙이나(작업 공간 · 도크 · 별도 창)
- options: (a) 재생 작업 공간 하단 패널 · (b) `host->addToolWindow`(별도 창 + "창" 메뉴) · (c) `window->addToolWindow`(별도 창만) + "파일" 메뉴 항목
- chosen: (c) 별도 창 두 개(`export` · `download`) + "파일" 메뉴에 동작 3개
- why: 설계 S23 진입이 "파일 › 녹화 다운로드"이고 서버 작업은 창을 닫아도 계속되므로 별도 창이 맞다. `host->addToolWindow` 는 "창" 하위 메뉴를 만들어 `tests/app` 의 `ScreensInstalledAfterLoginBuildMenu`(하위 메뉴 2개 단언)를 깬다 — 그 시험은 "파일" · "도구"를 직접 더하므로 "파일" 메뉴는 개수를 늘리지 않는다(S18 health 카드와 같은 판단). pattern: follow-recommended · reuse
- effect: 의도 `export.open` · `download.open` · `export.requests` 와 "파일" 메뉴(내보내기… · 녹화 다운로드… Ctrl+Shift+X · 반출 요청…)로 연다. 메뉴 단언이 풀리면 `host->addToolWindow` 로 바꿔 "창" 메뉴에도 넣을 수 있다(`screens/export/install.cpp`).

## 2. 기본 동작 playback.export(X) 연결 방법
- options: (a) 이 모듈에서 `playback.export` QAction 에 또 연결 · (b) 재생 모듈이 이미 하는 연결(X → `PlaybackPage::exportSelection` → 의도 `export.open`)을 그대로 쓰고 이 모듈은 의도를 받는다
- chosen: (b)
- why: X 는 재생 작업 공간의 선택 구간 · 카메라를 알아야 한다. 이미 `screens/playback/install.cpp` 가 X 를 `export.open {cameras, start_us, end_us}` 로 넘기므로 여기서 또 붙이면 창이 두 번 열린다. 동작 id · 키는 바꾸지 않았다(시험 `ExportInstall` 이 확인). pattern: reuse
- effect: X → S5 가 열린다. 재생 화면 밖에서 열고 싶으면 "파일 › 내보내기…"(동작 `export.open`).

## 3. 의도 인자 이름(from_us/to_us vs start_us/end_us)
- options: (a) 계약대로 from_us/to_us 만 · (b) 둘 다 읽기
- chosen: (b) — from_us 가 있으면 먼저, 없으면 start_us(끝도 같음). `camera`(하나) · `request`(S21 열람 요구 번호)도 읽는다
- why: 이미 합쳐진 S4 · S6 · S21 이 start_us/end_us 로 보낸다. 그 파일들은 이 카드 범위 밖이라 받는 쪽에서 맞춘다. pattern: broad
- effect: `exporting::openArgsFromVariant`(export_logic.cpp) 한 곳. 호출 쪽이 계약 이름으로 바뀌면 별칭만 지우면 된다.

## 4. 서버에 exports API 가 없음(서버 코드는 이 카드 경로 밖)
- options: (a) 서버에 routes_exports 를 구현 · (b) 클라이언트를 PRD R16 계약대로 만들고, 서버 판정은 실제 호출 결과(404 → 서버 준비 중)로
- chosen: (b)
- why: `apps/nvr-server/**` 는 이 카드가 고칠 수 없다(`registerExportRoutes` 는 빈 함수). 공통 규칙 "가짜 데이터로 채우지 않는다" 에 따라 화면은 `GET /api/v1/exports` 결과로 상태를 정한다. 단위 시험은 계약을 흉내 내는 가짜 서버(tests/screens_export/fake_exports.h, listen(0))로 생성 · 진행 · 실패 · 받기 · 결재를 모두 돌린다.
- effect: E2E `s5-export.json` · `s23-download.json` 은 지금 실서버에서 `server_pending` 을 확인하고 캔버스와 비교만 한다 — "실서버 녹화 구간 내보내기와 다운로드" 단계는 서버가 exports 를 갖춘 뒤에 더한다. **고칠 곳(다른 카드 · 서버)**: `apps/nvr-server/src/api/routes_exports.cpp` 에 R16 표의 경로(estimate · 생성 · 상태 · 목록 · files/{n} Range · 취소 · approve/reject/close). 그다음 두 시나리오의 `screenState` 기대값을 `ready` 로 바꾸고 카메라 고르기 · 시작 · `✓ 검증 완료(SHA-256)` 대기 단계를 더한다.

## 5. "권한이 모자라면 반출 요청(승인 흐름)" 판정
- options: (a) 고른 카메라 중 EXPORT(effective_perms 비트 4)가 없는 것이 있으면 [반출 요청] · (b) MP4 면 늘 결재(와이어프레임 데모 값) · (c) 서버 정책만 따름
- chosen: (a) — 본문은 같고(`POST /exports`), 결재 여부는 서버가 `awaiting_approval` 로 정한다. 클라이언트는 단추 글자 · 요약의 결재 줄 · 단계(요청 → 결재 → 만들기 → 받기 · 종결)를 바꾼다. 작업이 `awaiting_approval` 을 지나면 결재 단계로 본다.
- why: 목표 문장이 "권한이 모자라면" 이고, 계약에 결재 요청 전용 필드가 없다. pattern: follow-recommended
- effect: `ExportPage::needsApproval`. S23 은 트리가 EXPORT 없는 카메라를 ⊘ 비활성으로 막으므로(설계 S23-01) 결재는 서버 정책이 요구할 때 대기열의 ◔ 결재 대기로만 보인다.

## 6. 승인 · 반려 · 종결의 2차 확인 방식
- options: (a) 짧은 확인 대화 · (b) 공용 `ui::kit::DangerConfirm`(영향 범위 + 사유 + 대상 이름 입력)
- chosen: (b) — 대상 이름 = 요청 번호(작업 id), 사유는 approve/reject 의 `reason`, close 의 `note` 로 싣는다(close 의 method 는 "download", delivered_us = 지금)
- why: 목표 "승인 · 반려에는 사유와 2차 확인" + 공용 부품 재사용. pattern: reuse
- effect: `RequestsPanel::askApprove/askReject/askClose`. 종결은 요청자 본인도 할 수 있게 권한(export.approve)만 본다 — 결재(승인 · 반려)만 본인 금지.

## 7. 받은 파일의 자리
- options: (a) 작업마다 사용자에게 묻기 · (b) S5 는 기본 폴더(내려받기/NVRExport) 아래 `<날짜>_<카메라>_<시작>-<끝>` 하위 폴더, S23 은 화면의 저장 위치(찾아보기)
- chosen: (b)
- why: 설계 S5-06 의 저장 위치 표기(`D:\Export\20261023_정문_1403-1408`)와 S23-07 의 저장 위치 칸. pattern: follow-recommended
- effect: `ExportPage::Deps::folder` · `DownloadPage` 의 S23-07-folder. 받는 중은 `<이름>.part`, SHA-256 이 맞으면 이름을 바꾸고, 틀리면 지우고 실패로 둔다.
