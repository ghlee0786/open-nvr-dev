# PLAN — c16 S11 지역 · 그룹 계층

## 목표
RegionGroup.dc.html · 설계 문서 S11 대로 설정 페이지 `region_group`(objectName `S11`)을 만든다.
지역 트리 · 그룹 목록 편집(추가 · 이름 바꾸기 · 끌어 옮기기 · 카메라 배정), 지역 삭제는 DangerConfirm(영향 범위).
GET/POST/PUT/DELETE /regions · /groups(서버에 있음 — 없으면 ServerPending). 시험 `tests/screens_region_group/`, 시나리오 `e2e/scenarios/s11-*.json`, 비교 이미지 S11.

## 진행
- [x] `region_group_logic` — JSON → 지역 · 카메라 · 그룹, RegionIndex(순서 · 하위 · 경로 · 순환 막기), 카메라 수 · 미배치, 끌어 옮기기 Op(바뀐 행만), 그룹 순서 Op, 지역 삭제 계획(바로 아래 지역 · 카메라를 상위로 → DELETE), 권한 규칙 수
- [x] `drop_tree` — 종류(r · c · g) + id 만 싣는 끌어 놓기 트리, 놓을 자리(앞 ¼ · 뒤 ¼ · 안), 판정 함수, 놓을 자리 점선 · 줄 표시
- [x] `region_group_page`(S11) — 머리줄(저장 상태 칩) · 실패 띠 · 지역 열 · 그룹 열 · 미배치 열 · 상세(이름 · 유형 서버 준비 중 · 카메라 수 · 평면도 서버 준비 중 · 권한 규칙 · 이 지역의 카메라 [다른 지역으로]) · 이동 확인 창 · 지역 삭제 DangerConfirm · 그룹 배정 창 · 그룹 삭제 DangerConfirm · 요청 차례 실행 / 실패 · 충돌 처리 · 권한(읽기 전용)
- [x] `install.cpp` — 설정 페이지 region_group(묶음 "카메라") 등록
- [x] 빌드 · 화면 시험 · E2E · 비교 이미지 · 전체 검사 (아래 검증에 결과)

## 코드 위치
- `apps/nvr-client/src/screens/region_group/` — region_group_logic · drop_tree · region_group_page · install
- 공용 부품: `screens/camera_settings/settings_widgets.h`(칩 · 이름표 · 페이지 QSS), `screens/health/health_widgets.h`(Card · Tone)
- 시험: `apps/nvr-client/tests/screens_region_group/` — region_group_logic_test · region_group_page_test(서버처럼 상태를 갖는 FakeHttpServer)
- E2E: `apps/nvr-client/e2e/scenarios/s11-region-group.json`

## 발견
- 서버(core_routes.cpp): 지역 {id, parent_id, name, sort} — DELETE 는 하위 지역 · 카메라가 없을 때만(아니면 409). 그룹 {id, name, sort, members} + PUT /groups/{id}/members.
  카메라 지역은 PUT /cameras/{id} {region_id}(camera.manage, ""= NULL). GET /roles 는 role.manage.
- 데모 데이터에는 지역 · 그룹이 없고 카메라는 모두 미배치.
- 마법사(c14)는 `settings.open {page:"region_group"}` 만 부른다(마법사 표시는 넣지 않음 — DECISIONS 6).

## 결정
DECISIONS.md 1–6.

## 검증(이 세션)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → `cmake --build build/check --config Release --target nvr_client_screens_region_group_test` — 이 카드 파일에 오류 · 경고 없음.
- `build/check/bin/Release/nvr_client_screens_region_group_test.exe`(offscreen, PATH 에 Qt · ffmpeg bin) — 20/20 통과, `--gtest_repeat=3`(19건 때) · `--gtest_repeat=2`(20건) 통과.
  처음 4건 실패: (1) 논리 시험의 기대값 잘못(최상위 앞으로 옮기면 뒤 형제 sort 도 바뀜) (2) 가짜 QDropEvent 는 QApplication 이 진행 중인 끌기 대상에게만 보내 트리에 닿지 않음
  → `DropTree::dropAt` 을 두고 dropEvent · 시험이 함께 쓰게 함 (3) 시험이 저장 뒤 다시 불러오기를 기다리지 않음.
- E2E(헤디드, 실서버 + 더미 카메라): `cmake --preset e2e` · `cmake --build --preset e2e`(NVR_DEPS),
  `scripts/e2e.ps1 -NoBuild -Reset -Scenario "apps/nvr-client/e2e/scenarios/s11-*.json" -ApiPort 27880 -MediaPort 27881 -DriverPort 27995` → s11-region-group 54/54 통과(18.8초).
  - 첫 실행은 44/54 에서 실패 — 실제 결함: 이름 칸에 포커스가 남은 채 다른 지역을 고르면 칸이 앞 지역 이름을 보이고, 칸을 떠날 때 그 글이 지금 지역 이름으로 저장됨.
    `name_region_` 으로 칸이 보이는 지역을 기억하게 고치고 회귀 시험(NameFieldFollowsSelectionEvenWithFocus)을 더함.
  - 그 사이 두 번은 환경 문제로 멈춤: 클라이언트 드라이버 연결이 로그인 중 끊김(병렬 작업자와 onvif-sim · 화면을 함께 씀), `-ApiPort` 를 바꾸면 data/demo 에 남은 이전 포트로 서버가 떠 준비 확인이 실패(→ 같은 포트로 다시).
  - 시나리오 끝에 그룹 · 지역을 지워 데모 데이터를 처음 상태로 되돌린다.
- 비교 이미지 `data/e2e/compare/s11-region-group-S11.png` 를 열어 봤다. 차이:
  - 데모라 데이터가 적다(지역 2단 · 그룹 1 · 카메라 1, 미배치 9 — 카메라 이름 · 127.0.0.1).
  - 지역 유형 배지(사이트 · 건물 …)가 트리 · 상세 머리에 없고 유형 콤보는 "—" 꺼짐, 평면도는 링크 대신 "서버 준비 중"(DECISIONS 2).
  - 머리줄에 "카메라 추가 3/5" 칩 · 상태 미리보기 · [이전] [다음: 녹화 설정] 없음(DECISIONS 6), ? 가 머리줄 오른쪽 끝(공용 Toolbar 규칙).
  - 미배치는 카드 대신 목록(이름 · 주소 두 열), 제안 칩 · [제안대로] 없음. 열 아래에 [카메라 배정…] [그룹 삭제] · [고른 지역에 배치…](DECISIONS 3 · 4).
  - 상세의 카메라 줄에 상태 점 없음(온라인 여부를 /cameras 가 주지 않음), 지역 삭제 버튼에 휴지통 아이콘 없음(res/icons 는 이 카드 경로 밖).
  - 설정 작업 공간 왼쪽 목록이 화면 왼쪽에 있어 열이 조금 좁다.
- 전체 검사 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 827`(screens_region_group 20건 포함, 비활성 4건은 원래부터).

## 남은 일
- 서버 필요(DECISIONS 2)가 생기면 유형 · 평면도 · 볼 수 있는 사람 변화 · 그룹 중첩을 붙인다.
