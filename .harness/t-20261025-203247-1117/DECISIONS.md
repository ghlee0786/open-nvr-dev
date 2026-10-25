# 결정 기록 — M5 Media 권한 회수 · 주기 재검증 (factory f-20261025-175153-48a6 카드 c2)

## 1. 주기 재검증에서 토큰 연결의 세션을 무엇으로 다시 볼까
- options: (a) 연결이 HELLO 의 원본 토큰을 쥐고 `AuthService::validate(token)` 을 다시 부른다 · (b) `AuthService::validateHash(token_hash)` 를 더해(validate 가 이것을 부르게) 원본 토큰을 쥐지 않는다
- chosen: (b)
- why: 원본 토큰(베어러 비밀)을 연결 수명 내내 메모리에 둘 까닭이 없다. 판정(존재 · 만료 · 유휴 잠금 처리 · 계정 활성)은 validate 와 똑같이 `evaluate` 를 탄다. auth_service.cpp 는 validate 본문을 validateHash 로 옮기고 위임하는 3줄만 바꿨다. (pattern: follow-recommended · reuse)
- effect: `AuthService::validateHash` 공개 API 가 생겼다. 되돌리려면 Connection 이 토큰을 쥐게 하고 revocation.cpp 의 validateHash 한 곳을 validate 로 바꾸면 된다.

## 2. 주기 재검증이 perm_epoch 가 그대로일 때도 스트림을 다시 평가할까
- options: (a) perm_epoch 가 바뀐 때만 스트림 재평가 · (b) 주기마다 언제나 모든 스트림 재평가(perm_epoch 는 감사 detail 에 남김)
- chosen: (b)
- why: 재생 하한(playback_limit_hours)은 epoch 없이 시간만으로 바뀌고, 지금 main 의 카메라 PUT(지역 이동)은 perm_epoch 를 올리지 않는다(아래 6). epoch 로 거르면 이 둘을 놓친다. 비용은 300초마다 스트림당 권한 질의 몇 번이다. (pattern: broad)
- effect: revocation.cpp `Revocation::check`. epoch 로 거르려면 Entry 에 마지막 epoch 를 두고 check 앞에서 비교하면 된다.

## 3. 티켓으로 연 스트림(OPEN 티켓 · HELLO 티켓)도 사용자의 지금 권한으로 다시 평가할까
- options: (a) 티켓 스트림은 계정 상태만 보고 권한은 티켓(ops)을 믿는다 · (b) 계정 상태에 더해 사용자의 지금 카메라 권한 · 재생 하한도 본다
- chosen: (b)
- why: 1단계는 노드 하나라 사용자 DB 가 곁에 있고, PRD R19.6 도 권한 변경 때 노드가 그 스트림을 닫는다고 한다. 티켓 유효 60초는 '여는 때'만 검사하므로 (a) 면 회수된 사용자가 티켓으로 연 스트림을 계속 본다. (pattern: broad)
- effect: 다중 노드(녹화 노드가 사용자 DB 를 갖지 않는)로 가면 revoke{user, perm_epoch} 밀어 넣기로 바꿔야 한다(R19.6).

## 4. 재생 창이 지났을 때의 ERROR 코드와 '재생 위치'를 어디서 얻을까
- options: 코드 — (a) `revoked`(details.reason=`playback_limit`, `allowed_from_us`) · (b) `playback_limit`. 위치 — (c) playback/ 에 위치 API 를 더한다 · (d) media 층이 재생 세션의 emit 에서 FRAME 의 ts_us 를 읽어 둔다
- chosen: (a) · (d)
- why: 카드 계약 (5)가 회수는 `revoked` 로 닫는다고 하고, 감사도 perm.revoke 로 같이 묶인다. 이유는 details.reason 으로 가른다. playback/ 은 이 카드가 고치지 않는다 — emit 콜백(media_server.cpp)에서 헤더 type 과 payload 첫 8B 만 읽으면 된다(`notePlaybackPosition`).
- effect: 클라이언트는 `revoked` + reason `playback_limit` 을 받는다. 코드를 바꾸려면 Connection::revokeStream 에서 reason 별로 code 를 고르면 된다.

## 5. play · seek 에서의 재생 하한 재계산과 playback/ 의 한계
- options: (a) media 층 CONTROL 에서 가로챈다 · (b) playback/ 의 세션 floor 를 바꾼다
- chosen: (a) — seek 은 이미 지금 시각으로 하한을 계산했고(시계만 MediaDeps.now_us 로 바꿈), play 는 마지막으로 보낸 프레임 시각이 지금 하한 밖이면 `ERROR{playback_limit}` 로 거절한다.
- why: 목표가 "playback/ 를 고쳐야 하면 하지 말고 결정 기록에 남긴다"고 했다.
- effect: **playback/ 에 남은 일** — `PlaybackSession` 의 `floor_us` 는 OPEN 때 값으로 고정이라, 재평가 주기 사이(최대 revalidate_s)에는 OPEN 때 하한과 지금 하한 사이 프레임을 보낼 수 있다. '파일 경계에서 다시 계산'(작업 목록 M5)도 playback/ 몫이다. 고칠 곳: `apps/nvr-server/src/playback/playback_session.h/.cpp` 에 `setFloor(std::vector<int64_t>)`(또는 floor 계산 콜백)를 더하고 세그먼트 경계마다 부르게, media 는 재평가 때 그것을 부른다.

## 6. 빠진 권한 쓰기 라우트(api/ 는 이 카드 몫이 아니라 고치지 않음 — 목록만)
- options: 고친다 · 목록만 남긴다
- chosen: 목록만 남긴다(목표 지시)
- why: api/ 는 다른 카드 · factory 몫이다. Media 쪽은 주기 재검증(결정 2)이 상한이라 끊기는 한다(최대 revalidate_s 늦게).
- effect: 고칠 곳 —
  - `apps/nvr-server/src/api/routes_cameras.cpp` `PUT /api/v1/cameras/:id`(region_id 가 바뀔 때, R8.8 `cameras.region_id`) · `DELETE /api/v1/cameras/:id` — `permWrite` 처럼 같은 트랜잭션에서 `bumpPermEpoch` · 커밋 뒤 `notifyPrincipalChanged(activeUsers())`, 감사 `camera.move`. 시험 `CameraMovedToForbiddenRegionIsRevoked` 는 이 라우트가 해야 할 순서를 직접 흉내 낸다.
  - 카메라 `audio_policy` 쓰기 라우트는 아직 없다(만들 때 같은 규칙).
  - 나머지(roles · user_roles · 사용자 활성 · 삭제 · regions.parent_id · groups · group_members · 관리 단말)는 permWrite / routes_security 가 이미 한다.

## 7. perm.revoke 감사를 어디에 쓸까
- options: (a) MediaDeps 에 `auth::AuditLog* audit` 를 더한다 · (b) AuthService 에 걸린 감사(`setAudit`)를 쓴다
- chosen: 둘 다 — MediaDeps.audit 가 있으면 그것, 없으면 `AuthService::audit()`(헤더 한 줄 접근자를 더함)
- why: 계약 (2)로 app/server.cpp 는 고치지 않는다. 그런데 지금 server.cpp 는 `auth.setAudit(&audit)` 도, MediaDeps.audit 도 넣지 않는다 → **운영 조립에서는 perm.revoke 행이 아직 남지 않는다**(로그 nvr::log 에는 남는다).
- effect: app/server.cpp(c3 또는 A1 담당)에 `auth.setAudit(&audit);`(AuthService 의 auth.lockout · session.* 감사도 함께 살아난다) 또는 MediaDeps 조립에 `.audit = &audit` 한 줄이 필요하다.

## 8. 감사 행 모양과 계정 상태 사유
- options: 행 하나에 연결 전체 · 스트림마다 한 행
- chosen: 스트림 회수는 스트림마다 한 행(target=사용자, reason=perm_changed|playback_limit, detail{user, camera, stream_id, streams:1, perm_epoch}), 연결 끊기는 한 행(reason=account_disabled|token_revoked, detail.streams=닫은 스트림 수, camera=null). 비활성 · 삭제 · 계정 잠금은 모두 `account_disabled`, 세션 종료 · 만료는 `token_revoked`(만료와 폐기를 가를 정보가 세션 행 삭제 뒤에는 없다).
- why: PRD 오류 코드 표(`revoked` 행)의 reason 목록(perm_changed · account_disabled · token_revoked · token_expired)을 벗어나지 않으려고. 카탈로그 행(대상 사용자 · 카메라, 회수 원인 · 닫은 스트림 수)과 맞춘다.
- effect: token_expired 를 가르려면 AuthService 가 끝난 세션의 사유(revoke_reason · absolute)를 SessionState 알림에 실어야 한다.

## 9. 세션 '잠김'(유휴 · 수동 잠금, SessionState::locked)
- options: 이 카드에서 ERROR{session_locked} · FRAME 멈춤까지 한다 · 하지 않는다
- chosen: 하지 않는다 — ended 만 연결을 끊는다.
- why: 목표의 '잠금'은 계정 잠금(user_lockout)이고, 세션 잠김 처리(R13.6 둘째 줄)는 U2 몫이다. 범위를 넘지 않는다.
- effect: revocation.cpp `start()` 의 subscribeSessionState 콜백에서 locked/active 를 받아 Connection 에 멈춤/재개를 시키면 된다.
