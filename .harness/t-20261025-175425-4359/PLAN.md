# PLAN — c5: S13 저장소 · 이벤트 저장 · 암호 키 / S14 이중화 상태

## 목표
설계 문서 S13 · S14(docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md 의 "S13 저장소 · 키" · "S14 이중화")와
wireframes/Storage.dc.html · Cluster.dc.html 대로 `apps/nvr-client/src/screens/storage_cluster` 에 설정 페이지
`storage`(objectName `S13`) · `cluster`(objectName `S14`)를 `addSettingsPage` 로 만든다. 권한 없음 = 비활성 + 툴팁, 저장 실패 상태,
서버 전환 중 잠김, 위험 동작(영향 · 사유 · 2차 확인). 시험은 tests/screens_storage_cluster(가짜 서버 · 조건 대기), E2E 는 s13-* · s14-*.

## 고칠 수 있는 곳(하네스 제한)
`apps/nvr-client/src/screens/storage_cluster/**` · `apps/nvr-client/tests/screens_storage_cluster/**` ·
`apps/nvr-client/e2e/scenarios/s13-*.json` · `s14-*.json` · 이 폴더. 서버 · 공용 파일은 읽기만(DECISIONS.md 1 · 2 · 3 에 서버 쪽 필요 사항).

## 코드 위치
| 파일 | 내용 |
|---|---|
| `src/screens/storage_cluster/install.cpp` | `installStorageCluster` — 설정 페이지 storage · cluster 등록(묶음 "시스템"), notice → 주 창 알림 |
| `storage_cluster_logic.h/.cpp` | 순수 계산: JSON 읽기 · 볼륨 · 사용률 · 마지막 녹화 볼륨 · 크기 표기 · 보존 예측(부족 비율) · 노드 목록 · 복제 지연 · 전환 이력 |
| `storage_cluster_widgets.h/.cpp` | 고정 폭 글꼴 · 값 칸 · "서버 준비 중" 표시 · 레이아웃 비우기 · 실패 문장 · 이름/값 줄 |
| `storage_page.h/.cpp` | S13 왼쪽 열 + 공통: 머리줄(저장 상태 · 되돌리기 · 저장) · 저장 실패 띠 · 서버 전환 중 띠 · S13-01 볼륨(추가 · 제거) · S13-02 보존 정책 · 예측(보존 일수 · 사전/사후 · 이벤트 저장 대상 · 평균 · 예상) · S13-03 이벤트 저장 대상(다시 시도) · 상태 판정 |
| `storage_keys.cpp` | S13 오른쪽 열: S13-04 암호 모듈(자가시험 · ERROR 면 재초기화) · S13-05 키(KEK 목록 · DEK · 보관 · 백업 · 내보내기 금지 안내 · KEK 회전 위험 확인 · 키 백업) |
| `cluster_page.h/.cpp` | S14: 머리줄(epoch · 보기 전용 · 수동 전환) · S14-07 띠(전환 중 · 독립 운영) · S14-01 노드 · S14-03 복제 · S14-05 이력 · S14-02 증인 · S14-04 배치 · S14-08 이 PC 연결 · 1초 갱신 · S14-06 수동 전환 위험 확인 |
| `tests/screens_storage_cluster/*` | 계산 시험 · S13 화면 시험 · S14 화면 시험 + 설치 시험 · 로그인/전환 도우미(session_fixture.h) |
| `e2e/scenarios/s13-storage.json` · `s14-cluster.json` | 실서버로 페이지 열기 · 상태 확인 · 캔버스 S13/S14 와 비교 |

## 서버 계약(클라이언트가 부르는 것)
- S13: `GET /api/v1/storage/volumes` · `POST …/volumes` · `POST …/volumes/{id}/drain {reason}` · `DELETE …/volumes/{id} {reason}` ·
  `GET /api/v1/cameras` · `GET /cameras/{id}/diagnostics`(실측 비트레이트) · `PUT /cameras/{id}/recording {retention_days, pre_event_s, post_event_s, event_storage, reason?}` ·
  `GET /api/v1/storage/event-targets` · `POST …/event-targets/{id}/retry` · `GET /api/v1/system/crypto` · `POST …/selftest {password}` · `POST …/reinit {password, reason}` ·
  `GET /api/v1/keys` · `PUT /keys/kek {password, reason}` · `POST /keys/backup {password}`.
  지금 실서버에 있는 것은 cameras · diagnostics · recording 뿐 — 나머지 구역은 "서버 준비 중"(가짜 데이터 없음).
- S14: `GET /api/v1/cluster/status`(1초마다, 보이는 동안) · `POST /api/v1/cluster/switchover {mode, reason, to}`. 지금 서버의 status 모양을 그대로 읽고, PRD 추가 필드(history · placement · witness_reach · switching · independent · 노드 부하)는 있을 때만.

## 요소 ID(objectName)
- S13: `S13` · `S13-head` · `S13-status`(saveState: saved|dirty|saving|failed|locked|readonly) · `S13-save` · `S13-revert` · `S13-notice` · `S13-failed`(-text · -retry · -discard) · `S13-switching`
  · `S13-01`(-state · -add · -msg · -vol-<id> · -path-<id> · -bar-<id> · -used-<id> · -state-<id> · -remove-<id>) · 추가 창 `S13-01-add-dialog`(-path · -role · -max · -reserve · -ok · -cancel · -error) · 제거 창 `S13-01-remove`(-mode-drain · -mode-detach)
  · `S13-02`(-state · -total[shortfall] · -name-<cam> · -avg-<cam> · -days-<cam> · -pre-<cam> · -post-<cam> · -target-<cam> · -est-<cam>[estimate: ok|short|unknown]) · 보존 단축 창 `S13-02-danger`
  · `S13-03`(-state · -target-<id>[targetState] · -state-<id> · -retry-<id> · -msg)
  · `S13-04`(-state-box · -state[cryptoState] · -module · -selftest · -note · -run · -msg) · 창 `S13-04-selftest` · `S13-04-reinit`(-password · -reason · -ok · -cancel)
  · `S13-05`(-state · -kek · -list · -dek · -store · -backup · -noexport · -job[jobState] · -msg · -rotate · -backup-run) · 창 `S13-05-rotate-dialog`(+ `S13-05-rotate-password`) · `S13-05-backup-dialog`
- S14: `S14` · `S14-head` · `S14-epoch` · `S14-ro` · `S14-06`(수동 전환 버튼) · `S14-07`[mode: none|switching|independent](-text) · `S14-state`
  · `S14-01`(-node-<i> · -name-<i> · -role-<i>[role] · -url-<i> · -detail-<i> · -single) · `S14-03`[lagState: ok|warn|single] · `S14-05`(-pending · -row-<i> · -kind-<i> · -gap-<i> · -empty)
  · `S14-02`(-text · -pending) · `S14-04`(-text · -pending) · `S14-08-text` · `S14-msg` · 창 `S14-06-dialog`(-overlap · -immediate · -estimate)

## 진행
- [x] 설계 · 와이어프레임 · PRD 계약 · 서버 구현 범위 확인(서버에는 cluster/status · switchover · cameras/recording 만 있음)
- [x] 계산 모듈 + 시험
- [x] S13 화면(볼륨 · 보존 정책 · 이벤트 저장 대상 · 암호 모듈 · 키) + 시험
- [x] S14 화면 + 시험 + 설치 시험
- [x] E2E 시나리오 s13-storage · s14-cluster
- [x] 빌드 · 시험 통과 확인(아래 "검증")
- [x] scripts/check.ps1 전체
- [x] 헤디드 E2E 두 시나리오(s13-storage · s14-cluster) 통과 · 캔버스 비교 이미지 확인

## 검증(명령과 결과)
- 기준선(변경 전, 이 카드 파일 없이 구성된 build/check): `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` →
  977건 중 2건 실패(`MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets` · `RtspClientUdp.StreamsOverUdp`) — 이 카드와 무관한 네트워크 시험.
- 이 카드 시험만: build/check 를 다시 구성(glob)하고 `cmake --build build/check --config Release --target nvr_client_screens_storage_cluster_test`
  → 실행 파일을 QT_QPA_PLATFORM=offscreen 으로 3회 연속 34/34 통과, 4개 동시 실행(부하)도 4 × 34/34 통과.
  (처음 실행에서 1건 실패: 보이는 레이아웃에 더한 위젯은 다음 이벤트 루프에서 보인다(Qt 지연 show) — 시험을 조건 대기로 고쳤다.)
- 변경 후 전체: `scripts/check.ps1` → 1011건 중 1건 실패(`RtspClientUdp.StreamsOverUdp`, 기준선에서도 실패) · 이 카드 시험 34건 포함 나머지 모두 통과. 기준선보다 나빠지지 않음.
- hex 금지: `grep -nE '#[0-9a-fA-F]{3,8}' apps/nvr-client/src/screens/storage_cluster/*` → 없음.
- 헤디드 E2E: e2e 프리셋은 생성기를 "Visual Studio 17 2022" 로 고정해 이 PC(VS 2026 만 있음)에서 구성이 실패한다(scripts/e2e.ps1 · CMakePresets.json 은 이 카드가 고칠 수 없음).
  그래서 `cmake --fresh -S . -B build/e2e -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=… -DNVR_EDITION=dev -DNVR_PRESET=e2e -DNVR_BUILD_TESTS=OFF -DNVR_E2E_DRIVER=ON` 로 구성 · 빌드한 뒤
  `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s1[34]-*.json"` →
  s13-storage 통과(18/18, 7초) · s14-cluster 통과(18/18, 4.3초), 서버 · 카메라는 스크립트가 정리. 비교 이미지 `data/e2e/compare/s13-storage-S13.png` · `s14-cluster-S14.png`:
  실서버에서 S13 은 보존 정책 · 예측(카메라 10대 · 실측 비트레이트)이 채워지고 볼륨 · 이벤트 저장 대상 · 암호 모듈 · 키는 "서버 준비 중",
  S14 는 단일 노드 ACTIVE · 대기 노드 없음 · 증인 없음 · 전환 이력/녹화 배치 "서버 준비 중" · 수동 전환 비활성.
- 참고: 처음 따로 만든 build/sc(이 카드 대상만 짓던 빌드 폴더, vcpkg 잠금 대기로 중단)는 소유 경로 밖이라 지우지 못했다(.gitignore 대상).

## 남은 일 · 이유
- 캔버스와의 차이: 서버가 볼륨 · 대상 · 암호 · 키 · 이력 · 배치를 아직 주지 않아 그 구역은 자리표시 대신 "서버 준비 중" 카드다. 노드 이름이 없으면 노드 id(지금 서버는 UUID)를 그대로 보여 카드에서 잘린다 — 서버 status 에 name 이 오면 해결.
- 서버 엔드포인트(DECISIONS 1 · 2 · 3)는 서버 카드 몫. 들어오면 클라이언트는 고치지 않고 채워진다.
- S13-06 파기 기록 · 패스프레이즈 2단계 · 시험 복호화는 범위 밖(DECISIONS 7).
