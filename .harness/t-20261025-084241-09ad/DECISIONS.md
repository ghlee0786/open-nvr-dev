# 결정 기록 — c17 S12 사용자 · 권한

## 1. 권한 축소 판정과 확인 창 모양
- options: (a) 모든 저장을 DangerConfirm 으로 / (b) 권한이 줄어드는 변경이 있을 때만 DangerConfirm, 나머지는 캔버스의 저장 확인 창(S12-07) / (c) 둘 다 캔버스 확인 창만
- chosen: (b). 축소 = 칸이 허용에서 다른 값으로 · 어떤 칸이 거부로 · 전역 권한 회수 · 재생 범위 · 동시 로그인 제한이 좁아짐 · 허용 IP 를 두거나 바꿈 · 근무 시간을 교대 근무표로. PTZ 우선순위 · 잠금 방식 · 유휴 잠금은 축소로 보지 않는다.
- why: 목표 문구 "권한 축소는 DangerConfirm" + 캔버스 S12-07(변경 목록 · 영향 · [적용]). DangerConfirm 의 impact 에 같은 변경 목록을 싣는다.
- effect: `roles_logic.cpp` 의 `diff()` 안 `reduces` 계산만 바꾸면 기준이 바뀐다.

## 2. 비밀번호 초기화를 지금 서버로 처리
- options: (a) 서버 준비 중으로 막기 / (b) 지금 있는 `PUT /api/v1/users/{id}` 에 클라이언트가 만든 임시 비밀번호 + `must_change_password: true` 를 보냄
- chosen: (b). 임시 비밀번호는 `QRandomGenerator::system()` 으로 서버 규칙(9자 이상 · 영문 · 숫자 · 특수 문자)을 늘 맞게 12자 만들고, 창에서 한 번만 보인다.
- why: 서버가 이미 비밀번호 설정 · 다음 로그인 변경 필수 · 감사(user.update) 를 하므로 실제로 동작한다. 가짜 데이터가 아니다.
- effect: 서버가 열린 세션을 끊지 않고 사유도 받지 않는다. 서버 필요: `POST /api/v1/users/{id}/reset-password {reason}` → `{temporary_password}`(서버가 만들고 세션 종료 · 감사). 생기면 `accountDialog()` 의 PUT 한 곳을 바꾼다.

## 3. 잠금 해제의 서버 판정
- options: (a) 늘 서버 준비 중 / (b) 사용자 JSON 에 `locked_until_us` 가 있으면 동작, 없으면 서버 준비 중
- chosen: (b). 해제 요청은 `POST /api/v1/users/{id}/unlock {reason}`, 404 · 405 · 501 이면 그 자리에서 서버 준비 중으로 바뀐다.
- why: 지금 서버는 user_lockout 테이블은 있지만 사용자 목록에 잠금 상태를 싣지 않고 해제 엔드포인트도 없다(가짜로 잠김을 보이지 않는다).
- effect: 서버 필요: `GET /api/v1/users` 의 `locked_until_us` · `failed_count`, `POST /api/v1/users/{id}/unlock`. 이름이 다르면 `roles_page.cpp` 의 `lockedUntil()` · unlock 경로만 바꾼다.

## 4. 잠금 정책(S12-05) 필드 이름과 판정
- options: 필드 이름 · 저장 여부
- chosen: 프로파일 JSON 의 `lock_mode`(operation | screen, 기본 screen) · `idle_lock_minutes`(0 = 안 함) · `work_hours`(shift | always). 서버 JSON 에 `lock_mode` 가 없으면 세 칸을 끄고 "▲ 서버 준비 중"(S12-05-pending), PUT 본문에도 넣지 않는다.
- why: 서버는 모르는 키를 조용히 버리고 200 을 준다 — 보내서 저장된 척하지 않게.
- effect: 서버 필요: `GET · PUT /api/v1/roles/{id}` 의 위 세 필드 + 관제석별 덮어쓰기. 이름이 다르면 `roles_logic.cpp` 의 `roleFromJson` · `roleToJson` · `hasLockPolicy` 만 바꾼다.

## 5. "로그인 중 · 끊길 영상 세션" 표시
- options: (a) 캔버스처럼 세션 목록 / (b) 서버에 세션 목록이 없으니 영향 사용자 수만
- chosen: (b). 오른쪽 아래 "저장하면" 은 영향 사용자 수와 권한 축소 여부만 보인다.
- why: 서버에 열린 세션 · 영상 세션 목록 API 가 없다(가짜로 채우지 않는다).
- effect: 서버 필요: `GET /api/v1/sessions?role=` (사용자 · 관제석 · 열린 영상 카메라 · 권한), 회수 때 서버가 영상 세션을 닫고 `perm_changed` SSE. 생기면 `refreshState()` 의 impact · cut 글과 저장 확인 창에 목록을 더한다.

## 6. 사용자 추가 · 편집(프로파일 할당) 버튼
- options: (a) 캔버스의 [추가] · [편집] 까지 만든다 / (b) 요소 표 S12-01 에 있는 잠금 해제 · 비밀번호 초기화만
- chosen: (b)
- why: 설계 문서 요소 표 S12-01 은 목록 · 잠금 해제 · 초기화만 정의하고, 추가 · 편집 대화 상자 설계가 없다. 범위를 넓히지 않는다.
- effect: 서버 API(`POST · PUT /api/v1/users`)는 이미 있으므로 다음 카드에서 왼쪽 위 머리줄에 [추가] · 아래 칸에 [편집] 을 더하면 된다.

## 7. request.manage 전역 권한
- options: (a) 숨김 / (b) 보이되 꺼 둠(서버 준비 중 툴팁)
- chosen: (b). 서버 전역 권한 목록(`nvr::perm::kGlobalAll`)에 없는 권한은 꺼 둔다.
- why: 설계 문서 S12-03 이 request.manage 를 포함하라고 하나 서버는 모르는 전역 권한을 400 으로 거절한다.
- effect: libs 의 kGlobalAll 에 더해지면 저절로 켜진다.

## 8. 처음 고르는 프로파일 · 감사자 판정
- options: 목록 첫 것 / 첫 사용자 정의 / 감사자가 아닌 첫 것
- chosen: 첫 사용자 정의 프로파일, 없으면 감사자가 아닌 첫 프로파일. 감사자 = 전역 권한이 audit.view 하나뿐인 프로파일(서버 기본 시스템관리자는 audit.view 를 함께 가져서 감사자가 아니다) — 감사자는 전역 · 카메라 권한을 고칠 수 없게 잠근다.
- why: 서버는 기본 프로파일을 이름순으로 주어 "감사자" 가 맨 앞이다. 캔버스는 사용자 정의 프로파일을 고른 모습.
- effect: `applyLoaded()` 의 선택 순서 · `RoleDraft::isAuditor()` 만 바꾸면 된다.

## 9. 읽기 전용일 때 저장 · 되돌리기
- options: (a) ui/kit 관례대로 꺼 두고 툴팁 / (b) 캔버스 도움말 "권한이 없으면 … 저장이 숨겨집니다" 대로 숨김
- chosen: (b) — 캔버스가 이긴다. 상태 칩에 "읽기 전용 · role.manage 필요" 를 보인다.
- effect: `refreshState()` 의 `setVisible(!ro)` 두 줄.

## 10. 실효 권한의 카메라 고르기
- options: 캔버스의 구획 단추(카메라 3대) / 콤보 상자
- chosen: 콤보 상자(S12-06-camera) — 카메라 수가 정해져 있지 않다. 사용자도 콤보(S12-06-user).
- effect: 화면 모양만 다르다.

## 11. 다른 화면 모듈의 작은 부품을 가져다 씀
- options: 칩 · 띠 · 색조 QSS 를 이 모듈에 다시 쓰기 / camera_settings 의 `settingsStyle` · `chipLabel` · `setChip` · `fieldLabel` 과 health 의 `setTone` · `mutedLabel` 을 include
- chosen: include(카메라 설정 카드도 health 부품을 같은 방식으로 가져다 쓴다).
- effect: 공용으로 옮길 때 ui/kit 로 옮기면 include 만 바뀐다.
