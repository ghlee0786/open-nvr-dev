# PLAN — c12 S6 이벤트 검색 · S21 북마크 · 증거 보존 · 열람 요구

## 목표
EventSearch.dc.html · Evidence.dc.html · 설계 문서 S6 · S21 대로 이벤트 작업 공간(`setWorkspacePage(Events)`)을 만든다.
S6: 필터(기간 · 매일 시각대 · 요일 · 카메라 · 유형 · 심각도 · 확인 상태) · 결과 표(DataTable, 무한 스크롤) · 상세 · 조치,
다중 선택 → download.open / export.open, 항목 → playback.open. S21(옆 탭): 북마크 목록 · 증거 잠금 · 잠금 해제(DangerConfirm) · 열람 요구 접수.
의도 events.search · bookmark.list. 서버에 없는 것은 ServerPending.

## 진행
- [x] `event_search_logic` — 기간 빠른 선택 · `GET /events` 경로 · 응답 해석 · 요일 거름 · 선택 구간 · 북마크 해석 · 거름 · 상태 글
- [x] `event_search_page`(S6) — S6-01 저장한 필터(서버 준비 중) · S6-02~06 필터 · S6-07 분포(서버 준비 중) · S6-08 결과 머리(건수 · 소요 · 취소 · 다운로드 · 내보내기 · 썸네일/CSV 꺼짐) · S6-09 표 · S6-10 상세(스냅샷 서버 준비 중) · S6-11 조치(재생 · 확인 · 조치 메모 · 내보내기 · 북마크)
- [x] `evidence_page`(S21) — 머리 · 거름 칩 · 검색 · 표 · 상세 · 열람 요구 상자 · 증거 잠금 · 기한 연장 · 잠금 해제(DangerConfirm + 비밀번호) · 열람 요구 접수 폼
- [x] `events_workspace` — 탭(S6-tab · S21-tab) + 스택, 카메라 이름 공유, S21 탭에 올 때 다시 받기
- [x] `install.cpp` — 작업 공간 · events.search · bookmark.list · 알림 · 의도 전달 · 작업 공간 진입 시 카메라 다시 받기
- [x] 시험 `tests/screens_event_search`(logic 7 · page 12 · install 1)
- [x] E2E 시나리오 `s6-event-search.json` · `s21-evidence.json`
- [x] E2E 실행 · 비교 이미지(아래 검증 참고)

## 코드 위치
- `apps/nvr-client/src/screens/event_search/` — logic · page(S6) · evidence_page(S21) · events_workspace · install
- `apps/nvr-client/tests/screens_event_search/` — event_search_logic_test · event_search_page_test
- `apps/nvr-client/e2e/scenarios/s6-*.json` · `s21-*.json`

## 결정 · 발견
DECISIONS.md 참고(탭 배치 · 서버 없는 요소 · 요일 거름 · 표 보기 · 카메라 목록 · 심각도 칸 · 필터 초기화 자리 · 알람 확인 · 비밀번호 칸 · S21 서버 계약 · 메뉴 보류).
- 서버 `GET /api/v1/events` 는 from · to · limit · tz_offset_min · cameras · types · severity(최소) · acked · tod_from · tod_to · cursor 를 받고 `{"events","next_cursor"}` 를 준다(`apps/nvr-server/src/playback/routes.cpp`). dow · facets · 전체 건수는 없다.
- 서버가 지금 만드는 이벤트 유형은 `camera.clock_skew` 정도라 데모 서버의 검색 결과는 대개 0건(빈 상태)이다.
- `GET /api/v1/bookmarks` · 알람 · 열람 요구 엔드포인트는 서버에 없다 → S21 은 실서버에서 '서버 준비 중'.

## 검증(이 세션)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → `cmake --build build/check --config Release --target nvr_client_screens_event_search_test` — 오류 · 경고 없음.
- `build/check/bin/Release/nvr_client_screens_event_search_test.exe`(offscreen) — 20/20 통과, `--gtest_repeat=3` 도 통과.
- E2E(헤디드, 실서버 + 더미 카메라): 빌드 `cmake --preset e2e` · `cmake --build --preset e2e`(NVR_DEPS=D:\workspace_cpp\nvr-deps),
  `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s6-e*.json" -ApiPort 27580 -MediaPort 27581 -DriverPort 27590` → s6-event-search 26/26,
  같은 포트로 `s21-*.json` → s21-evidence 17/17. (처음 글롭을 `s[26]*` 로 잘못 줘 c9 의 s2-grid-merge 가 함께 돌았고 #30 에서 실패했다 — 이 카드와 무관.)
- 비교 이미지 `data/e2e/compare/s6-event-search-S6.png` · `s21-evidence-S21.png` 를 열어 봤다.
  - 첫 실행에서 고친 것: 기간 칩 · 날짜 칸이 좁은 패널에서 잘림 → 칩 두 줄 · 시작/끝 두 줄 · 패널 290, '매일 이 시각대만' 이 ? 에 밀려 잘림 → 왼쪽 정렬,
    탭 단추 · 저장한 필터 글이 가운데로 퍼짐 → 끝에 stretch, 서버가 실제로 내는 `camera.online` · `camera.offline` 이 id 그대로 → 이름 표(연결 복구 · 연결 끊김 · 카메라 인증 실패).
  - 남은 차이(캔버스 ↔ 클라이언트): 위에 탭 줄(이벤트 검색 | 북마크 · 증거 보존)이 한 줄 더 있음, 저장한 필터 칩 · 시각대별 분포 막대 · 스냅샷이 '서버 준비 중',
    결과가 썸네일 카드 대신 표, 카메라가 지역 트리 대신 평면 체크 목록, 유형 옆 건수 없음, '권한 밖 n대 제외' 칩 없음, 심각도 콤보가 더 있음.
    S21 은 실서버에 북마크 API 가 없어 목록 · 상세 자리 전체가 '서버 준비 중'(머리의 '잠금 0건' · 꺼진 [열람 요구 접수]만 보임), 캔버스의 '기한 지남' 칩은 없음.
  - 데모 서버의 실제 이벤트(연결 복구 · 끊김 22건)가 표 · 상세에 그대로 보인다(가짜 데이터 없음).
- 전체 검사 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 760`.

## 남은 일
- 서버 필요 항목(DECISIONS 10): 북마크 · 잠금 · 해제 · 열람 요구 · 알람 처리 · facets · 스냅샷 · 전체 건수 · CSV. 서버가 생기면 S21 은 손대지 않아도 목록이 채워지고, S6 의 분포 · 스냅샷은 그 구역의 ServerPending 을 내용으로 바꿔야 한다.
- tests/app 의 하위 메뉴 수 단언이 풀리면 "이벤트" 메뉴 항목 넣기(DECISIONS 11).
- 공용 카메라 트리 · DangerConfirm 비밀번호 옵션이 생기면 S6-04 · S21-04 를 그것으로 바꾸기.
