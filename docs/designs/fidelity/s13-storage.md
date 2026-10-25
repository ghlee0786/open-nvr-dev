# S13 저장소 · 키 / S14 이중화 — 대조 기록

## 1. 기준
- 보드: Storage.dc.html(S13 저장소 · 이벤트 저장 · 암호 키) · Cluster.dc.html(S14 이중화 상태) · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: 설계 문서 "S13 저장소 · 키" · "S14 이중화" 표 · 공통 규칙(화면 상태 · 권한 · 위험 동작 · 시각 표기 · 색과 의미) · 디자인 시스템 4 · 5 · 11절 · PRD R1.2 · R1.5 · R2.6 · R7 · R12.5
- 클라이언트: 가지 cs/s13-storage · `apps/nvr-client/src/screens/storage_cluster`
- 그림: `tests/screens_storage_cluster/storage_cluster_grab_test.cpp`(offscreen · 주 창 1440×900 · 와이어프레임과 같은 가짜 데이터 · `NVR_TEST_GRAB_DIR` 이면 PNG, 글꼴은 `QT_QPA_FONTDIR=C:\Windows\Fonts`) → `scripts/e2e-compare.ps1 -Board S13|S14 [-State '<JSON>']`(같은 PowerShell 안에서 `&` 로 불러 한글 `-State` 도 넘긴다)

## 2. 요소 대조표

### S13 저장소 · 키
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S13 머리줄 | 설정 › 저장소 · 키 · 노드 고르기 | 있음 | 같음(제목 왼쪽 · 노드 seg 오른쪽) | 36(도구줄) | "설정 ›"(tx3 12) + 제목 600 | tb · ln · seg bg/ln2 · 고른 것 acb/act | ● Active · ● Standby · ○ 꺼짐 | 제목 옆 | 고침 | 전에는 보존 정책 저장/되돌리기 · 상태 칩이 있었다(와이어프레임에 없음 — S10-06 · S10-08 이 맡음) |
| S13 노드 띠 | ○ NODE-B 연결 안 됨 · 마지막 값 · [이중화 보기] | 있음 | 같음(머리줄 아래 전체 폭) | 패딩 8 | 굵게(rect) + 마지막 값 시각 | bb · bl · rect | ○ + 글자 | — | 고침(새) | 본문은 불투명 0.6(흐림). [이중화 보기] → settings.open cluster. KEK 2단계 [다시 확인]으로 B 가 돌아오면 띠가 걷힌다 |
| S13-01 | 볼륨 | 있음 | 같음(왼쪽 위 전체 폭) | 행: 경로 150 · 막대 10 · 상태 190 | 경로 mono 500 + "역할 · RAID 설명"(서버가 raid 를 주면 — "녹화 · RAID6 8×6TB") 또는 "역할 · 용량" · "25.9 / 36 TB · 72%"(mono) | pn · ln · 막대 rs/ac(85% 넘으면 ev)/상한선 tx | ● 정상 · ▲ 오래된 것부터 삭제 중 · ○ 대기 · 고장 시 자동 전환 · ○ 알 수 없음 | 머리 오른쪽 끝 | 고침 | 머리줄 표 · "상한 95%" 글 대신 막대 위 세로선. 제거는 아이콘 버튼(✕ — 4절) |
| S13-01 제거 | 볼륨 제거 대화 상자 | 있음 | 같음 | 480 | 제목 "볼륨 제거 · 경로(mono)" · ▲ 영향 칩 · 방식 · 사유 · 경로 입력 · 실패 글 | pn · ln3 · wb/wl/evt · 제거 = danger | ▲ 영향 · ✕ 제거 실패 | 버튼 줄 왼쪽 | 고침 | 서버가 받아야 닫힌다. 실패면 창 · 사유 · 경로 · 방식 유지 + 다시 누름 |
| S13-02 | 보존 예측 | 있음 | 같음(아래 왼쪽 칸) | 표 4열 · 줄 위 ln | 카메라 · 평균(mono) · 설정 · 예상 · 합계 줄(tx3 12) | okt · evt | ✓ n일 · ▲ n일 · 부족 | 오른쪽 끝 | 고침 | 볼륨별 계산(카메라는 볼륨 하나에 고정 — PRD R2.6) — 꽉 찬 볼륨의 카메라만 ▲. 그림: ✓ 34일 · ▲ 26일 · ✓ 34일(캔버스 ✓ 34 · ▲ 26 · ✓ 41 — 정문 · 로비가 같은 볼륨이라 같은 일수, 4절) |
| S13-03 | 이벤트 저장 대상 | 있음 | 같음(아래 오른쪽 칸) | 상자 패딩 8×10 | 이름 600 + 경로 mono · 상태 · 마지막 성공 · 버퍼 | 상자 ln(정상) · wl(재시도) · okt · evt | ✓ 정상 · ▲ 재시도 중 · ✕ 연결 안 됨 | 오른쪽 끝 | 고침 | [다시 시도] 작은 고스트 |
| S13-04 | 암호 모듈 | 있음 | 같음(오른쪽 열 360) | — | 모듈 · 자가시험 · 스위트 · 처리량 · [자가시험 실행] 왼쪽 | okt · rect | ● APPROVED(머리 오른쪽) · ✕ ERROR | 오른쪽 끝 | 고침 | 스위트 · 처리량 · 시동/수동 구분 새로 |
| S13-05 | 키 | 있음 | 같음 | — | KEK(mono) · 두 노드 · DEK "1,440개 · 오늘 48 생성" · 보관 · 백업 | okt · evt | ✓ 두 노드 일치 · ▲ NODE-B 확인 불가 · ▲ n일 지남 · ▲ 만듦 · 시험 복호화 전 · ▲ 옛 KEK 백업 · ✓ 시험 복호화 통과 | 오른쪽 끝 | 고침 | 버튼 [KEK 교체] [키 백업] 왼쪽(4절). bkMake 뒤 카드가 바로 "▲ 만듦 · 시험 복호화 전"(Storage-backup-2-after.png), passApply 뒤 확인 상태에서 빠짐(Storage-pass-3-after.png), recheckB 뒤 "✓ 두 노드 일치"(Storage-pass-recheck-after.png) |
| S13-05 대화 상자 | KEK 교체 3단계 · 키 백업 2단계 | 있음 | 같음 | 480 · 단계 칩 20 | 1 입력 · 2 노드 준비 · 3 적용 / 만들기 → 파일 · SHA-256 · 확인 | 칩 acb/ac/act · okt · bb/bl · okb/ok | ✓ 준비됨 · ✕ 응답 없음 · ✕ 적용 안 함 · ✓ 적용됨 · ▲ 새로 만들기 필요 | 버튼 줄 왼쪽 | 고침(새) | 입력 칸은 계약대로(4절). 2 · 3 단계(입력 칸 없음)는 창이 초점을 가져 닫기(✕)에 초점 고리가 없다 |
| S13-06 | 파기 기록 | 있음 | 같음(오른쪽 열 맨 아래) | mono 12 | "시각 · 대상 날(YYYY-MM-DD) · n대 · n 파일 · DEK n" · ▲ 용량 선삭제 | tx2 · 선삭제 줄 전체 evt | ▲ | 오른쪽 끝 | 고침(새) | 선삭제 줄 색을 페이지 규칙 `QLabel[shred="early"]` 로 — 시험이 칠해진 글자색(evt)을 본다. GET /api/v1/storage/shred-log(4절) |
| 설정 목록 | 왼쪽 메뉴 | 있음 | 다름 | — | — | — | — | — | 남김 | 공용 부품 — MainWindow 설정 목록(4절) |

### S14 이중화
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시 | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S14 머리줄 | 이중화 · epoch · [유지보수 모드] [수동 전환…] · 보기 전용 칩 | 있음 | 같음 | 36 | 제목 15 600 · epoch mono tx3 "epoch 7 · 임대 5초 · 갱신 1초" / "epoch 7 → 8" | tb | — | 제목 옆 | 고침 | [유지보수 모드]는 정상 상태에서 켜짐(와이어프레임) — 확인 창 · POST /api/v1/cluster/maintenance(4절) |
| S14-07 | 전환 중 · 독립 운영 띠 | 있음 | 같음 | 패딩 8×16 | "↻ NODE-B 로 전환 중…" + 진행 / "▲ 독립 운영 모드" + 응답 없음 시간 + 칩 4개 | 전환 acb/ac/act · 독립 wb/wl/evt · 칩 ok/bad | ↻ · ▲ · ✓ · ✕ | 띠 오른쪽 끝 | 고침 | 전에는 한 줄 주의 띠 |
| S14-01 | 노드 상자 | 있음 | 같음(A · 가운데 · B) | 테두리 2 · 모서리 8 | 이름 15 600 · 역할 · 주소 mono · 관리 · 녹화 · 부하 · 임대/승격 | Active ok/okb · Standby ac/sel · 독립 운영 ev/wb | ● ACTIVE · ○ STANDBY · ✓ · ✕ | 카드 오른쪽 끝 | 고침 | 전에는 고정 폭 300 · 한 덩어리 글 |
| S14-03 | 설정 복제 | 있음 | 같음(가운데 180) | mono 11 | "◀ 하트비트 1초 ▶" · 왕복 · 실패 · "seq a / b · 지연" | tx3 · evt | ▲ 10초 넘으면 · 복제 멈춤 | "설정 복제 ▶" 옆 | 고침 | |
| S14-02 | 증인 | 있음 | 같음(노드 카드 안 점선 줄) | 점선 ln3 | 주소 mono · 이름 · ✓ A 도달 · ✓ B 도달 | okt | ✓ · ✕ | 제목 옆 | 고침 | 전에는 오른쪽 카드 |
| 보관 노드 줄 | archive-01 · 업로드 대기 | 있음 | 같음 | — | 이름 · 주소 · ▲ 업로드 대기 n | evt | ▲ | — | 고침(새) | status.archive(4절) |
| S14-05 | 전환 이력 | 있음 | 같음 | 머리 아래 선 · 줄 선 | 시각(mono · YYYY-MM-DD) · 종류 · epoch · 감지 → 재개(겹침 n초) · 녹화 공백 · 원인 | okt · evt | ✓ 0초 · ▲ n대 · 평균 | 머리 오른쪽 끝 | 고침 | 시각은 공통 규칙 형식(4절) |
| S14-04 | 녹화 배치 | 있음 | 같음(오른쪽 340) | 값 오른쪽 맞춤 mono | 장애 조치 · 이중 녹화 · 이름 · 엣지 백필 · 세션 한도 초과 | okt | ✓ 0 · ▲ n | 머리 오른쪽 끝 | 고침 | |
| S14-08 | 이 PC 연결 | 있음 | 같음 | — | 연결 "NODE-A · TLS"(https) / "NODE-A · 평문(개발)"(http) · 재개 자격 · 노드 목록(mono) | okt | ✓ 유효 | 머리 오른쪽 끝 | 다름(그림) | 글은 연결 주소의 scheme 로 정한다(sessionLinkText — 시험 SessionLinkTextShowsTls). 대조 그림의 가짜 서버는 평문 http 라 그림은 "평문(개발)" — 4절 |
| S14-06 | 수동 전환 대화 상자 | 있음 | 같음 | 520 | 제목 "수동 전환 A → B" · 방식 seg · 예상 표 · 안내 · "사유 (필수)"(* 를 겹쳐 달지 않음) · 확인 체크 · 실패 글 · [취소](고스트) [전환 시작] | pn · seg acb/act · okt · evt | ✓ 0초 · ▲ 1.5~2.5초 · ▲ 최대 3초 | 버튼 줄 왼쪽 | 고침 | 방식을 바꿔도 확인 체크 유지(와이어프레임). 서버가 받아야 닫히고 실패면 입력 유지 |
| S14-06 유지보수 | 유지보수 모드 확인 창 | 있음(새) | — | 520 | 제목 "유지보수 모드 · NODE-B" · ▲ 영향 칩 · 안내 · 사유(필수) · [취소] [유지보수 시작] / 켜져 있으면 "유지보수 끝내기" | wb/wl/evt | ▲ 자동 장애 조치 멈춤 · ▲ 서버 준비 중 | 버튼 줄 왼쪽 | 고침(새) | 캔버스에는 버튼만 있다(창은 위험 동작 규칙대로 더함) |
| 예시 상태 seg | 정상 · 독립 운영 · 보기 전용 | 없음 | — | — | — | — | — | — | 남김 | 캔버스만의 시연 장치 — 클라이언트는 서버 상태로 띠를 보인다(4절) |

## 3. 화면 상태 대조표
| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 불러오는 중 | 구역마다 ScreenState.showLoading | 같음 | 같음 | 카드마다 자리표시(공용 ScreenState 글 카드) |
| 빈 상태 | 볼륨 없음([볼륨 추가]) · 카메라 없음 · 대상 없음 · 파기 기록 없음 · S14 단일 노드 | 같음 | 고침 | 원인 + 다음 행동 |
| 오류 | 연결 실패면 직전 값 흐리게 + 다시 시도(공용 띠) · 노드 연결 안 됨 띠(S13) | 같음 | 고침 | Storage-node-b-after.png |
| 권한 없음 | 403 → 그 구역 권한 없음 카드 · 권한 없는 버튼은 비활성 + "권한: … 필요" · S14 보기 전용 칩 | 같음 | 같음 | 시험 WithoutPermission… · WithoutClusterManageIsReadOnly |
| 서버 전환 중 | S13 주의 띠 + 변경 잠김 · S14 ↻ 띠 + 조작 잠김 · epoch 7 → 8 | 같음 | 고침 | Cluster-run-after.png |
| 저장 실패 | 대화 상자가 닫히지 않고 입력 · 단계 유지 + 다시 누름 — 볼륨 추가 · 볼륨 제거 · KEK 적용 · 키 백업 · 수동 전환 · 유지보수 | 같음 | 고침 | 시험 AddVolumeFailureKeepsDialog · RemoveVolumeFailureKeepsDialogAndInput · KekChangeWaitsForBothNodesAndRecheck · StartRunShowsSwitchingBannerUntilAnswer · MaintenanceModeDialogPendingThenOnAndOff |
| 독립 운영(S14) | status.independent | 같음 | 고침 | Cluster-indep-after.png |
| 서버 준비 중 | 404 · 405 · 501 → 그 구역만(유지보수 · 시험 복호화는 창 안에) | — | 같음 | 실서버 E2E s13-storage |

## 4. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| S13-05 | 버튼 글 "패스프레이즈 변경" → "KEK 교체", 1단계 입력은 현재 · 새 패스프레이즈 대신 사유 + 내 비밀번호(재인증) | PRD R1.5 — 운영 모드에는 KEK 패스프레이즈가 없고(KWK = DPAPI · systemd-creds) 계약은 `PUT /keys/kek {password, reason}`. 설계 문서 S13-05 의 글과 다르다 — 설계 문서를 PRD 에 맞게 고치는 일은 문서 담당에 요청. 단계(1 입력 · 2 노드 준비 · 3 적용) · 실패 시 "✕ 적용 안 함" · 3단계의 키 백업 안내는 그대로 |
| S13-05 | 3단계의 "설정 파일 ✓ NODE-A · NODE-B 갱신" → "에스크로 ▲ 서버 콘솔에서 내보내기 필요" | PRD R1.5 — 새 KEK 에스크로는 로컬 콘솔에서만 · 응답 state escrow_required. 설정 파일 갱신을 알리는 응답 필드가 계약에 없다 |
| S13-05 키 백업 | 봉인 비밀번호 두 칸 → 내 비밀번호(재인증) 한 칸, 저장 위치는 "서버 백업 폴더" 하나 | PRD `POST /keys/backup {password}` · 백업 안의 키는 KEK 로 감싼 값(봉인 비밀번호 없음). 다른 위치는 서버 계약 추가 필요 |
| S13-05 시험 복호화 | `POST /api/v1/keys/backup/verify {name, password}` → `{ok, camera_name, segment_us}` 로 부른다. 없으면 "▲ 서버 준비 중" | 서버 계약에 없음 — 서버 카드에 추가 요청 |
| S13-05 두 노드 일치 | `GET /keys` 의 `kek_match`(있을 때만). 없으면 피어가 꺼졌을 때 "▲ 확인 불가"만, 피어가 살아 있으면 빈칸 + 툴팁("서버 계약 추가 필요") | 서버 계약 추가 필요(kek_match). 대조 그림 · 시험의 가짜 서버는 계약에 넣을 모양으로 kek_match 를 준다 |
| S13-05 백업 줄 | 옛 KEK 백업(지금 KEK 보다 먼저 만든 것)은 "▲ 날짜 · 옛 KEK 백업 · 새로 만들기 필요"(90일 넘으면 "n일 지남") | 와이어프레임 passApply 의 backedUp · tested = false 를 서버 자료로 나타낸 것 |
| S13-05 보관 | "서비스 설정 파일 · 관리자 ACL" → "DPAPI(머신 범위) · 서비스 계정만 읽기" | PRD R1.5 kwk_provider |
| S13-06 | `GET /api/v1/storage/shred-log` → `[{at_us, day, cameras, files, deks, reason: retention · volume_full, camera_name, hours}]` · 대상 날도 YYYY-MM-DD | 감사 조회는 감사자 전용(관리자 403) — 날짜별로 묶은 파기 목록 엔드포인트를 서버 계약에 추가 필요. 날 표기는 공통 규칙(캔버스 "09-22") |
| S13-01 | 휴지통 → ✕ 아이콘, [＋ 볼륨 추가] 의 + 는 글자 | 공용 부품 — res/icons 에 trash · plus 아이콘 없음(공용 카드에 요청) |
| S13-01 | 역할 줄 RAID 설명 · 상태 "쓰기 n MB/s" · pruning · 노드 · queued · cameras(배정) | 볼륨의 raid · write_bps · pruning · node · queued · cameras 는 있을 때만 읽는다(서버 계약 추가 필요). 그림의 D:\rec 쓰기 속도는 34일이 나오는 값(11.6 MB/s — 캔버스 31 MB/s 는 예시라 예측 34일과 맞지 않는다) |
| S13-02 | 예상 일수 숫자(캔버스 ✓ 34 · ▲ 26 · ✓ 41 → 그림 ✓ 34 · ▲ 26 · ✓ 34) | 볼륨별 계산: 예상 = 설정 × 그 볼륨의 쓸 수 있는 용량 / 그 볼륨 필요량(실측 쓰기 속도가 더 크면 그것). 같은 볼륨의 카메라는 오래된 것부터 함께 지우므로 같은 일수다 — 캔버스의 41일은 예시. 배정을 모르면 녹화 볼륨 전체를 함께 쓴다고 본다. 이중화면 Active 노드의 볼륨만 센다 |
| S13-04 | "자가시험 실행"이 바로 돌지 않고 재인증 창 | PRD `POST /system/crypto/selftest {password}` |
| S13 · S14 | 시각 "10-23 14:32:10" → "2026-10-23 14:32:10" | 공통 규칙 "시각 표기" YYYY-MM-DD HH:MM:SS |
| 카드 `?` | 와이어프레임은 제목 바로 옆, 클라이언트는 머리줄 오른쪽 끝 | 디자인 시스템 11절 — 모든 화면 같은 자리(WCAG 3.2.6) |
| S14-06 | 사유 칸이 비어 있다(캔버스는 예시 값) · 시작은 사유 + 체크 둘 다 | 공통 규칙 위험 동작(사유 필수) |
| S14-06 startRun | 캔버스는 누르자마자 창을 닫고 띠를 보인다. 클라이언트는 띠(↻ · epoch 7 → 8)는 바로 보이고, 창은 서버가 받은 뒤 닫는다 | 공통 규칙 "저장 실패(변경 유지 + 다시 시도)" — 실패하면 방식 · 사유 · 확인을 다시 넣지 않게 |
| S14 유지보수 모드 | `POST /api/v1/cluster/maintenance {enable, node, reason}`(이름을 정해 부름) — 서버가 404 · 405 · 501 이면 창 안에 "▲ 서버 준비 중". 켜져 있는지는 status.maintenance | 서버 계약에 유지보수 API 가 없다 — 서버 카드에 추가 요청 |
| S14 보기 전용 | 캔버스는 버튼을 숨기고 칩만, 클라이언트는 버튼 비활성 + 툴팁 + 칩 | 공통 규칙 "권한" — 숨기지 않는다 |
| S14 예시 상태 seg(v.pick) | 만들지 않음 | 캔버스 시연 장치(정상 · 독립 운영 · 보기 전용을 손으로 바꿈). 클라이언트는 서버 상태(switching · independent)와 권한으로 같은 모양을 보인다 — 실제 화면에 가짜 상태 스위치를 두지 않는다 |
| S14-08 연결 | 그림은 "NODE-A · 평문(개발)"(캔버스 "NODE-A · TLS") | 대조 그림의 가짜 서버(FakeHttpServer)는 평문 http 다. https 면 "TLS"(시험 SessionLinkTextShowsTls). TLS 가짜 서버로 그리려면 이 시험 대상에 nvrtls_testing(시험 PKI)을 링크해야 한다 — 공용 CMake 요청 |
| S14-08 | "✓ 유효 · 11시간 남음" → "✓ 유효 · 메모리에만" | 로그인 응답에 재개 자격 만료가 없다(dto.LoginResponse) |
| S14 | 노드 부하 · 이중 녹화 수 · 하트비트 실패 · witness_name · archive · clients · placement.session_limited · gop_long · history.overlap_ms · lease_ms · maintenance | 있을 때만 읽는다 — 서버 계약 추가 필요 |
| 공통 | AppBar 제목 · 배지 값 · 설정 목록(카메라 설정 · 역할 · 권한 · 단축키 없음) · 왼쪽/오른쪽 도크 자리 · 상태 표시줄 | 공용 부품 — AppBar · MainWindow(이 카드에서 고치지 않음) |

## 5. 전후 이미지
- 전: img/storage_cluster/Storage-base-before.png · Cluster-base-before.png · Cluster-dialog-before.png
- 후: img/storage_cluster/Storage-base-after.png · Storage-node-b-after.png · Storage-vol-dialog-after.png · Storage-pass-1-after.png · Storage-pass-2-after.png · Storage-pass-recheck-after.png(새 — nodeBUp) · Storage-pass-3-after.png(새 — passApply) · Storage-backup-2-after.png · Cluster-base-after.png · Cluster-dialog-after.png · Cluster-run-after.png · Cluster-indep-after.png
- 캔버스 상태(-State): vol-dialog `{"dlg":"vol","vol":{"path":"G:\\spare","impact":"녹화 없음 · 자동 전환 대상이 사라짐"}}` · pass-1/2 `{"dlg":"pass","passStep":1|2}` · pass-recheck `{"dlg":"pass","passStep":2,"nodeBUp":true}` · pass-3 `{"dlg":"pass","passStep":3,"nodeBUp":true}` · backup-2 `{"dlg":"backup","bkStep":2,"backedUp":true}` · node-b `{"node":"B"}` · Cluster dialog `{"dlg":true}` · run `{"run":true}` · indep `{"view":"indep"}`

## 6. 핸들러 대조(DCLogic)

### Storage.dc.html — onClick 22개
| # | 바인딩(자리) | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| 1 | n.pick | node = k | `S13-node-<i>` → setNode — 볼륨 목록 · 노드 띠 · 흐림 | 됨 | NodePickSwitchesVolumesAndShowsDownBand |
| 2 | v.remove | dlg = vol | `S13-01-remove-<id>` → askRemoveVolume(`S13-01-remove`) | 됨 | RemoveVolumeDialogNeedsReasonAndPath |
| 3 | runSelftest | 자가시험 줄 "… 수동 · KAT" | `S13-04-run` → 재인증 → POST selftest → "통과 · 시각 수동 · KAT n" | 됨(재인증 더함) | SelftestRunMarksManual |
| 4 | openPass | dlg = pass, step 1 | `S13-05-pass` → askChangeKek(step 1) | 됨 | KekChangeThreeStepsThenBackup |
| 5 | openBackup(키 카드) | dlg = backup, bk 1, tested = false | `S13-05-backup-run` → askBackup(step 1) | 됨 | BackupMakeThenTestDecrypt |
| 6 | closeDlg(패스 ✕) | dlg = null | `S13-05-pass-close` | 됨 | KekChangeWaitsForBothNodesAndRecheck |
| 7 | closeDlg(패스 1 취소) | dlg = null | `S13-05-pass-cancel-1` | 됨 | 같음 |
| 8 | passNext | step 2 | `S13-05-pass-next` → 2 + 노드 확인(GET /cluster/status) · 창이 초점 | 됨 | KekChangeThreeStepsThenBackup · KekChangeWaitsForBothNodesAndRecheck(초점) |
| 9 | closeDlg(2 실패 취소) | dlg = null | `S13-05-pass-cancel-2`(실패 · 준비 공용) | 됨 | KekChangeWaitsForBothNodesAndRecheck |
| 10 | recheckB | nodeBUp = true(화면 전체) | `S13-05-pass-recheck` → 창의 노드 표 + 화면의 cluster_ · 노드 고르기 · KEK 두 노드 줄 · 연결 안 됨 띠 · 보존 예측, 볼륨 · 키 다시 읽음 | 됨 | KekChangeWaitsForBothNodesAndRecheck · RecheckUpdatesNodePickAndDownBand · GrabTest.Storage |
| 11 | closeDlg(2 준비 취소) | dlg = null | `S13-05-pass-cancel-2` | 됨 | 같음 |
| 12 | passApply | step 3, backedUp = false, tested = false | `S13-05-pass-apply` → PUT /keys/kek → 3 · 키 카드 백업 줄이 확인 상태에서 빠짐("옛 KEK 백업")(실패면 2 에 남고 다시 누름) | 됨 | KekChangeTakesKeyCardBackupOutOfTested · KekChangeWaitsForBothNodesAndRecheck |
| 13 | closeDlg(3 닫기) | dlg = null | `S13-05-pass-close-3` | 됨 | KekChangeWaitsForBothNodesAndRecheck |
| 14 | openBackup(3 키 백업) | dlg = backup | `S13-05-pass-backup` → 패스 닫고 askBackup | 됨 | KekChangeThreeStepsThenBackup · KekChangeTakesKeyCardBackupOutOfTested |
| 15 | closeDlg(백업 ✕) | dlg = null | `S13-05-backup-dialog-close` | 됨 | BackupMakeThenTestDecrypt |
| 16 | closeDlg(백업 1 취소) | dlg = null | `S13-05-backup-cancel` | 됨 | 같음 |
| 17 | bkMake | bk 2, backedUp | `S13-05-backup-make` → POST /keys/backup → 2(파일 · SHA-256 · ▲ 시험 복호화 전 · 창이 초점) · 키 카드 "▲ 만듦 · 시험 복호화 전"(응답으로 바로, 다시 읽어도) | 됨 | BackupMakeThenTestDecrypt · KekChangeTakesKeyCardBackupOutOfTested · GrabTest.Storage(그림 backup-2) |
| 18 | closeDlg(백업 2 닫기) | dlg = null | `S13-05-backup-close-2` | 됨 | 같음 |
| 19 | runTest | tested = true · 버튼 사라짐 | `S13-05-backup-test` → verify → ✓ · 버튼 숨김 · 키 카드 "✓ 시험 복호화 통과" | 됨(서버 없으면 서버 준비 중) | BackupMakeThenTestDecrypt · BackupVerifyMissingOnServerIsPending |
| 20 | closeDlg(볼륨 ✕) | dlg = null | `S13-01-remove-close` | 됨 | RemoveVolumeDialogNeedsReasonAndPath |
| 21 | closeDlg(볼륨 취소) | dlg = null | `S13-01-remove-cancel` | 됨 | 같음 |
| 22 | closeDlg(볼륨 제거) | dlg = null | `S13-01-remove-ok`(사유 + 경로 일치일 때만) → drain · DELETE → 받으면 닫힘, 실패면 창 · 입력 유지 + 다시 누름 | 됨 | RemoveVolumeDialogNeedsReasonAndPath · RemoveVolumeFailureKeepsDialogAndInput |
| (+) | [이중화 보기] | href Cluster | `S13-nodeband-cluster` → openCluster → settings.open cluster | 됨 | RegistersSettingsPagesAndClusterLink |
| (+) | [볼륨 추가] · [다시 시도] | (와이어프레임 핸들러 없음) | askAddVolume · retryTarget | 됨 | AddVolume… · RetryRemoteTarget |

### Cluster.dc.html — onClick 8개
| # | 바인딩 | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| 1 | v.pick(예시 상태) | view, dlg = false, run = false | 캔버스 시연 장치 — 서버 상태(switching · independent · 권한)로 띠 · 버튼이 바뀐다 | 남김(4절) | ServerReportedSwitchingAndIndependentBanners · WithoutClusterManageIsReadOnly |
| 2 | openDlg | dlg, ack = false | `S14-06` → askSwitchover(`S14-06-dialog`) | 됨 | SwitchoverDialogHandlers |
| 3 | closeDlg(✕) | dlg = false, ack = false | `S14-06-dialog-close` | 됨 | 같음 |
| 4 | modeOverlap | mode = overlap(ack 유지) | `S14-06-overlap` — 표 · 안내 · 확인 글, 체크 유지 | 됨 | 같음(돌아온 표 · 안내 · 확인 글까지 봄) |
| 5 | modeNow | mode = now(ack 유지) | `S14-06-immediate` — 체크 유지 · 같은 방식을 다시 눌러도 그대로 | 됨 | 같음 |
| 6 | toggleAck | ack = !ack | `S14-06-ack` | 됨 | 같음 |
| 7 | closeDlg(취소) | dlg = false | `S14-06-cancel` | 됨 | 같음 |
| 8 | startRun | dlg = false, run = true(띠 · epoch 7 → 8) | `S14-06-start` → 띠 · epoch 7 → 8 바로 · POST switchover → 받으면 창 닫음 · 실패면 띠 걷고 창 안 · 페이지 글, 입력 유지 | 됨(창 닫는 때 — 4절) | StartRunShowsSwitchingBannerUntilAnswer · SwitchoverDialogHandlers |
| (+) | [유지보수 모드] | (와이어프레임 핸들러 없음 — 버튼만) | `S14-06-maint` → askMaintenance(`S14-06-maint-dialog`) → POST /cluster/maintenance | 됨 | MaintenanceModeDialogPendingThenOnAndOff |

### 대화 상자 공통(PanelDialog)
- 열리면 첫 입력 칸(사유 · 경로 · 비밀번호)에 초점 — 닫기(✕)가 먼저 초점을 가져가지 않는다. 입력 칸이 없는 단계(KEK 2 · 3, 백업 2)는 창 자체가 초점을 가진다. 시험 RemoveVolumeDialogNeedsReasonAndPath · KekChangeWaitsForBothNodesAndRecheck · KekChangeTakesKeyCardBackupOutOfTested.

### 다시 확인(2026-10-26 검토 반영)
- 고친 것: 파기 기록 선삭제 줄 색(evt) · 볼륨별 보존 예측 · bkMake/passApply/recheckB 의 키 카드 · 화면 전체 반영 · 볼륨 제거 · 수동 전환 저장 실패(창 유지) · 방식 바꿈에 확인 체크 유지 · 사유 라벨 * 겹침 · 2단계 초점 고리 · 유지보수 모드 · RAID 설명 · 파기 대상 날 YYYY-MM-DD · 보존 예측은 Active 노드 볼륨만.
- ctest `-R "GrabTest|StoragePageTest|ClusterPageTest|StorageClusterLogic"` 46/46 통과. 대조 그림 12장 다시 만듦(2장 새로).

## 7. 다룬 SB 흐름 · 시나리오
- S13 — apps/nvr-client/e2e/scenarios/s13-storage.json(고침 · 돌리지 않음)
- S14 · SB5 — apps/nvr-client/e2e/scenarios/s14-cluster.json(고침 · 돌리지 않음)
- SB12 — apps/nvr-client/e2e/scenarios/s13-sb12-keys.json(새로 · 돌리지 않음). 실서버에 /keys · /storage/shred-log 가 없어 키 단계는 서버 준비 중으로 확인하고, 3단계 흐름은 가짜 서버 시험이 덮는다.
