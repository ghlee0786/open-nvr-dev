# 결정 기록 — c4 (nvr.db · oplog · 인증/권한/감사 · REST 틀과 관리 라우트)

## 1. upsert 가 일부 열만 받았을 때의 동작과 oplog 의 행 JSON
- options: upsert 는 행 전체를 바꾼다(빠진 열은 NULL) · 준 열만 고치고 oplog 에도 준 열만 · 준 열만 고치고 oplog 에는 쓴 뒤의 행 전체
- chosen: 준 열만 고친다(있으면 UPDATE, 없으면 INSERT). oplog 의 json 에는 쓴 뒤 다시 읽은 행 전체를 남긴다.
- why: 계약의 `CameraRepo::updateFields`(일부 열만)와 `put(…, password_enc=nullopt)`(저장된 값 유지)가 같은 upsert 로 되고, 복제 쪽은 행이 없던 노드라도 같은 행을 얻는다. `INSERT … ON CONFLICT DO UPDATE` 는 INSERT 쪽 NOT NULL 검사에 먼저 걸려 일부 열 갱신이 안 돼 UPDATE→INSERT 순서로 했다.
- effect: `Database::writeRow`(src/db/database.cpp). 행 전체 교체가 필요하면 그 함수만 바꾸면 된다.

## 2. loadSnapshot 뒤의 seq · epoch
- options: oplog 를 그대로 둔다 · oplog 를 비우고 seq 바닥값을 따로 둔다 / epoch 는 그대로 · 스냅숏의 epoch 로
- chosen: 복제 테이블을 모두 지우고 다시 채운 뒤 oplog 를 비우고, cluster_state 의 `oplog_base_seq` 에 스냅숏 seq 를, `epoch` 에 스냅숏 epoch 를 둔다. `lastSeq()` = max(MAX(oplog.seq), oplog_base_seq).
- why: 스냅숏 뒤 `oplogAfter(lastSeq())` 로 바로 이어 받아야 하고(R7.2), 스냅숏은 원본 노드의 상태 그대로이다. 시험 "snapshot→loadSnapshot 이 같다" 도 seq · epoch 까지 같게 본다.
- effect: c9(cluster)는 loadSnapshot 뒤 `setEpoch` 를 따로 부를 필요가 없다. epoch 를 건드리지 않게 하려면 `Database::loadSnapshot` 의 `setEpoch` 한 줄을 지운다.

## 3. OplogEntry JSON 의 pk · json 형식
- options: DB 와 같은 JSON 문자열 · JSON 객체
- chosen: to_json 은 객체로 싣고, from_json 은 객체와 문자열을 모두 받는다.
- why: 클러스터 응답 `{"entries":[OplogEntry]}` 를 사람이 읽고 다시 파싱하지 않아도 된다. 문자열도 받아 두면 어느 쪽이 와도 깨지지 않는다.
- effect: `src/db/database.cpp` 의 `to_json(OplogEntry)` 한 곳.

## 4. 로그인 실패 사유와 HTTP 응답
- options: 사유마다 새 오류 코드(locked 등) · 계약의 오류 코드 목록 안에서 매핑
- chosen: `AuthService::login` 의 error_code 는 invalid_credentials | locked | disabled | ip_not_allowed | session_limit. REST 는 invalid_credentials → 401 unauthorized, 나머지 → 403 forbidden(사유는 message 에 한국어로).
- why: 계약 5 의 오류 코드 목록(unauthorized · forbidden · …)을 넓히지 않는다. 잠금 · 차단은 "인증은 됐지만 허락 안 함" 성격이라 403 이 맞다.
- effect: `src/api/core_routes.cpp` 의 login 라우트. 클라이언트가 사유 코드를 기계적으로 알아야 하면 오류 객체에 "reason" 키를 더하면 된다.

## 5. 여러 프로파일의 session_limit · allowed_ips 결합
- options: 가장 엄격한 값 · 가장 너그러운 값(권한 OR 와 같은 방향)
- chosen: 너그러운 쪽 — session_limit 은 0(무제한) 이 하나라도 있으면 무제한, 아니면 가장 큰 값. allowed_ips 는 빈 목록(제한 없음)이 하나라도 있으면 제한 없음, 아니면 합집합. 항목은 정확한 주소나 IPv4 CIDR.
- why: R8.3 의 실효 권한이 프로파일 OR 이고, 재생 시간 제한도 계약에서 "0 이 하나라도 있으면 무제한 · 아니면 가장 큰 값" 으로 정해져 같은 규칙을 따랐다. 세션 수를 넘으면 새 로그인을 거절한다(오래된 세션을 밀어내지 않는다).
- effect: `src/auth/auth_service.cpp` 의 `ipAllowed` · `sessionLimit`.

## 6. 5번째 실패 · 잠긴 동안의 시도
- options: 5번째 실패는 invalid_credentials · locked / 잠긴 동안 비밀번호를 검사한다 · 하지 않는다
- chosen: 5번째 실패에서 곧바로 locked(10분)를 돌려주고 계수를 0 으로 되돌린다. 잠긴 동안에는 비밀번호를 검사하지 않고 locked. 성공하면 user_lockout 행을 지운다. 없는 계정도 PBKDF2 한 번을 돌려 시간 차로 계정 존재가 드러나지 않게 한다.
- why: R8.4(5회 실패 → 10분 잠금). 잠긴 동안 검사하지 않아야 대입 공격이 이어지지 않는다.
- effect: `AuthService::login`. PBKDF2 는 DB 잠금 밖에서 돌린다(60만 회가 다른 요청을 막지 않게).

## 7. REST 목록 응답 모양 · 일부 필드 PUT · 삭제 규칙
- options: 목록을 `{"cameras":[…]}` 로 감싼다 · 바로 배열 / PUT 이 본문으로 통째로 바꾼다 · 저장된 값 위에 본문 키를 덮는다
- chosen: 목록은 바로 JSON 배열. PUT(카메라 · 녹화 설정 · 지역 · 그룹 · 사용자 · 프로파일)은 저장된 값 위에 본문의 최상위 키를 덮는다. 응답은 생성 201, 수정 200(저장된 객체), 삭제 200 `{"ok":true}`. 하위 지역이나 카메라가 있는 지역 삭제와 기본 프로파일 삭제는 409 conflict. 자기 계정 삭제는 400.
- why: R12 에 응답 모양이 없다. 일부 필드 PUT 이 ONVIF 조사 결과(services · media_profiles …)를 지우면 안 된다.
- effect: `src/api/core_routes.cpp` 의 `merged()` · 각 라우트.

## 8. regions · groups 의 GET 권한
- options: R12 표대로 region/group.manage 가 있어야 GET · 로그인만으로 GET(그룹 구성원은 권한으로 거름)
- chosen: GET 은 로그인만 요구하고, 그룹 members 는 cameraPerms != 0 인 카메라만 보여 준다. 쓰기는 region.manage · group.manage.
- why: R9 의 카메라 트리(지역 · 그룹 모드)는 관제요원도 봐야 하고, R8.3 "카메라 목록 · 트리도 권한으로 거른다" 를 함께 지킨다.
- effect: `regionRoutes` · `groupRoutes` 의 GET 라우트 global_perm 인자.

## 9. me/layout 의 409 본문과 감사
- options: 409 본문 = 서버 판 그대로 · 오류 형식 + 서버 판
- chosen: `{"error":{"code":"conflict","message"},"layout":<서버 판>}`. If-Match 는 `7` · `"7"` · `W/"7"` 를 받고, 없으면 조건 없이 쓴다. 저장된 판이 없으면 0 으로 본다. 화면 구성 저장은 감사 로그에 남기지 않는다.
- why: 오류 형식을 지키면서 R11 의 "409 와 서버 판" 을 함께 준다. 화면 구성은 0.5초 디바운스로 자주 저장되는 개인 UI 상태라 R8.5 감사 대상(권한 · 카메라 · 설정 변경)이 아니다.
- effect: `authRoutes` 의 PUT /api/v1/me/layout.

## 10. 계약 밖으로 더한 공개 함수
- options: 계약 이름만 · 쓰는 도우미를 함께 공개
- chosen: `Database::query/exec/lastInsertRowid/replicatedTables`, `UserRepo::findByUsername/empty/passwordHash/setPassword`, `LayoutRepo::Layout`, `auth::passwordPolicyOk`, `AuthService::tokenHash/principalFor/dropSessions`, `AuditLog::list`, `ApiServer::bearerToken` 을 더했다(계약 이름 · 시그니처는 그대로).
- why: 로컬 테이블(sessions · user_lockout · audit)은 oplog 없이 써야 하고, 다른 카드(c7 · c8 · c9)도 읽기 질의가 필요하다.
- effect: 더하기만 했으므로 계약 사용처는 영향이 없다.

## 11. bootstrapAdmin 비밀번호 정책
- options: 정책(9자 · 3종)을 강제 · 강제하지 않음
- chosen: 강제하지 않는다(해시만 한다).
- why: 설치 때 설정 파일로 받는 값이고, 정책 위반으로 서버가 뜨지 않으면 c10 의 시작 경로가 막힌다. 사용자 생성(POST /users) · 비밀번호 변경은 정책을 강제한다.
- effect: 강제하려면 `AuthService::bootstrapAdmin` 첫 줄에 `passwordPolicyOk` 검사를 더한다.
