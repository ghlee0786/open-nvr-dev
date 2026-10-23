# PLAN — c9: 이중화(하트비트 · 임대 · 증인 · 승격 · 펜싱 · oplog 복제 · 스냅숏 재동기)

factory f-20261023-213639-5880 의 카드 c9. 계약 9(factory run.json 의 `plan.contracts` "[9. 이중화 — c9, src/cluster]")와
PRD R7.1 · R7.2 를 구현한다. 쓰기 허용 경로: `apps/nvr-server/src/cluster/**`, `apps/nvr-server/tests/cluster/**`.

## 목표
- `src/cluster` → 정적 라이브러리 `nvrsrv_cluster`(nvrsrv_db · nvrsrv_api · httplib · asio), namespace `nvr::server::cluster`.
- `ClusterService(db, api, ClusterConfig)`: start/stop/isActive/epoch/nodes/on_role_change + 라우트 heartbeat · oplog · snapshot(비밀 헤더) · status · switchover(cluster.manage).
- 시험 `tests/cluster`(한 프로세스 안 노드 두 개, heartbeat_ms=200 · lease_ms=1000).
- 기준: `scripts/check.ps1` 통과.

## 진행
- [x] 계약 확인 — 계약 9 전문은 작업 목표에서 잘려 있어 `D:/workspace_cpp/nvr/.git/harness/factory/f-20261023-213639-5880/run.json` 의 `plan.contracts` 에서 읽었다(읽기만). 계약 5(Database · ApiServer · AuthService) 확인.
- [x] `cluster_service.h/.cpp` · `CMakeLists.txt`
- [x] 시험 9 case(`tests/cluster/cluster_test.cpp`) 통과
- [x] DECISIONS.md(9개)
- [x] 전체 `scripts/check.ps1` — 아래 "검증"
- 남은 일: 없음(이 카드 범위). 앱에 묶는 것은 c10.

## 코드 위치 · 구조(새로 온 사람용)
- `apps/nvr-server/src/cluster/cluster_service.h` · `.cpp` 하나뿐이다. include 는 `"cluster/cluster_service.h"`.
- 생성자: 피어 목록을 만들고 `api.setWriteGuard(isActive)` 를 걸고 라우트를 등록한다 → **ApiServer::start 전에** 만든다. 소멸자는 stop 하고 가드를 "항상 거절"로 바꾼다(라우트 · 가드가 this 를 쓰므로 ApiServer 를 먼저 멈춘다).
- `start()`: primary 는 active · epoch=max(저장값,1)(저장), 나머지는 standby · 저장 epoch. 첫 하트비트 라운드를 동기로 돌고 작업 스레드를 띄운다. stop 뒤 다시 start 할 수 있다(시험이 씀).
- 작업 스레드 `round()`(heartbeat_ms 마다, `work_mu_` 로 승격 · 전환과 한 줄):
  1. 모든 피어 `GET /api/v1/cluster/heartbeat`(X-NVR-Cluster-Secret). 피어 상태(node · media · role · epoch · oplog_seq)를 기억, 실패하면 role "unknown".
  2. 응답 가운데 epoch 가 가장 큰 active(같으면 node id 작은 쪽)를 고른다.
  3. 내가 active: 그쪽 epoch 가 크면(같으면 node id 가 작으면) 곧바로 standby 로(펜싱, epoch 를 받아 저장).
  4. standby 이고 active 가 보이면: 실패 0 · 마지막 active 시각 갱신 · epoch 따라 저장 → `replicateFrom`.
  5. active 가 안 보이고 요청이 하나라도 실패했으면 fails_++. `fails_ >= fail_threshold` 이고 마지막 active 뒤 lease_ms 가 지났고 증인이 보이면(archive 제외) epoch+1 로 승격.
- `replicateFrom(url, active_seq)`: active_seq < 내 seq(앞섬) · 차이 > resync_threshold(뒤처짐) · 내 마지막 항목 epoch 가 active 의 같은 seq 와 다름(갈라짐) · active oplog 가 내 다음 seq 부터 안 이어짐(구멍) → `GET snapshot` → `loadSnapshot` → 이미 본 큰 epoch 다시 저장. 아니면 `oplog?after=&limit=1000` 을 페이지마다 한 트랜잭션으로 applyReplicated. 지연(seq 차이) · 마지막 성공 시각 · 스냅숏 횟수 · 마지막 오류를 status 에 둔다. 로그 `cluster.resync`(reason: ahead|lag|diverged|gap).
- 증인: `tcp://h:p` 는 asio 연결(시간 제한 max(heartbeat_ms,100)), `http://…` 는 GET 응답이 오면(상태 코드 무관) 보임, 비었으면 안 보임(DECISIONS 2).
- 수동 전환 `POST /api/v1/cluster/switchover`(cluster.manage): active 가 standby 로 내려가고 피어에게 계약 밖 `POST /api/v1/cluster/promote`(비밀 헤더, 본문 = 내 하트비트 JSON) → 받은 쪽은 내 oplog 를 끝까지 당긴 뒤 epoch+1 로 승격. 아무도 안 받으면 같은 epoch 로 되돌아가고 409(DECISIONS 1). standby 에서 부르면 409.
- `GET /api/v1/cluster/status`(cluster.manage) = `status()`: {node, name, config_role, role, epoch, oplog_seq, url, media, witness, fail_count, replication{source, lag_seq, last_ok_us, snapshots, error}, peers[{url, node, media, role, epoch, oplog_seq, last_ok_us}]}.
- 하트비트 응답: {node, epoch, role, oplog_seq, lease_until(active 면 지금+lease_ms, 아니면 0), url, media}. oplog 응답: {entries, last_seq}(last_seq 를 먼저 읽는다), limit 1~10000(기본 1000).
- 비밀이 비어 있는 노드는 노드 사이 요청을 모두 401 로 거절한다.
- 역할 변화 로그 `cluster.role`(node · role · epoch · reason: fenced|follow|failover|switchover|switchover_failed).

## c10(app)에 넘길 것
- 순서: Database → AuthService → ApiServer → `ClusterService cs(db, api, cfg)`(라우트 등록) → `CoreDeps.cluster_nodes = [&]{ return cs.nodes(); }` → `api.start` → `cs.on_role_change = …`(start 전에) → `cs.start()` → `cs.isActive()` 로 처음 역할.
- 소멸: `api.stop()` → ClusterService → ApiServer → … → Database.
- 설정 매핑: cluster{role, peers, witness, secret, self_url, media_url} + node{id, name} → ClusterConfig.
- 이 카드 밖 파일을 고칠 필요는 없었다.

## 시험 목록(`nvrsrv_cluster_test`, 모두 TempDir · allocatePort)
- ReplicatesUpsertAndDelete: users · cameras upsert · 부분 upsert · delete 복제, oplog seq/epoch 일치, status 지연 0.
- ResyncsWithSnapshotWhenFarBehind: resync_threshold=5, B 를 stop 한 채 31건 → start → 스냅숏으로 맞춤(snapshots ≥ 1), 뒤이어 oplog 로 이어 받음.
- StandbyRejectsWrites: standby POST → 503 not_active, active 는 가드 통과(404).
- ClusterRoutesNeedSecret: heartbeat · oplog · snapshot · promote 의 틀린/없는 비밀 401, 하트비트 · oplog 필드.
- NodesReportRoles: 양쪽 nodes() 의 {id, url, media, role}, 피어가 죽으면 unknown.
- PromotesWhenActiveStopsAndWitnessVisible: 증인(asio TCP 리스너) 살아 있음 → A 정지 → B epoch 2 승격(임대 뒤), 가드 풀림, 새 쓰기 epoch 2, on_role_change.
- DoesNotPromoteWithoutWitness: 증인 포트에 아무도 없음 → 3초 지나도 standby · epoch 1 · 503.
- OldActiveStepsDownOnHigherEpoch: B 승격 뒤 꺼진 A 의 DB 에 epoch 1 쓰기를 남기고 다시 띄움 → start 직후 이미 standby · epoch 2, 갈라짐(diverged) 스냅숏으로 그 쓰기를 버리고 B 의 쓰기를 받음.
- ManualSwitchover: status 401/200, switchover → A standby · B active epoch 2 · 직전 쓰기 보존, standby 에서 다시 → 409, A 가 B 를 따라감.

## 검증(이 세션에서 돌린 명령과 결과)
- 변경 전 기준: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, `100% tests passed, 0 tests failed out of 232`(DISABLED 2개 Not Run, 이전부터).
- `cmake --build build/check --config Release --target nvrsrv_cluster_test` → 오류 · `warning C` 0건.
- `build/check/bin/Release/nvrsrv_cluster_test.exe` → `[  PASSED  ] 9 tests.`(11.3초). 로그로 Resync 시험은 reason "lag", OldActive 시험은 "diverged" 경로를 탄 것을 확인.
- `--gtest_repeat=3` → 3번 모두 `[  PASSED  ] 9 tests.`
- 병렬: `ctest --test-dir build/check -C Release -R "ClusterTest|ApiTest|DatabaseTest|Auth" -j 16 --repeat until-fail:2` → `100% tests passed, 0 tests failed out of 46`.
- 전체 검사(변경 뒤): `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, `100% tests passed, 0 tests failed out of 241`(ClusterTest 9개 포함, DISABLED 보조 2개는 이전부터 Not Run), 빌드 로그 `warning C` 0건.
