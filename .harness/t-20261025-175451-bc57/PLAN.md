# PLAN — t-20261025-175451-bc57 · factory f-20261025-175150-8545 카드 c1 "H1-a 증인 서비스 · WitnessClient"

## 목표
작업 목록 H1 의 증인 부분: `apps/nvr-server/src/cluster/witness_service.{h,cpp}` 에 `WitnessService`(라우트
`POST /api/v1/witness/lease` · `POST /api/v1/witness/hold` · `GET /api/v1/witness/holds`, witness.db synchronous=FULL,
CAS 는 COMMIT 뒤 응답, epoch_history 별도 보관)와 `WitnessClient`(acquire · renew · transfer · release · hold · holds,
짧은 타임아웃, reachable 구분). ClusterService 는 고치지 않는다(c2 가 붙인다). 완료 = `scripts/check.ps1` 종료 코드 0.

## 관련 코드 위치
- `apps/nvr-server/src/cluster/witness_service.h` — `WitnessConfig{db_path, secret, lease_ms=5000, grace_ms=1000}`, `WitnessService`, `WitnessClient` 와 응답 구조체(`WitnessLease` · `WitnessHoldReply` · `WitnessHolds` · `WitnessHold`).
- `apps/nvr-server/src/cluster/witness_service.cpp` — SQLite 직접 사용(Stmt 도우미는 `auth/audit_log.cpp` 와 같은 모양). 표 `lease`(id=1) · `epoch_history` · `holds(PK epoch, seq)`.
- `apps/nvr-server/src/cluster/CMakeLists.txt` — DEPS 에 `unofficial::sqlite3::sqlite3` 추가.
- `apps/nvr-server/tests/cluster/witness_test.cpp` — 시험 9개. `nvr_server_test` 가 `*_test.cpp` 를 glob 해 `nvrsrv_cluster_test` 에 자동 포함(`tests/cluster/CMakeLists.txt` 는 주석만).
- PRD `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` R7.9 — "증인 라우트 본문" 항목 추가(본문 모양 · 규칙 · 재시작 · hold 거절).

## 규칙 요약(구현)
- renew · release · transfer: `holder == node && epoch_seen == epoch` 일 때만.
- acquire: 약속이 비었거나 만료(증인 `nvr::monotonicUs` 기준, 받은 시각 + L + Δ)이고 `epoch_seen >= epoch` → `max+1`, 이력 기록.
- transfer: `to` 에게 epoch+1, 이력 reason 기본 `switchover`.
- 모든 기록 변경은 `BEGIN IMMEDIATE … COMMIT` 뒤에만 메모리 상태 반영 · 응답.
- 재시작: holder 가 있으면 시작 시각부터 L + Δ 동안 유효로 본다.
- hold: 현재 holder · 같은 epoch 만 `stored:true`.

## 진행
- [x] 계약 · PRD · 기존 cluster 코드 · 시험 관례 조사
- [x] witness_service.h/.cpp 작성
- [x] witness_test.cpp 작성(빈 임대 acquire · 보유 중 거절 · holder 만 renew · 만료 뒤 획득 · 되돌아가지 않음 · transfer · 재시작 영속 · hold · 401/400 · unreachable)
- [x] PRD R7.9 갱신, DECISIONS.md
- [x] nvrsrv_cluster_test 빌드 · 실행
- [~] scripts/check.ps1 — 종료 코드 8. 실패 1건은 이 변경과 무관한 클라이언트 시험(아래)

## 검증 기록
- 빌드: check.ps1 의 구성 부분 + `cmake --build build/check --config Release --target nvrsrv_cluster_test` → 성공(경고는 기존 시험과 같은 deprecated ApiServer(auth) 생성자뿐).
- `build/check/bin/Release/nvrsrv_cluster_test.exe --gtest_filter=Witness*` → 9개 모두 PASSED(4.4초).
- 같은 명령 `--gtest_repeat=10` → 10회 모두 `[  PASSED  ] 9 tests.`
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 986개 중 2개 실패, EXIT=8:
  - `EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate` — 다시 돌리니 통과(부하 때 흔들림, 이 변경과 무관).
  - `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`(apps/nvr-client/tests/screens_region_group) — 혼자 다시 돌려도 매번
    `SEH exception 0xc0000005`. 이 시험 실행 파일은 nvr-server 쪽에서 `nvr_test_support` 만 링크하고(vcxproj 확인) 이 카드가
    고친 파일(cluster · PRD)과 닿지 않는다. 이 카드의 맡은 경로 밖이라 고치지 않았다 — 기존 실패로 본다.
- ctest 로 `Witness|Cluster` 묶음(23개, 기존 ClusterTest · Failover 포함) 다시 → RegionGroupTest 를 뺀 전부 통과.

## 남은 일 · 다음 카드에 넘길 것
- c2: ClusterService 의 `witnessVisible()` 를 `WitnessClient` 로 바꾸고, `cluster.role: witness` 일 때 `app/server.cpp` 에서 `WitnessService` 를 등록(7444 리스너 — T3).
- c3: ReplicationGate 가 `WitnessClient::hold` 의 `stored` 를 본다. 새 Active 는 `holds(after)` 로 가져와 재적용.
