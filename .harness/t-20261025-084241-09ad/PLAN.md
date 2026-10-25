# PLAN — c17 S12 사용자 · 역할/권한 프로파일

## 목표
`docs/designs/wireframes/Roles.dc.html` 과 설계 문서 S12(요소 S12-01~07)대로 설정 페이지 "roles"(objectName `S12`)를 만든다.
사용자 목록(잠금 해제 포함) · 권한 프로파일 · 전역 권한 · 카메라 권한 맵(지역 트리 · 그룹 · 카메라 × 10권한) · 정책(잠금 방식 S12-05 포함) ·
실효 권한 미리보기 · 저장 확인(권한 축소 = DangerConfirm). 서버에 없는 것은 서버 준비 중. 시험 `tests/screens_roles/`, 시나리오 `e2e/scenarios/s12-*.json`, 비교 이미지 S12.

## 진행
- [x] 서버 계약 확인(아래 "발견")
- [x] `src/screens/roles/roles_logic.{h,cpp}` — 순수 계산(JSON ↔ 편집본, 행 만들기, 칸 상태 · 순환, 실효 권한, 변경 목록 · 축소 판정)
- [x] `src/screens/roles/roles_page.{h,cpp}` — 화면
- [x] `src/screens/roles/install.cpp` — 설정 페이지 "roles"(제목 "사용자 · 권한", 묶음 "보안"), notice → MainWindow::showNotice
- [x] `tests/screens_roles/roles_logic_test.cpp`(8) · `roles_page_test.cpp`(15) — 23/23 통과
- [x] `e2e/scenarios/s12-roles.json`
- [x] E2E 실행 · 비교 이미지 확인(아래 검증에 결과)
- [x] 전체 검사 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 830`(screens_roles 23건 포함, 비활성 4건은 원래부터)

## 코드 위치 · 구조(새로 오는 사람용)
- 화면 객체 이름: 머리줄 `S12-head` · 상태 칩 `S12-status`(property saveState = saved|dirty|saving|failed|readonly) · 알림 칩 `S12-notice` · `S12-revert` · `S12-save` ·
  저장 실패 띠 `S12-failed`(`S12-failed-text` · `S12-retry` · `S12-discard`) · 전체 상태 `S12-state`(ScreenState).
- 왼쪽 `S12-left`: `S12-01`(머리) · `S12-01-count` · `S12-01-state`(사용자 목록 ScreenState) · `S12-01-list` · 사용자별 `S12-01-status-<id>` ·
  아래 칸 `S12-01-account`(`S12-01-name` · `S12-01-status` · `S12-01-unlock` · `S12-01-reset` · `S12-01-pending`) · `S12-02` · `S12-02-list`.
  계정 대화 상자 `S12-01-dialog`(`S12-01-reason` · `S12-01-ack` · `S12-01-go` · `S12-01-cancel`), 임시 비밀번호 `S12-01-temp`(`S12-01-temp-password`).
- 가운데: `S12-name` · `S12-meta` · `S12-auditor` · `S12-03` · `S12-03-<권한>` · `S12-04` · `S12-04-row-<r>` · `S12-04-cell-<r>-<bit>`(property cell = allow|deny|inherit|none, changed) ·
  `S12-05` · `S12-05-range|ptz|sessions|ip|hours|lock|idle` · `S12-05-pending`.
- 오른쪽 `S12-right`: `S12-06` · `S12-06-user` · `S12-06-camera` · `S12-06-mark-<bit>` · `S12-06-src-<bit>` · `S12-06-impact` · `S12-06-cut`.
- 저장 확인: 축소 없음 `S12-07`(`S12-07-diff` · `S12-07-cancel` · `S12-07-apply`), 축소 있음 `S12-07-danger`(DangerConfirm — `dangerName` · `dangerReason` · `dangerExecute` · `dangerCancel`).
- 행 순서: 0 전체 카메라 → 지역 트리(sort, 이름 순, 지역 밑에 그 지역 카메라 이름순) → 지역 없는 카메라 → 그룹. 상속 = 가까운 지역 조상 → 전체 → (카메라) 소속 그룹.
  판정은 서버 `apps/nvr-server/src/auth/permissions.cpp` 와 같다(허용 합치고 거부가 이김, 여러 프로파일도 같음).

## 발견
- 서버(읽기 전용): `GET/POST/PUT/DELETE /api/v1/users`(user.manage) — User{id, username, display_name, roles[], enabled, must_change_password, password(입력)}.
  잠금 상태 · 마지막 로그인 · 세션 목록은 안 준다. 잠금 해제 엔드포인트 없음. PUT 은 password 를 주면 바꾸고 감사(user.update).
- `GET/PUT /api/v1/roles[/id]`(role.manage) — RoleProfile{id, name, builtin, global[], camera_rules[{scope all|region|group|camera, target, allow, deny}],
  playback_limit_hours, ptz_priority, session_limit, allowed_ips[]}. PUT 은 merged(모르는 키 버림). 전역 권한은 `nvr::perm::kGlobalAll` 밖이면 400.
- 기본 프로파일(서버 seed): 시스템관리자(kGlobalAll — audit.view 포함!) · 보안관리자 · 운영자 · 관제요원 · 감사자. 목록은 builtin DESC, name 순 → 감사자가 맨 앞.
- `QTest::keyClicks` 는 Latin-1 이라 한글 입력 시험은 setText 로(앞 카드 발견 그대로).

## 결정
DECISIONS.md 1–11.

## 검증(이 세션)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:/workspace_cpp/nvr-deps` →
  `cmake --build build/check --config Release --target nvr_client_screens_roles_test` — 오류 · 경고 없음.
- `build/check/bin/Release/nvr_client_screens_roles_test.exe`(QT_QPA_PLATFORM=offscreen, PATH 에 Qt · ffmpeg bin) — 23/23 통과, `--gtest_repeat=3` 도 통과(22건일 때).
  처음엔 logic 3건 실패 — 시험 표본의 카메라 이름 정렬을 잘못 가정(시험 데이터만 고침).

- E2E(헤디드, 실서버 + 더미 카메라): `cmake --preset e2e` · `cmake --build --preset e2e`(NVR_DEPS),
  `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s12-*.json" -ApiPort 27880 -MediaPort 27881 -DriverPort 27890` → s12-roles 49/49 통과(세 번 — 배치 고친 뒤마다).
  시나리오는 PTZ 우선순위 +1 저장 · −1 저장으로 데모 값을 되돌린다(실서버 PUT /roles/role-monitor 확인).
- 비교 이미지 `data/e2e/compare/s12-roles-S12.png` 를 열어 봤다. 첫 판에서 범례가 찌그러지고(꺼 둔 단추에 :disabled 색이 덮임) 정책 3열이 잘려
  범례를 제목 아래 줄로, 정책을 2열로, 전역 권한을 3열로 바꿨다. 남은 차이:
  - 설정 작업 공간의 왼쪽 페이지 목록이 폭을 차지해 권한 맵이 상자 안에서 가로로 넘친다(캔버스도 min-width 860 표라 넘침은 같음).
  - 데모 서버라 사용자 1명(admin) · 기본 프로파일 5개뿐 · 지역 · 그룹 없음 → 행은 전체 + 카메라 10대. 캔버스의 지역 트리 · 그룹 행은 화면 시험으로 확인.
  - 사용자 행에 마지막 로그인 · 로그인 중 · 관제석이 없다(서버가 주지 않음), 잠금 해제 대신 "▲ 서버 준비 중"(DECISIONS 3).
  - 정책의 근무 시간 · 잠금 방식 · 유휴 잠금이 꺼져 있고 "▲ 서버 준비 중"(DECISIONS 4). 재생 범위는 데모 프로파일 값(제한 없음).
  - 실효 권한의 카메라 고르기가 구획 단추가 아니라 콤보(DECISIONS 10), "저장하면" 에 로그인 중 · 끊길 세션 목록 없음(DECISIONS 5).
  - [추가] · [편집] 없음(DECISIONS 6). 캔버스의 전역 권한은 7개 표본, 클라이언트는 서버 목록 12개 + request.manage(꺼짐).

## 남은 일
- 서버 필요(DECISIONS 2 · 3 · 4 · 5)가 생기면 해당 칸의 서버 준비 중을 풀고 붙인다.
- 사용자 추가 · 편집(프로파일 할당) — DECISIONS 6.
