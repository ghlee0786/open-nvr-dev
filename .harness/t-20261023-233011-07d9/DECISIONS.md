# DECISIONS — c9 이중화(src/cluster)

## 1. 수동 전환 때 상대에게 승격을 요청하는 방법
- options: ① 계약 밖 노드 사이 라우트 `POST /api/v1/cluster/promote`(비밀 헤더) ② `switchover` 라우트가 비밀 헤더도 받게 하기 ③ 내려간 active 를 보고 standby 가 스스로 승격(임대 만료까지 기다림)
- chosen: ① `POST /api/v1/cluster/promote`. 본문은 요청한 노드의 하트비트 JSON 이고, 받은 standby 는 그 노드의 oplog 를 끝까지 당긴 뒤 epoch+1 로 승격한다.
- why: `switchover` 는 계약에서 cluster.manage 로그인 라우트로 정해져 있어 인증을 섞지 않는다. ③ 은 전환에 임대 시간만큼 공백이 생기고 마지막 쓰기를 잃을 수 있다.
- effect: `/api/v1/cluster/*` 는 쓰기 가드에서 빠지므로 standby 도 받는다. 아무 피어도 승격하지 않으면 원래 active 가 같은 epoch 로 되돌아가고 409 conflict 를 준다. 바꾸려면 `cluster_service.cpp` 의 promote 라우트와 `switchover()` 만 고치면 된다.

## 2. 증인을 설정하지 않은 노드의 자동 승격
- options: ① 증인이 없으면 자동 승격하지 않는다 ② 증인이 없으면 보이는 것으로 친다
- chosen: ① (수동 전환만 된다)
- why: PRD R7.2 는 증인을 못 보면 승격하지 않는다고 하고, 증인 없이 오르는 것은 분할 뇌를 그대로 허용한다.
- effect: `witnessVisible()` 의 마지막 `return false`. 단일 노드 · 증인 없는 2노드 구성은 자동 장애 조치가 없다.

## 3. "active 하트비트 실패" 로 세는 경우
- options: ① 피어 요청이 실패한(연결 · 비밀 · 상태 코드) 라운드만 센다 — 피어가 standby 로 답하면 세지 않는다 ② active 를 못 본 라운드는 모두 센다
- chosen: ①
- why: ② 이면 두 노드가 모두 standby 일 때 둘이 같은 epoch 로 함께 승격할 수 있고, 같은 epoch 의 갈라진 쓰기는 epoch 비교로 찾을 수 없다.
- effect: 둘 다 standby 인 상태(둘 다 standby 로 설정한 경우)는 스스로 풀리지 않는다. 정상 구성(primary + standby)에서는 생기지 않는다.

## 4. 임대(lease)의 뜻
- options: ① standby 가 마지막으로 active 를 본 시각 + lease_ms 가 지나야 승격(3회 실패와 함께) ② active 가 알려 준 lease_until(상대 시계) 비교 ③ 실패 횟수만
- chosen: ① — 하트비트 응답의 `lease_until`(지금 + lease_ms)은 계약대로 싣지만 판단에는 자기 시계만 쓴다.
- why: 노드 사이 시계 차이에 기대지 않고, PRD R7.3 의 "감지 3~5초"(1초 × 3회 + 임대 5초)와 맞는다.
- effect: 기본값에서 승격까지 약 5초, 시험(200ms/1000ms)에서 약 1초.

## 5. 같은 epoch 의 active 가 둘일 때
- options: ① node id 가 작은 쪽이 남고 큰 쪽이 내려온다 ② 그대로 둔다
- chosen: ①
- why: 둘 다 primary 로 잘못 설정하면 둘 다 epoch 1 active 가 되고, 계약의 "더 큰 epoch" 규칙만으로는 풀리지 않는다.
- effect: `round()` 의 펜싱 조건 한 줄.

## 6. archive 역할
- options: ① standby 처럼 복제를 받되 자동 · 수동 승격 모두 하지 않는다 ② 이중화에서 빠진다
- chosen: ①
- why: R7.1 은 archive 를 이벤트 · 백업 저장 전용이라고만 한다. 설정 복제는 받는 편이 사용자 · 카메라 정보를 맞추기 쉽다.
- effect: nodes() 에서 archive 는 standby 로 보인다. promote 라우트는 409.

## 7. epoch 가 갈라졌는지 보는 방법
- options: ① 내 마지막 oplog 항목(seq S)의 epoch 를 active 의 seq S 와 비교 + 내가 앞섬(active 의 oplog_seq < S) + active oplog 에 구멍 → 스냅숏 ② epoch 이력 테이블을 따로 둔다
- chosen: ① (`oplog?after=S-1` 로 S 를 같이 받아 비교)
- why: 계약의 Database API 만으로 되고 스키마를 바꾸지 않는다.
- effect: 스냅숏 직후처럼 내 oplog 에 S 가 없으면 비교를 건너뛴다. loadSnapshot 이 epoch 를 스냅숏 값으로 되돌리므로 그 뒤 이미 본 큰 epoch 를 다시 저장한다.

## 8. start() 의 첫 하트비트와 on_role_change
- options: 첫 하트비트를 ① start 안에서 한 번 돌고 돌아온다 ② 작업 스레드에서만 돈다 / on_role_change 를 start 의 처음 역할로 ① 부르지 않는다 ② 부른다
- chosen: 첫 하트비트 ①, on_role_change ①
- why: 다시 띄운 옛 primary 가 쓰기를 받기 전에 큰 epoch 를 보고 내려오게 하려는 것이다(피어가 꺼져 있으면 연결 시간 제한 heartbeat_ms 만큼 늦어진다). 처음 역할은 isActive() 로 알 수 있다.
- effect: c10(app)은 start 뒤 isActive() 로 처음 역할을 보고, 이후 변화만 on_role_change 로 받는다.

## 9. 시험에서 옛 active 를 다시 띄울 때 포트
- options: ① 새 포트로 띄운다 ② 같은 포트에 다시 바인드
- chosen: ①
- why: Windows 에서 닫은 직후 같은 포트 재바인드는 TIME_WAIT 에 따라 실패할 수 있어 병렬 ctest 에서 흔들린다. 시험하려는 것은 "옛 active 가 B 를 폴링해 큰 epoch 를 보고 내려온다" 이므로 B 가 A 에 닿을 필요가 없다.
- effect: 시험 `OldActiveStepsDownOnHigherEpoch` 만의 선택이다.
