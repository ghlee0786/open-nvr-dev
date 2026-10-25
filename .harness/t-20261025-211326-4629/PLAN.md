# PLAN — H1-b 임대 · 자기 펜싱 · 시작은 Standby · force-active (factory f-20261025-175150-8545 카드 c2)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) H1 의 나머지를 PRD R7.1 · R7.2 · R7.3 · R7.9 · R7.10(1~5) 대로.
c1(증인 `WitnessService` · `WitnessClient`)은 이미 들어와 있다. 완료 = `scripts/check.ps1` 종료 코드 0.

## 이번 작업(t-20261025-211326-4629) — 재시도
앞 시도(t-20261025-192834-155d, 커밋 ba5c25a)는 통합 브랜치에 합친 뒤 검사에서 "1 개 실패"(이름은 기록에 잘림)로
되돌려졌다(5f7e12a). 이번에는:
- `git diff 47a8245 e49be6c -- . ':!.harness'` 를 `git apply` 로 그대로 다시 적용했다(내용 변경 없음). 아래 "진행" ·
  "결정"(DECISIONS.md 1~11 은 앞 시도에서 그대로 옮김)은 앞 시도의 기록이다.
- 실패 원인을 찾으려고 전체 검사와 cluster 시험 반복을 돌렸다(결과는 "검증 — 이번 세션"). 실패한 시험은 이 카드 밖의
  부하 의존 흔들림이었다(`RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus` — nvr-client UI, 0xc0000005 충돌,
  혼자 돌리면 통과). cluster 쪽 시험은 부하(-j 6, 3 회 반복)에서도 모두 통과해 코드는 고치지 않았다.

## 검증 — 이번 세션
- `scripts/check.ps1` 1 회째 → exit 8: 빌드는 성공, ctest 의 gtest 시험 찾기(`nvrcore_test.exe`, 제한 5 초)가 시간 초과.
  2 회째 → exit 8: 같은 원인(`nvr_client_e2e_test.exe` 찾기 시간 초과). 새로 만든 exe 의 첫 실행이 기계 부하(동시에 도는
  다른 factory 들)로 느렸던 것 — 찾기 결과는 한 번 성공하면 캐시되어 3 회째에는 없어졌다.
- 3 회째 → exit 8, 1004 개 중 1 개 실패: `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`(SEH 0xc0000005).
  cluster 관련 34 개(`ClusterConfig.*` 4 · `ClusterTest.*` 18 · `WitnessTest.*` 9(c1) · `Failover.*` 3)는 모두 통과.
- `ctest --test-dir build/check -C Release -R RegionGroupTest --repeat until-fail:3` → 12/12 통과(혼자 돌리면 흔들리지 않음).
- `ctest --test-dir build/check -C Release -R "^(ClusterTest|ClusterConfig|WitnessTest|Failover)\." --repeat until-fail:3 -j 6`
  → 34/34 통과(각 3 회).
- 결론: 남은 실패는 이 카드의 경로(cluster · server.cpp · config · main.cpp) 밖의 클라이언트 UI 시험이며 부하에서만 흔들린다.
  합칠 때 검사가 다시 걸리면 그 시험을 다시 돌려 볼 것.

## 진행
- [x] `cluster/cluster_config.{h,cpp}` — `parseClusterConfig`(role member|witness|archive · priority · auto_failback ·
      fenced_media_grace_s · lease_ms · heartbeat_ms · grace_ms · cold_start_wait_ms · 옛 primary/standby 별칭 + 경고 ·
      tcp:// 증인 거부). `app/config.h` 의 cluster 구조체를 `cluster::ClusterSettings` 로, `app/config.cpp` 는 한 줄 호출.
- [x] `cluster/cluster_service.{h,cpp}` 다시 씀
  - `enum class State {Standby, Candidate, Active, Fenced, Syncing}` · `stateName` · `state()` · `holdsLease()`
    (`isActive()` 는 옛 이름으로 남김 — DECISIONS 6) · `on_state_change(State)` · `on_audit(AuditEvent)`.
  - `start()` 언제나 standby(단일 구성만 Active — DECISIONS 1), 첫 바퀴는 돌고 돌아온다.
  - Active 바퀴: 피어(`POST /api/v1/cluster/lease`) · 증인(`WitnessClient::renew`)에 `std::async` 병렬 갱신,
    표가 오는 대로 `lease_deadline = 보낸 시각(monotonic) + L`. `holdsLease()` 는 부를 때마다 마감을 본다 → 마감 지나면
    쓰기 가드가 곧바로 닫히고 바퀴가 `fenced` 로 바꾼다. 더 큰 epoch(거절 응답 · 피어 하트비트) → standby.
    같은 epoch active · 피어의 `split_brain_epoch` → 둘 다 fenced + `cluster.split_brain_detected`(DECISIONS 4).
  - 수동(standby · candidate · fenced) 바퀴: Active 피어를 따르고 oplog 복제(기존 `replicateFrom` 그대로). 못 보면
    `fails_` +1, 3회 → candidate → 0.5초(`acquire_retry_ms`)마다 증인 acquire. 자기 표(다른 노드에게 한 약속)가 남아
    있으면 시도하지 않는다. 찬 시동: 시작 뒤 `cold_start_wait_ms` 동안 피어를 기다리고, 보이면 (epoch, seq, priority,
    node) 큰 쪽만 시도(DECISIONS 2). fenced 는 투표자에 닿는 대로 재시도, 다른 holder 를 들으면 standby.
  - `promote()` 는 증인 응답 epoch 를 쓰고 `epoch_history`(0031) · 자기 표 · 감사 `cluster.acquire`.
  - `POST /api/v1/cluster/lease`(Standby 의 표, `cluster_state` 의 `lease.holder` · `lease.epoch` 영속, DECISIONS 3).
    transfer 를 받아 `to == 나` 면 승격(수동 전환 ④).
  - `switchover()`: ① 쓰기 정지(`writes_paused_`) ② 피어 하트비트 oplog_seq ≥ 마지막 seq 를 최대 10초 기다림
    (그동안 작업 스레드가 계속 갱신) — 넘으면 취소 · 쓰기 재개 ③ standby 로 먼저 내려온 뒤 증인 transfer → 피어 transfer.
    실패하면 standby 로 남는다(같은 epoch 로 안 돌아감).
  - `/cluster/promote` 삭제. 하트비트 본문 `{node, state, epoch, oplog_seq, acked_seq, lease_remaining_ms,
    split_brain_epoch, versions, recording_digest, camera_sessions, priority, url, media}`.
  - 암호 모듈: `kc_get_state() != APPROVED` 가 `crypto_fail_ms`(60초) 넘으면 갱신 · 획득을 멈춘다(`crypto_ok` 로 시험 주입).
  - force-active 요청(`cluster_state` 의 `cluster.force`)을 바퀴마다 보고 적용 → 임대 없이 Active(forced) + 감사.
- [x] `cluster/versions.{h,cpp}` — `{sw: PROJECT_VERSION, schema: MAX(schema_migrations.id), proto: "1.0"}`
      (`src/cluster/CMakeLists.txt` 에 `NVR_SW_VERSION` 정의, asio 의존 제거 · kcrypto 추가).
- [x] `cluster/force_active.{h,cpp}` + `app/main.cpp` 분기 `nvr-server cluster force-active --reason "…"`
      (0 성공 · 1 DB 오류 · 2 사유 없음/잘못된 인자. Windows 는 사유를 넓은 문자 명령줄에서 UTF-8 로 — CP949 argv 가
      JSON 직렬화에서 깨졌다). 감사는 서버가 적용할 때(DECISIONS 5).
- [x] `cluster/witness_node.{h,cpp}` — `role == witness` 면 `runServer` 가 `runWitness` 만(증인 라우트 + health, DECISIONS 8).
- [x] `db/migrations/0031_cluster_lease.sql` — `epoch_history` 표(복제 등록은 c3, DECISIONS 9).
- [x] `app/server.cpp` 최소 줄: witness 분기 · ClusterConfig 시간 값 · `on_state_change` · `on_audit` · fenced 도 녹화 유지 ·
      로그의 role → state.
- [x] 시험 `tests/cluster/cluster_test.cpp`(프로세스 안 증인 + 노드 사이 · 노드→증인 끊기용 Gate 중계) ·
      `tests/cluster/cluster_config_test.cpp` · `tests/integration/cluster_test.cpp`(role=witness nvr-server 프로세스).
- [x] PRD R7.1 · R7.2 · R7.9 · 설정 파일 줄 갱신.
- [x] `scripts/check.ps1` — 결과는 아래 "검증".

## 시험 ↔ R7.10
| R7.10 | 시험 |
|---|---|
| 1 시작은 standby · 찬 시동 하나만 epoch+1 | `ClusterTest.StartsStandbyAndColdStartElectsExactlyOne`, 통합 `Failover.*`(startAll 이 A 기동 직후 standby 확인) |
| 2 A 정지 → B 가 L+Δ 뒤 epoch+1 | `ClusterTest.PromotesWhenActiveStopsAndWitnessVisible`(증인 status 의 남은 약속 ≤ 승격까지 걸린 시간), 통합 `Failover.ReplicatesToStandbyAndPromotesWhenWitnessIsVisible` |
| 3 A–B 링크만 끊김 → Active 하나 | `ClusterTest.LinkCutKeepsExactlyOneActive`(임대 4배 동안) |
| 4 증인 정지 → A 유지 / 증인+B 정지 → L 안에 fenced | `ClusterTest.WitnessDownKeepsActiveAndLosingBothVotersFences` |
| 5 A 격리 → 쓰기 L 안에 503 | `ClusterTest.IsolatedActiveRejectsWritesWithinLease`(로그인 · 티켓은 DECISIONS 7) |
| 증인 없이 승격 안 함 | `ClusterTest.DoesNotPromoteWithoutWitness`, 통합 `Failover.StandbyDoesNotPromoteWithoutWitness` |
| 전환 실패 → standby | `ClusterTest.FailedSwitchoverLeavesStandbyAndNeverReturnsToSameEpoch` |
| 그 밖 | `ManualSwitchover` · `OldActiveStepsDownOnHigherEpoch` · `SplitBrainFencesBothAndWitnessPicksOne` · `ForceActiveWhenPeerAndWitnessAreGone` · `CryptoFailureReleasesLease` · `LeaseVoteRejectsBadRequests` · 통합 `Failover.ForceActiveCommandPromotesLoneNode` |

## 검증(이 세션에서 돌린 명령)
- 바뀌기 전 기준선: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 986 개 중 2 개 실패(이미 있던 것):
  `RtspClientUdp.StreamsOverUdp`(mediamtx UDP 기동 실패) · `EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate`
  (`--port-base` 대역에서 뜨지 않음 — 본 체크아웃의 서비스가 같은 대역을 쓰는 듯). 내 변경과 무관.
- `cmake --build build/check --config Release --target nvr-server nvrsrv_cluster_test nvr_server_integration_test`
- (개발 중) `nvrsrv_cluster_test.exe` · `nvr_server_integration_test.exe --gtest_filter=Failover.*` 를 직접 돌려 모두 통과했다.
  작업 중 더해진 지시로 이후로는 시험 exe 를 직접 돌리지 않는다 — Qt · FFmpeg DLL 경로가 없으면 Windows 오류 창이 떠 멈춘다.
  하나만 돌릴 때는 `ctest --test-dir build/check -C Release -R <이름>`, 전체는 `scripts/check.ps1`(PATH · QT_QPA_PLATFORM 을 맞춘다).
- 첫 `check.ps1` 실행(바뀐 뒤)은 세션이 끊겨 337/1004 에서 멈췄다(그때까지 실패 없음). 다시 돌렸다.
- 바뀐 뒤 `scripts/check.ps1` → 이번 세션의 "검증 — 이번 세션" 참고.

## 알게 된 것
- Windows 에서 닫힌 localhost 포트로의 connect 는 거절까지 약 2초 걸린다 — 갱신을 모두 기다린 뒤 마감을 늘리면, 죽은
  증인을 기다리는 동안 이미 받은 피어 표의 마감이 지나 버렸다. 그래서 표가 오는 대로 마감을 늘린다(`extend`).
- 시험의 `Node` 는 내렸다 다시 띄우므로 상태 변화 횟수를 `up()` 마다 0 으로 돌린다.
- Windows 의 narrow argv 는 CP949 라 한글 사유가 `nlohmann::json::dump()` 에서 invalid UTF-8 예외가 났다.

## 남은 일(이 카드 밖)
- DECISIONS 7: Media `fenced_media_grace_s` 뒤 닫기 · 티켓 · 로그인 503 · 보존 용량 보호만 — media · api · record 영역의 훅이 필요.
- `epoch_history` 복제 등록(c3), `recording_digest` · `camera_sessions` 채우기(H5 · R20.2), versions 호환 판정(H6).
- `resync_threshold` 삭제 · oplog 확장은 H2(c3).
