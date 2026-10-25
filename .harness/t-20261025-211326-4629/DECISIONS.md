# 결정 기록 — t-20261025-192834-155d (factory f-20261025-175150-8545 카드 c2, H1-b)

## 1. 단일 구성(피어 · 증인 없음)을 어떻게 다룰까
- options: ① peers · witness 가 모두 비면 임대 없이 언제나 Active ② "언제나 standby" 를 그대로 적용(단일 노드는 영영 Active 가 못 됨) ③ role 이 없을 때만 단일
- chosen: ① (`role != archive && peers.empty() && witness.empty()`)
- why: 통합 시험 · 운영의 단일 노드가 모두 cluster 절 없이 뜬다. ② 는 단일 노드가 쓰기를 못 받는다. 작업 목록 U 카드도 "단일 구성은 의존 없음" 이다. (pattern: follow-recommended)
- effect: `ClusterService::single_`. R21.5 의 "단일 구성에서는 `/cluster/*` 를 등록하지 않는다" 는 이 카드 밖이라 라우트는 그대로 등록된다. 바꾸려면 생성자의 `single_` 식만 고친다. PRD R7.1 에 적었다.

## 2. 찬 시동이 끝난 뒤에도 (epoch, seq, priority) 로 한쪽만 시도할까
- options: ① 시작 뒤 cold_start_wait_ms 동안만 큰 쪽만 시도, 그 뒤엔 둘 다 시도(증인 CAS 가 하나만 받음) ② 언제나 큰 쪽만 시도
- chosen: ①
- why: ② 는 큰 쪽이 증인에 닿지 않을 때(예: 전환 실패 뒤 A→증인 링크만 끊김) 작은 쪽까지 영영 막는다. 안전은 증인 CAS 가 지킨다. (pattern: follow-recommended)
- effect: `shouldAcquire()`. PRD R7.2 "찬 시동" 에 적었다.

## 3. Standby 의 표가 새 Active 를 언제 받아들일까
- options: ① 기록 `{holder, epoch}` 가 같을 때만(문자 그대로) ② ① + "요청 epoch 가 기록보다 크고 다른 노드에게 한 약속이 남아 있지 않으면" 새 기록으로 받아들임
- chosen: ②
- why: ① 이면 찬 시동 · 장애 조치로 증인에게서 임대를 얻은 Active 가 Standby 의 표를 영영 못 얻어, 증인이 죽으면 곧바로 격리된다(R7.10-4 "증인 정지 → A 는 Active 유지" 가 깨진다). 더 큰 epoch 는 증인 CAS · 이전 · 강제 승격으로만 생긴다. (pattern: follow-recommended)
- effect: `leaseVote()`. PRD R7.2 갱신 항목 · R7.9 표에 적었다.

## 4. 분할 뇌(같은 epoch Active 둘)를 "둘 다" 격리하는 방법
- options: ① 각자 피어 하트비트에서 같은 epoch active 를 볼 때만 ② ① + 하트비트에 `split_brain_epoch` 를 실어 상대가 먼저 내려가도 같은 epoch 면 함께 격리
- chosen: ②
- why: ① 은 먼저 본 쪽이 fenced 가 되면 상대 하트비트에는 더 이상 active 가 보이지 않아 한쪽만 내려온다(실제로 시험에서 확인). 목표는 "둘 다 fenced". (pattern: follow-recommended)
- effect: 하트비트 필드 하나 추가(PRD R7.9 표 갱신). Active 가 되면 0 으로 지운다.

## 5. force-active 의 감사를 누가 남길까
- options: ① CLI 가 KEK 를 열어 audit.db 에 직접 ② CLI 는 nvr.db 에 epoch + 1 · epoch_history(force) · 강제 요청(`cluster_state` 의 `cluster.force`)만 남기고, 서버가 그 요청을 적용할 때 `cluster.force_active` 감사
- chosen: ②
- why: 감사 키를 푸는 코드(`loadAuditKey` · `openKeyStore`)는 server.cpp 의 익명 이름공간에 있고 server.h 는 이 카드의 경로 밖이라 공유할 수 없다(복사는 중복). 게다가 도는 서버가 강제 요청을 알아야 실제로 Active 가 된다 — 같은 길로 감사를 남기면 된다. (pattern: reuse)
- effect: CLI 는 KEK 가 필요 없다(main.cpp 에서 kc_init · 패스프레이즈 앞에서 끝난다). 서버가 다시 뜨지 않으면 감사 행이 남지 않는다 — 텍스트 로그 `cluster.force_active_requested` 는 남는다. 바꾸려면 server.h 에 감사 키를 여는 함수를 내보내고 forceActive 에 AuditLog 를 넘긴다. PRD R7.2 에 적었다.

## 6. 기존 `isActive()` 를 지울까
- options: ① 지우고 `state()` · `holdsLease()` 만 ② `holdsLease()` 의 옛 이름으로 남김
- chosen: ②
- why: `api/routes_system.cpp` · `api/routes_auth.cpp` 가 `isActive()` 를 부르는데 이 카드의 경로 밖이다. 뜻은 "임대를 가진 Active" 로 바꿨다(health 의 role 도 그 뜻). (pattern: follow-recommended)
- effect: H3(c4) 가 로그인 · 재개를 Active 로 묶을 때 `holdsLease()` 로 바꾸면 지울 수 있다.

## 7. fenced 처리 중 이 카드의 경로로는 할 수 없는 것(다른 곳의 변경이 필요)
- options: ① server.cpp 에서 우회(media.stop · storage 건너뛰기 등) ② 경로 안에서 되는 것만 하고 필요한 변경을 기록
- chosen: ② — 된 것: ONVIF 조사 · 기동 점검 · admin 시드는 `isActive()`(= 임대)일 때만(fenced 면 멈춤), 녹화는 fenced 에서도 계속(`recordingAllowed`), 설정 쓰기 503 `not_active`(쓰기 가드 = 임대 · 전환 중 정지). 규칙 엔진은 아직 서버에 없다.
- why: `MediaServer` 는 다시 열 수 없고(io.stop 뒤 start 가 돌지 않음) 열린 세션을 닫는 훅도 없다 — media.stop 으로 우회하면 fenced → standby 로 돌아와도 Media 가 영영 닫힌다. 티켓 발급(`GET .../media-endpoint`)과 로그인은 쓰기 가드(GET 외 · `/auth/*` 제외)에 걸리지 않는다. `StorageManager::enforce` 는 기간 만료와 용량 보호를 나눠 부를 수 없다.
- effect: 필요한 변경(다른 카드 · 영역):
  - `media/media_server.{h,cpp}`: 새 연결 거절 스위치와 `closeAll("node_fenced")` — server.cpp 의 `on_state_change` 처리에서 fenced 가 `cfg.cluster.fenced_media_grace_s`(설정은 이미 읽는다) 동안 이어지면 부른다.
  - `media/endpoint_routes.cpp` · `api/api_server.cpp`(또는 auth): 티켓 발급 · 로그인 · 재개를 `holdsLease()` 가 아니면 503 `not_active`(H3 · c4 의 "로그인은 Active 만" 과 같은 자리). R7.10-5 의 로그인 · 티켓 부분은 그때 시험을 더한다 — 이 카드는 쓰기 503 을 L 안에서 확인한다.
  - `record/storage_manager.{h,cpp}`: `enforce(now, capacity_only)` — fenced 동안은 용량 보호만. 지금은 그대로 둘 다 한다(녹화가 디스크 부족으로 멈추지 않는 쪽을 골랐다).
  - `heartbeat.recording_digest` · `camera_sessions` 는 빈 값이다 — 녹화 이중화(H5) · 세션 예산(R20.2)이 채운다.

## 8. 증인 nvr-server 가 상태 조회(health)에 무엇을 답할까
- options: ① 등록하지 않음(404) ② 노드 비밀(X-NVR-Cluster-Secret)이 있으면 200 `{status, role:"witness"}`, 없으면 401
- chosen: ②
- why: 통합 시험 틀(`server_env`, 고치지 않는다)은 토큰 없는 health 의 401 로 기동을 판정한다. 증인에는 사용자가 없어 로그인 기반 인증을 쓸 수 없다. 운영 감시에도 쓸 수 있다. (pattern: reuse)
- effect: `cluster/witness_node.cpp`. PRD R7.1 에 적었다.

## 9. epoch_history 를 복제 대상에 넣을까
- options: ① 이 카드에서 database.cpp 의 kReplicated 에 추가 ② 표만 0031 로 만들고 로컬 쓰기, 복제 등록은 H2(c3)
- chosen: ②
- why: `db/database.cpp` 는 이 카드의 경로 밖이고, 복제 목록 · class 표(R7.4)는 H2 의 일이다.
- effect: 지금은 각 노드가 자기가 승격한 epoch 만 적는다(증인에도 같은 이력이 있다). c3 가 `kReplicated` 에 `epoch_history` 를 더하면 된다 — `recordEpoch()` 는 `exec` 로 쓰므로 그때 `upsert` 로 바꾸면 oplog 에 남는다.

## 10. 옛 tcp:// 증인 설정을 받을까
- options: ① 받고 무시 ② 거부(설정 오류)
- chosen: ②
- why: 연결만 보던 옛 증인은 임대 표를 줄 수 없다 — 받으면 자동 승격이 조용히 안 되는 구성이 된다. 설치기는 role · witness 를 쓰지 않는다(확인함). (pattern: follow-recommended)
- effect: `parseClusterConfig` 가 http(s):// 가 아니면 runtime_error.

## 11. (작업 중 더해진 지시) 시험 exe 를 직접 돌리지 않는다 — 이미 직접 돌린 시험은 어떻게 다시 확인할까
- options: ① 직접 돌린 결과를 그대로 근거로 둔다 ② 이후 확인은 모두 `scripts/check.ps1`(PATH · QT_QPA_PLATFORM 을 맞춘다) 또는 `ctest --test-dir build/check -C Release -R <이름>` 으로만 한다
- chosen: ②
- why: 지시가 그렇게 정했다. 앞서 직접 돌린 `nvrsrv_cluster_test.exe` · `nvr_server_integration_test.exe` 는 Qt 를 링크하지 않아 창이 뜨지 않았지만, 근거는 ctest 를 거친 실행으로 바꾼다. (pattern: verify)
- effect: PLAN.md 의 "검증" 에 ctest 경로의 결과를 적는다.

## 12. (재시도) 통합 검사의 "1 개 실패" 를 어떻게 다룰까
- options: ① 앞 시도 코드를 그대로 다시 적용하고 실패 원인을 실측으로 확인 ② 원인을 모른 채 cluster 시험의 시간 여유를 미리 늘림
- chosen: ①
- why: 실패한 시험 이름이 기록에서 잘렸다. 다시 돌려 보니 실패는 이 카드 밖의 nvr-client UI 시험(`RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`, 부하에서만 충돌)이었고, cluster 시험 34 개는 -j 6 · 3 회 반복에서도 통과했다. 근거 없이 시험을 바꾸지 않는다. (pattern: verify)
- effect: 코드는 앞 시도(ba5c25a)와 같다. 합칠 때 같은 클라이언트 시험이 또 흔들리면 그 영역(nvr-client)의 일로 넘긴다.
