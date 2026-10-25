# 결정 기록 — t-20261025-175451-bc57 (H1-a 증인 서비스 · WitnessClient)

## 1. 투표자 여유 Δ 를 어디서 정하나
- options: (a) 계약 그대로 `WitnessConfig{db_path, secret, lease_ms}` 만 두고 Δ 를 상수 1초로 고정 (b) `grace_ms = 1000` 필드를 덧붙임
- chosen: (b) `int grace_ms = 1000`
- why: PRD R7.2 가 "받은 시각 + L + Δ" 를 요구하고, 시험은 임대를 짧게(200ms) 줄여야 하므로 Δ 도 줄일 수 있어야 한다. 기본값이 있어 계약의 다른 필드 · 지정 초기화를 깨지 않는다. (pattern: follow-recommended)
- effect: c2 가 설정 키를 붙일 때 `grace_ms` 를 그대로 쓰거나 무시하면 된다(기본 1초). 없애려면 필드를 지우고 상수로 바꾼다.

## 2. acquire 의 CAS 조건 — `epoch_seen == epoch` 만인가
- options: (a) PRD 문자 그대로 `epoch_seen == epoch` 만 허용 (b) `epoch_seen >= epoch` 허용, 새 epoch = `max(epoch, epoch_seen) + 1`
- chosen: (b)
- why: 증인을 새로 깔거나 witness.db 를 잃으면 증인 epoch 가 노드보다 작다. (a) 면 노드가 거절 응답의 작은 epoch 로 다시 시도해 epoch 가 뒤로 간다(R7.2 "같은 epoch 로 되돌아가지 않음" 위반). `epoch_seen < epoch`(더 새 epoch 를 모르는 노드)은 그대로 거절한다. (pattern: follow-recommended)
- effect: PRD R7.9 의 "증인 라우트 본문" 줄에 적었다. 엄격하게 바꾸려면 `witness_service.cpp` 의 acquire 조건 한 줄.

## 3. 다시 띄운 증인의 남은 임대 시간
- options: (a) 저장된 만료 시각을 믿는다(단조 시계는 재시작 뒤 뜻이 없다) (b) 비었다고 본다 (c) holder 가 있으면 시작 시각부터 L + Δ 동안 유효로 본다
- chosen: (c)
- why: (a) 는 단조 시계 기준이라 불가, (b) 는 옛 Active 가 아직 갱신 중인데 다른 노드에 표를 줘 Active 가 둘이 될 수 있다. (c) 는 가장 안전하고 획득을 최대 L + Δ 늦출 뿐이다. `lease.expires_us` 열은 계약대로 두되 정보용이다. (pattern: follow-recommended)
- effect: 생성자 한 줄. PRD R7.9 에 적었다.

## 4. hold 의 거절 조건과 모양
- options: (a) 아무 노드의 hold 도 받는다 (b) 현재 holder · 같은 epoch 만 받고, 거절은 200 `{stored:false, holder, epoch}` (c) 거절을 409 `conflict` 로
- chosen: (b)
- why: 밀려난 옛 Active 의 늦은 hold 를 "맡겼다" 고 받으면 새 Active 가 이미 holds 를 읽은 뒤라 그 변경을 잃은 채 사용자에게 성공으로 끝난다(RPO 0 위반). 거절 모양은 lease 와 같게 200 + 현재 기록으로 했다(오류 details 필드 규칙을 건드리지 않음). (pattern: follow-recommended)
- effect: c3 의 ReplicationGate 는 `stored` 를 본다. 409 로 바꾸려면 hold 라우트 한 곳.

## 5. lease op 에 `status` 를 더하나
- options: (a) 계약의 네 op 만 (b) PRD R7.9 표의 "상태 조회" 를 `op:"status"` 로
- chosen: (b) — 서버만(클라이언트 메서드는 만들지 않음)
- why: PRD 표가 이미 이 라우트의 기능으로 "상태 조회" 를 적었다. 기록을 바꾸지 않는 읽기라 비용이 없다. (pattern: broad)
- effect: 필요 없으면 lease() 의 한 줄을 지운다.

## 6. 경로 접두사 · 시험 등록
- options: `/witness/*` vs `/api/v1/witness/*`
- chosen: `/api/v1/witness/*` — PRD R7.9 표 · R7.4 가 이미 이 경로를 쓴다(새로 정한 것이 아님). 시험 파일은 `nvr_server_test` 가 `*_test.cpp` 를 glob 하므로 `tests/cluster/CMakeLists.txt` 는 주석만 더했다.
- why/effect: 계약 · PRD 와 같다.
