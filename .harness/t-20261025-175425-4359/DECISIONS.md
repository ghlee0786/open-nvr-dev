# 결정 기록 — c5 S13 저장소 · 이벤트 저장 · 암호 키 / S14 이중화 상태

## 1. 서버에 없는 저장소 · 키 API 를 어떻게 다루나
- options: (가) 서버(apps/nvr-server)에 PRD 계약대로 엔드포인트를 만든다 · (나) 클라이언트는 PRD 계약대로 부르고, 서버에 없으면(404 · 405 · 501) 그 구역만 "서버 준비 중"으로 보인다 · (다) 가짜 데이터로 채운다
- chosen: (나)
- why: 이 카드가 고칠 수 있는 경로는 apps/nvr-client/src/screens/storage_cluster · 시험 · E2E 시나리오뿐이다(apps/nvr-server/** 금지). 공용 규칙(ui/kit/feature_probe · screen_state)이 "가짜 데이터 없음 · 실제 호출 결과로 판정"을 정해 두었다. pattern: reuse · follow-recommended.
- effect: 실서버 E2E(s13-storage)에서 볼륨 · 이벤트 저장 대상 · 암호 모듈 · 키 구역은 server_pending 으로 보인다. 서버 카드가 아래 엔드포인트를 더하면 클라이언트는 고치지 않고 바로 채워진다. 가짜 서버 시험(tests/screens_storage_cluster)이 그 모양으로 모든 흐름을 확인한다.
  서버에 필요한 것(PRD R12.2 · R12.5 계약 그대로 + 아래 3 의 보충):
  - `GET /api/v1/storage/volumes` → `[{id, path, role, state, state_us, max_use_pct, reserve_gb, capacity_bytes, used_bytes, node?}]`
  - `POST /api/v1/storage/volumes/{id}/drain {reason}` (PRD 그대로)
  - `GET /api/v1/storage/event-targets` → `[{id, name?, kind: local|remote, path|url, state: ok|retrying|down, cameras?, today_clips?, today_bytes?, queued, queued_bytes, last_ok_us, buffer_bytes, buffer_max_bytes}]`
  - `GET /api/v1/system/crypto` · `POST …/selftest {password}` · `POST …/reinit {password, reason}` (PRD R12.5 그대로)
  - `GET /api/v1/keys` · `PUT /api/v1/keys/kek {password, reason}` · `POST /api/v1/keys/backup {password}` (PRD R12.5 그대로)

## 2. PRD 에 없는 동작 3개의 계약(볼륨 추가 · 목록에서 빼기 · 원격 대상 다시 시도)
- options: (가) 화면에서 뺀다 · (나) PRD 의 이름 규칙에 맞춰 최소 계약을 정해 부른다
- chosen: (나) `POST /api/v1/storage/volumes {path, role, max_use_pct, reserve_gb}` · `DELETE /api/v1/storage/volumes/{id}` 본문 `{reason}` · `POST /api/v1/storage/event-targets/{id}/retry`
- why: 설계 S13-01 은 [볼륨 추가] 와 제거 방식 "쓰기만 멈춤 / 목록에서 빼기", S13-03 은 [다시 시도] 를 요구한다. PRD R12.2 표에는 GET/PUT · drain · undrain 만 있다. pattern: broad(요청과 이어진 일은 빠짐없이).
- effect: PRD R12.2 표에 이 세 줄을 더해야 한다(문서 카드 몫 — 이 카드는 docs/** 를 고치지 않는다). 서버가 다른 모양을 고르면 storage_page.cpp 의 kVolumes · kTargets 호출 세 곳만 바꾼다.

## 3. S14 의 이력 · 배치 · 증인 도달 · 전환 진행은 어디서 받나
- options: (가) 엔드포인트를 따로 만든다(`GET /cluster/history` …) · (나) PRD 의 `GET /cluster/status` 응답에 선택 필드로 둔다
- chosen: (나) `history[{at_us, kind: failover|switchover|force, mode?, from, to, epoch, detect_ms, resume_ms, gap_cameras, gap_avg_ms, cause}]` · `placement{failover, dual, edge_backfill, session_over}` · `witness_reach{<노드 이름>: bool}` · `switching{to, rec_done, rec_total, relogin_done, relogin_total}` · `independent{since_us}` · 노드/피어의 `cameras · live_relay · cpu_pct · lease_remaining_ms · heartbeat_rtt_ms · can_promote`
- why: 설계 S14-01~05 가 모두 `GET /cluster/status` 하나를 서버 열로 적었고, 화면은 이미 1초마다 그것을 읽는다. 지금 서버의 status 모양(node · role · epoch · oplog_seq · witness · replication · peers)은 그대로 읽는다. pattern: follow-recommended.
- effect: 필드가 없으면 그 구역 머리에 "▲ 서버 준비 중"(S14-02/04/05-pending)이 보인다. 서버가 필드를 더하면 클라이언트는 그대로 채운다.

## 4. 수동 전환 요청 본문
- options: (가) 빈 본문(지금 서버) · (나) `{mode: overlap|immediate, reason, to}`
- chosen: (나)
- why: 설계 S14-06 은 방식 · 사유(필수) · 확인을 요구하고, 사유는 감사 기록(`cluster.switchover`)에 남아야 한다. 지금 서버는 본문을 무시하므로 함께 보내도 깨지지 않는다.
- effect: 서버가 mode · reason 을 읽게 되면 그대로 쓰인다.

## 5. 보존 기간 단축을 위험 동작으로 볼까
- options: (가) 일반 저장 · (나) 보존 일수를 줄이는 변경이 하나라도 있으면 DangerConfirm(영향 · 사유 · '보존 단축' 입력)
- chosen: (나). 사전/사후 녹화 · 대상 변경 · 보존 늘리기는 확인 없이 저장
- why: 공통 규칙 "위험 동작"에 '파기'가 있다 — 보존을 줄이면 다음 보존 작업(1분)에서 지난 녹화가 지워지고 그날 DEK 가 파기되어 되돌릴 수 없다(PRD R2.6). 사유는 `retention.change` 감사에 실린다(지금 서버는 모르는 키를 무시).
- effect: storage_page.cpp `askSave()` 의 조건 한 곳.

## 6. 카메라별 보존 정책의 권한 · 저장 경로
- options: (가) storage.manage 로 새 API · (나) 기존 `PUT /api/v1/cameras/{id}/recording`(camera.manage)
- chosen: (나)
- why: PRD R6 의 recording 설정(retention_days · pre_event_s · post_event_s · event_storage)이 카메라에 있고, 서버에 이미 있는 경로다(실서버 E2E 에서 실제로 동작). pattern: reuse.
- effect: 보존 정책 칸은 camera.manage 가 없으면 비활성 + "권한: camera.manage 필요"(볼륨 · 대상은 storage.manage, 암호 · 키는 system.config).

## 7. 파기 기록(S13-06) · 패스프레이즈 변경 2단계 · 시험 복호화는 이번에 넣지 않음
- options: (가) 넣는다 · (나) 목표 문장 범위(볼륨 · 보존 정책 · 이벤트 저장 · 암호 키 목록 · 회전 · 내보내기 금지 안내)만 한다
- chosen: (나)
- why: 파기 기록의 서버 출처는 감사(`GET /audit?action=crypto.shred`, audit.view = 감사자 전용)뿐이라 storage.manage 화면에서 읽을 수 없다. 설계 S13-05 의 "패스프레이즈 변경 두 노드 준비 확인"은 PRD R12.5 의 `PUT /keys/kek`(KEK 회전 · 재개 가능)와 모양이 달라 PRD 계약(회전)을 따랐다. 시험 복호화(`crypto.restore_drill`)는 PRD 상 서버 로컬 콘솔 동작이다.
- effect: 필요하면 S13 오른쪽 열에 카드 하나를 더하면 된다(storage_keys.cpp).

## 8. 다른 화면 모듈의 작은 부품을 쓰나
- options: (가) camera_settings/settings_widgets · health/health_widgets 의 카드 · 칩 · 색조를 쓴다 · (나) 같은 것을 이 모듈에 다시 만든다
- chosen: (가)
- why: S12(roles) · S22 가 이미 같은 방식으로 쓴다(관례). 공통 규칙의 "다른 화면 모듈의 코드를 직접 부르지 않는다"는 화면 동작(위젯 · 의도) 호출을 막는 것이고, 칠하기 도우미 재사용은 앞 카드들이 받아들인 관례다. pattern: reuse.
- effect: 그 부품을 ui/kit 으로 옮기는 카드가 생기면 include 만 바꾼다.

## 9. 설정 페이지 묶음 이름
- options: "보안" · "시스템" · "저장소"
- chosen: 둘 다 "시스템"
- why: 와이어프레임 Storage.dc.html 의 설정 메뉴가 저장소 · 이중화를 "시스템" 묶음에 둔다.
- effect: install.cpp 의 문자열 두 곳.

## 10. e2e 프리셋이 VS 2022 생성기를 고정해 이 PC 에서 구성이 안 됨
- options: (가) E2E 를 건너뛴다 · (나) CMakePresets.json · scripts/e2e.ps1 을 고친다 · (다) 같은 캐시 값으로 VS 2026 생성기를 써서 build/e2e 를 직접 구성하고 `e2e.ps1 -NoBuild` 로 돌린다
- chosen: (다)
- why: (나)는 이 카드의 소유 경로 밖이다. (다)는 프리셋과 같은 옵션(NVR_PRESET=e2e · NVR_E2E_DRIVER=ON · NVR_BUILD_TESTS=OFF)이고 check.ps1 도 VS 2026 을 고른다. pattern: verify.
- effect: scripts/e2e.ps1 이 check.ps1 처럼 생성기를 고르게(또는 NVR_CMAKE_GENERATOR 를 따르게) 고치면 `-NoBuild` 없이 돈다 — 스크립트 담당 카드 몫.
