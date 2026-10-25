# PLAN — c4 S5 내보내기 · 반출 요청 · S23 녹화 다운로드

## 목표
설계 문서 S5 · S23(PRD R16) · 와이어프레임 Export.dc.html · Download.dc.html 대로 `apps/nvr-client/src/screens/export` 에 만든다.
- S5(objectName `S5`): 카메라 · 구간 · 형식(원본 `nvb_player` / MP4) · 워터마크 · 가림 · 비밀번호 · 사유(필수) · 용량 · 시간 미리보기,
  권한 부족 → 반출 요청(결재), 진행 · 취소 · 실패 · 다시 시도 · 결과 SHA-256, 반출 요청 목록(승인 · 반려 · 종결 = 사유 + 2차 확인).
- S23(objectName `S23`): 녹화 구간을 골라 다운로드하는 대기열(진행률 · 일시정지/재개/취소 · 저장 위치 · 실패 다시 시도).
- 의도 `export.open` · `download.open` · `export.requests` 등록, 기본 동작 X(playback.export)와 이어짐, 메뉴 "파일".
- 시험 `tests/screens_export`(가짜 서버 listen(0) · 조건 대기), E2E `s5-*.json` · `s23-*.json`.

## 진행
- [x] 설계 · PRD R16 · 와이어프레임 읽기, 서버 확인 — `apps/nvr-server/src/api/routes_exports.cpp` 의 `registerExportRoutes` 는 빈 함수(서버에 exports 없음)
- [x] `export_logic.*` — 의도 인자(별칭) · 미리보기 · 작업 본문 · 검증 · 재인코딩 판정 · 작업 상태 · 단계 · 거름 · 기한 · 표기 · 카메라 권한
- [x] `export_queue.*` — ExportTask(POST → GET 폴링 → files/{n} 받기 · .part · Range/If-Range 이어받기 · SHA-256 확인 · 일시정지 · 취소 DELETE · 다시 시도 · 노드 전환 확인) · ExportQueue(공유, 동시 작업 수, 전환 알림)
- [x] `export_widgets.*` — LaneView · 범례 · EstimateView(디바운스 미리보기) · DualProgress(2겹 막대) · TaskRow · 시각 입력 · 형식 단추
- [x] `requests_panel.*` — S5-08 거름 · 카드 · 승인/반려/종결(DangerConfirm) · 본인 요청 · 권한 없음 비활성
- [x] `export_page.*` — S5(탭 · 구간 · 카메라 · 형식 · S5-04 · S5-05 · 요약 · 단계 · 작업 행 · 최근 작업)
- [x] `download_page.*` — S23(카메라 트리 · 빠른 선택 · 미리보기 · 형식 · 나누기 · 옵션 · 사유 · 저장 위치 · 대기열 · 전환 배너)
- [x] `install.cpp` — 별도 창 2개 · 의도 3개 · 동작 3개(Ctrl+Shift+X) · "파일" 메뉴 · 장애 조치 신호 → 대기열
- [x] 시험 4개 파일(logic · queue · page · download) + 가짜 서버 `fake_exports.h`
- [x] E2E 시나리오 `s5-export.json` · `s23-download.json`
- [x] 빌드 · 시험 통과 확인(아래 "검증")
- [x] 전체 검사 `scripts/check.ps1` — 1009건 모두 통과, 종료 코드 0

## 코드 위치(새로 온 사람용)
- `apps/nvr-client/src/screens/export/` — 이 카드의 전부. 다른 화면 · 공용 파일은 고치지 않았다.
- 화면끼리는 의도로만: S4(X · 구간 메뉴) · S6 · S21 이 `export.open`/`download.open` 을 `start_us/end_us` 로 부른다 → `openArgsFromVariant` 가 받는다.
- 대기열은 주 창이 소유(`install.cpp`) — S5 · S23 창을 닫아도 서버 작업 · 받기는 계속된다.
- 시험: `apps/nvr-client/tests/screens_export/` → 실행 파일 `nvr_client_screens_export_test`.

## 결정
`DECISIONS.md` 참고(1 별도 창 + 파일 메뉴, 2 X 연결은 재생 모듈 그대로, 3 의도 인자 별칭, 4 서버 exports 없음 → 서버 준비 중 · E2E 는 판정 · 비교만, 5 결재 판정, 6 DangerConfirm, 7 저장 위치).

## 발견
- 서버에 exports 경로가 없다(빈 `registerExportRoutes`) — 실서버 E2E 로 실제 내보내기 · 다운로드는 아직 못 한다(DECISIONS 4).
- `tests/app` 의 하위 메뉴 2개 단언은 "파일" · "도구" 를 시험이 직접 더하므로 "파일" 메뉴 항목은 안전하다.
- 기존 호출(S4 · S6 · S21)은 계약의 `from_us/to_us` 대신 `start_us/end_us` 를 쓴다.

## 검증
- 변경 전 기준선 `scripts/check.ps1` → 977건 모두 통과, 종료 코드 0.
- `cmake --build build/check --config Release --target nvr_client_screens_export_test nvr_client_app_test` → 오류 · 경고 없음.
- `nvr_client_screens_export_test.exe`(offscreen) → 32건 통과(logic 9 · queue 9 · S5 화면 8 + 설치 1 · S23 화면 5). `nvr_client_app_test.exe` 3건 통과(하위 메뉴 2개 단언 포함).
- 첫 전체 검사(변경 후): 1009 중 1 실패 — `DownloadPageTest.QueueDownloadsPausesFailsAndRetries`(부하에서 흔들림).
  원인: 실패 전에 보낸 상태 조회 응답이 [다시 시도] 뒤에 도착해 옛 sha256 으로 받아 다시 실패. 고침: `ExportTask::fail` 에서 세대(gen_)를 올려 그 응답을 버린다.
  같은 계열: 노드 전환 시험은 abort 한 응답의 finished 가 늦게 와 새 요청을 막았다 → `dropReply()`(신호를 떼고 abort · deleteLater · .part 닫기).
  가짜 서버는 한 연결의 응답을 차례로 내므로 늦춘 첫 응답(10초)이 끝난 뒤 이어받기가 돈다 — 상한 30초 안.
- 고친 뒤 부하 시험: 시험 실행 파일 6개를 동시에 3바퀴 → 18/18 모두 32건 통과.
- 최종 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 100% tests passed, 0 tests failed out of 1009, 종료 코드 0.
- hex 색 grep(`src/screens/export`) → 없음.
- E2E(`scripts/e2e.ps1`)는 돌리지 않았다 — e2e 프리셋 전체 빌드 + 실제 창 · 마우스가 필요하고, 실서버에 exports 가 없어 지금 시나리오는 서버 준비 중 판정 · 캔버스 비교만 한다(DECISIONS 4). 드라이버 명령 형식은 기존 s18 · s21 시나리오와 같게 썼다.

## 시험 실행 규칙(사용자 추가 지시)
- 시험 exe 를 ctest 없이 맨몸으로 실행하지 않는다(Qt · FFmpeg DLL 이 없으면 '시스템 오류' 창이 떠 프로세스가 멈춘다).
  하나만 돌릴 때: `ctest --test-dir build/check -C Release -R "ExportPageTest|ExportQueueTest|DownloadPageTest|ExportLogic|ExportInstall"`.
  직접 실행이 꼭 필요하면 PATH 앞에 `nvr-depsfmpegin` · `nvr-deps\Qt.8.3\msvc2022_64in` 을 넣고 `QT_QPA_PLATFORM=offscreen`(check.ps1 과 같은 방식).
- 이 작업에서 직접 실행한 `nvr_client_screens_export_test.exe` · `nvr_client_app_test.exe` 는 모두 위 방식(PATH 에 nvr-deps 의 ffmpegin · Qt 6.x msvc2022_64in, offscreen)으로 돌렸고 정상 종료했다 — 오류 창을 띄운 실행은 없다. 이후로는 ctest -R 을 쓴다.
- 확인: `ctest --test-dir build/check -C Release -R "ExportPageTest|ExportQueueTest|DownloadPageTest|ExportLogic|ExportInstall"`(PATH 에 nvr-deps · offscreen) → 32건 모두 통과(27.4초).

## 남은 일
- 서버 R16 exports 구현 뒤 E2E 두 시나리오의 기대값을 `ready` 로 바꾸고 실제 내보내기 · 받기 단계를 더한다(DECISIONS 4).
