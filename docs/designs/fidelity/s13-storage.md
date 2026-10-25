# S13 저장소 · 키 / S14 이중화 — 대조 기록

## 1. 기준
- 보드: Storage.dc.html(S13 저장소 · 이벤트 저장 · 암호 키) · Cluster.dc.html(S14 이중화 상태) · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: 설계 문서 "S13 저장소 · 키" · "S14 이중화" 표 · 공통 규칙(화면 상태 · 권한 · 위험 동작 · 시각 표기 · 색과 의미) · 디자인 시스템 4 · 5 · 11절 · PRD R1.2 · R1.5 · R7 · R12.5
- 클라이언트: 가지 cs/s13-storage · `apps/nvr-client/src/screens/storage_cluster`
- 그림: `tests/screens_storage_cluster/storage_cluster_grab_test.cpp`(offscreen · 주 창 1440×900 · 와이어프레임과 같은 가짜 데이터 · `NVR_TEST_GRAB_DIR` 이면 PNG, 글꼴은 `QT_QPA_FONTDIR=C:\Windows\Fonts`) → `scripts/e2e-compare.ps1 -Board S13|S14 [-State '<JSON>']`

## 2. 요소 대조표

### S13 저장소 · 키
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S13 머리줄 | 설정 › 저장소 · 키 · 노드 고르기 | 있음 | 같음(제목 왼쪽 · 노드 seg 오른쪽) | 36(도구줄) | "설정 ›"(tx3 12) + 제목 600 | tb · ln · seg bg/ln2 · 고른 것 acb/act | ● Active · ● Standby · ○ 꺼짐 | 제목 옆 | 고침 | 전에는 보존 정책 저장/되돌리기 · 상태 칩이 있었다(와이어프레임에 없음 — S10-06 · S10-08 이 맡음) |
| S13 노드 띠 | ○ NODE-B 연결 안 됨 · 마지막 값 · [이중화 보기] | 있음 | 같음(머리줄 아래 전체 폭) | 패딩 8 | 굵게(rect) + 마지막 값 시각 | bb · bl · rect | ○ + 글자 | — | 고침(새) | 본문은 불투명 0.6(흐림). [이중화 보기] → settings.open cluster |
| S13-01 | 볼륨 | 있음 | 같음(왼쪽 위 전체 폭) | 행: 경로 150 · 막대 10 · 상태 190 | 경로 mono 500 + "역할 · 용량" · "25.9 / 36 TB · 72%"(mono) | pn · ln · 막대 rs/ac(85% 넘으면 ev)/상한선 tx | ● 정상 · ▲ 오래된 것부터 삭제 중 · ○ 대기 · 고장 시 자동 전환 · ○ 알 수 없음 | 머리 오른쪽 끝 | 고침 | 머리줄 표 · "상한 95%" 글 대신 막대 위 세로선. 제거는 아이콘 버튼 |
| S13-01 제거 | 볼륨 제거 대화 상자 | 있음 | 같음 | 480 | 제목 "볼륨 제거 · 경로(mono)" · ▲ 영향 칩 · 방식 · 사유 · 경로 입력 | pn · ln3 · wb/wl/evt · 제거 = danger | ▲ 영향 | 버튼 줄 왼쪽 | 고침 | 공용 DangerConfirm 대신 와이어프레임 틀(PanelDialog) |
| S13-02 | 보존 예측 | 있음 | 같음(아래 왼쪽 칸) | 표 4열 · 줄 위 ln | 카메라 · 평균(mono) · 설정 · 예상 · 합계 줄(tx3 12) | okt · evt | ✓ n일 · ▲ n일 · 부족 | 오른쪽 끝 | 고침 | 전에는 편집 표(보존 · 사전/사후 · 대상) — 카메라 설정(S10)으로 넘김 |
| S13-03 | 이벤트 저장 대상 | 있음 | 같음(아래 오른쪽 칸) | 상자 패딩 8×10 | 이름 600 + 경로 mono · 상태 · 마지막 성공 · 버퍼 | 상자 ln(정상) · wl(재시도) · okt · evt | ✓ 정상 · ▲ 재시도 중 · ✕ 연결 안 됨 | 오른쪽 끝 | 고침 | [다시 시도] 작은 고스트 |
| S13-04 | 암호 모듈 | 있음 | 같음(오른쪽 열 360) | — | 모듈 · 자가시험 · 스위트 · 처리량 · [자가시험 실행] 왼쪽 | okt · rect | ● APPROVED(머리 오른쪽) · ✕ ERROR | 오른쪽 끝 | 고침 | 스위트 · 처리량 · 시동/수동 구분 새로 |
| S13-05 | 키 | 있음 | 같음 | — | KEK(mono) · 두 노드 · DEK "1,440개 · 오늘 48 생성" · 보관 · 백업 | okt · evt | ✓ 두 노드 일치 · ▲ NODE-B 확인 불가 · ▲ n일 지남 · ✓ 시험 복호화 통과 | 오른쪽 끝 | 고침 | 버튼 [KEK 교체] [키 백업] 왼쪽. 키 목록 줄 · 내보내기 금지 줄은 도움말로 |
| S13-05 대화 상자 | KEK 교체 3단계 · 키 백업 2단계 | 있음 | 같음 | 480 · 단계 칩 20 | 1 입력 · 2 노드 준비 · 3 적용 / 만들기 → 파일 · SHA-256 · 확인 | 칩 acb/ac/act · okt · bb/bl · okb/ok | ✓ 준비됨 · ✕ 응답 없음 · ✕ 적용 안 함 · ✓ 적용됨 · ▲ 새로 만들기 필요 | 버튼 줄 왼쪽 | 고침(새) | 입력 칸은 계약대로(4절) |
| S13-06 | 파기 기록 | 있음 | 같음(오른쪽 열 맨 아래) | mono 12 | "시각 · 대상 날 · n대 · n 파일 · DEK n" · ▲ 용량 선삭제 | tx2 · evt | ▲ | 오른쪽 끝 | 고침(새) | GET /api/v1/storage/shred-log(4절) |
| 설정 목록 | 왼쪽 메뉴 | 있음 | 다름 | — | — | — | — | — | 남김 | 공용 부품 — MainWindow 설정 목록 |

### S14 이중화
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시 | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S14 머리줄 | 이중화 · epoch · [유지보수 모드] [수동 전환…] · 보기 전용 칩 | 있음 | 같음 | 36 | 제목 15 600 · epoch mono tx3 "epoch 7 · 임대 5초 · 갱신 1초" / "epoch 7 → 8" | tb | — | 제목 옆 | 고침 | epoch 칩 → 글. 유지보수 버튼 새로(비활성 · 4절) |
| S14-07 | 전환 중 · 독립 운영 띠 | 있음 | 같음 | 패딩 8×16 | "↻ NODE-B 로 전환 중…" + 진행 / "▲ 독립 운영 모드" + 응답 없음 시간 + 칩 4개 | 전환 acb/ac/act · 독립 wb/wl/evt · 칩 ok/bad | ↻ · ▲ · ✓ · ✕ | 띠 오른쪽 끝 | 고침 | 전에는 한 줄 주의 띠 |
| S14-01 | 노드 상자 | 있음 | 같음(A · 가운데 · B) | 테두리 2 · 모서리 8 | 이름 15 600 · 역할 · 주소 mono · 관리 · 녹화 · 부하 · 임대/승격 | Active ok/okb · Standby ac/sel · 독립 운영 ev/wb | ● ACTIVE · ○ STANDBY · ✓ · ✕ | 카드 오른쪽 끝 | 고침 | 전에는 고정 폭 300 · 한 덩어리 글 |
| S14-03 | 설정 복제 | 있음 | 같음(가운데 180) | mono 11 | "◀ 하트비트 1초 ▶" · 왕복 · 실패 · "seq a / b · 지연" | tx3 · evt | ▲ 10초 넘으면 · 복제 멈춤 | "설정 복제 ▶" 옆 | 고침 | |
| S14-02 | 증인 | 있음 | 같음(노드 카드 안 점선 줄) | 점선 ln3 | 주소 mono · 이름 · ✓ A 도달 · ✓ B 도달 | okt | ✓ · ✕ | 제목 옆 | 고침 | 전에는 오른쪽 카드 |
| 보관 노드 줄 | archive-01 · 업로드 대기 | 있음 | 같음 | — | 이름 · 주소 · ▲ 업로드 대기 n | evt | ▲ | — | 고침(새) | status.archive(4절) |
| S14-05 | 전환 이력 | 있음 | 같음 | 머리 아래 선 · 줄 선 | 시각(mono · YYYY-MM-DD) · 종류 · epoch · 감지 → 재개(겹침 n초) · 녹화 공백 · 원인 | okt · evt | ✓ 0초 · ▲ n대 · 평균 | 머리 오른쪽 끝 | 고침 | 시각은 공통 규칙 형식(4절) |
| S14-04 | 녹화 배치 | 있음 | 같음(오른쪽 340) | 값 오른쪽 맞춤 mono | 장애 조치 · 이중 녹화 · 이름 · 엣지 백필 · 세션 한도 초과 | okt | ✓ 0 · ▲ n | 머리 오른쪽 끝 | 고침 | |
| S14-08 | 이 PC 연결 | 있음 | 같음 | — | 연결 "NODE-A · TLS"(세션 노드 id → 상태의 이름) · 재개 자격 · 노드 목록(mono) | okt | ✓ 유효 | 머리 오른쪽 끝 | 고침 | 남은 시간은 4절. 시험 GrabTest.Cluster 가 글을 확인 |
| S14-06 | 수동 전환 대화 상자 | 있음 | 같음 | 520 | 제목 "수동 전환 A → B" · 방식 seg · 예상 표 · 안내 · 사유(필수) · 확인 체크 · [취소](고스트) [전환 시작] | pn · seg acb/act · okt · evt | ✓ 0초 · ▲ 1.5~2.5초 · ▲ 최대 3초 | 버튼 줄 왼쪽 | 고침 | 전에는 DangerConfirm(이름 입력) |
| 예시 상태 seg | 정상 · 독립 운영 · 보기 전용 | 없음 | — | — | — | — | — | — | 남김 | 캔버스만의 시연 장치 — 클라이언트는 서버 상태로 띠를 보인다 |

## 3. 화면 상태 대조표
| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 불러오는 중 | 구역마다 ScreenState.showLoading | 같음 | 같음 | 카드마다 자리표시(공용 ScreenState 글 카드) |
| 빈 상태 | 볼륨 없음([볼륨 추가]) · 카메라 없음 · 대상 없음 · 파기 기록 없음 · S14 단일 노드 | 같음 | 고침 | 원인 + 다음 행동 |
| 오류 | 연결 실패면 직전 값 흐리게 + 다시 시도(공용 띠) · 노드 연결 안 됨 띠(S13) | 같음 | 고침 | Storage-node-b-after.png |
| 권한 없음 | 403 → 그 구역 권한 없음 카드 · 권한 없는 버튼은 비활성 + "권한: … 필요" · S14 보기 전용 칩 | 같음 | 같음 | 시험 WithoutPermission… · WithoutClusterManageIsReadOnly |
| 서버 전환 중 | S13 주의 띠 + 변경 잠김 · S14 ↻ 띠 + 조작 잠김 · epoch 7 → 8 | 같음 | 고침 | Cluster-run-after.png |
| 저장 실패 | 대화 상자가 닫히지 않고 입력 · 단계 유지 + 다시 누름(볼륨 추가 · KEK 적용 · 키 백업) · 전환 실패 글 | 같음 | 고침 | 시험 KekChangeWaitsForBothNodesAndRecheck · AddVolumeFailureKeepsDialog |
| 독립 운영(S14) | status.independent | 같음 | 고침 | Cluster-indep-after.png |
| 서버 준비 중 | 404 · 405 · 501 → 그 구역만 | — | 같음 | 실서버 E2E s13-storage |

## 4. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| S13-05 | 버튼 글 "패스프레이즈 변경" → "KEK 교체", 1단계 입력은 현재 · 새 패스프레이즈 대신 사유 + 내 비밀번호(재인증) | PRD R1.5 — 운영 모드에는 KEK 패스프레이즈가 없고(KWK = DPAPI · systemd-creds) 계약은 `PUT /keys/kek {password, reason}`. 단계(1 입력 · 2 노드 준비 · 3 적용) · 실패 시 "✕ 적용 안 함" · 3단계의 키 백업 안내는 그대로 |
| S13-05 | 3단계의 "설정 파일 ✓ NODE-A · NODE-B 갱신" → "에스크로 ▲ 서버 콘솔에서 내보내기 필요" | PRD R1.5 — 새 KEK 에스크로는 로컬 콘솔에서만 · 응답 state escrow_required |
| S13-05 키 백업 | 봉인 비밀번호 두 칸 → 내 비밀번호(재인증) 한 칸, 저장 위치는 "서버 백업 폴더" 하나 | PRD `POST /keys/backup {password}` · 백업 안의 키는 KEK 로 감싼 값(봉인 비밀번호 없음). 다른 위치는 서버 계약 추가 필요 |
| S13-05 시험 복호화 | `POST /api/v1/keys/backup/verify {name, password}` → `{ok, camera_name, segment_us}` 로 부른다. 없으면 "▲ 서버 준비 중" | 와이어프레임 도움말 "백업 API 는 서버 계약에 추가가 필요" — 서버 카드에 계약 추가 요청 |
| S13-05 두 노드 일치 | `GET /keys` 의 `kek_match`(있을 때만) · 없으면 이중화 피어가 꺼졌을 때 "▲ 확인 불가" | 서버 계약 추가 필요(kek_match) |
| S13-05 보관 | "서비스 설정 파일 · 관리자 ACL" → "DPAPI(머신 범위) · 서비스 계정만 읽기" | PRD R1.5 kwk_provider |
| S13-06 | `GET /api/v1/storage/shred-log` → `[{at_us, day, cameras, files, deks, reason: retention · volume_full, camera_name, hours}]` | 감사 조회는 감사자 전용(관리자 403) — 날짜별로 묶은 파기 목록 엔드포인트를 서버 계약에 추가 필요 |
| S13-01 | 휴지통 → ✕ 아이콘, [＋ 볼륨 추가] 의 + 는 글자 | 공용 부품 — res/icons 에 trash · plus 아이콘 없음 |
| S13-01 | 역할 줄 "RAID6 8×6TB" → "36 TB" · 상태 "쓰기 31 MB/s" · pruning · 노드 · queued | 서버 볼륨 행에 raid 설명 없음. pruning · write_bps · node · queued 는 있을 때만 읽는다(서버 계약 추가 필요) |
| S13-02 | 예상 일수 숫자(✓ 34일 → 데이터대로) | 예상 = 설정 × 쓸 수 있는 녹화 용량 / 필요량(모든 카메라 같은 비율) — 와이어프레임 숫자는 예시 |
| S13-04 | "자가시험 실행"이 바로 돌지 않고 재인증 창 | PRD `POST /system/crypto/selftest {password}` |
| S13 · S14 | 시각 "10-23 14:32:10" → "2026-10-23 14:32:10" | 공통 규칙 "시각 표기" YYYY-MM-DD HH:MM:SS |
| 카드 `?` | 와이어프레임은 제목 바로 옆, 클라이언트는 머리줄 오른쪽 끝 | 디자인 시스템 11절 — 모든 화면 같은 자리(WCAG 3.2.6) |
| S14-06 | 방식을 바꾸면 확인 체크가 풀린다(와이어프레임 modeOverlap · modeNow 는 ack 를 두었다) | 위험 동작 규칙 — 확인 글(3대 2.5초 ↔ 42대 3초)이 바뀌므로 새 방식에 대해 다시 받는다 |
| S14-06 | 사유 칸이 비어 있다(캔버스는 예시 값) · 시작은 사유 + 체크 둘 다 | 공통 규칙 위험 동작(사유 필수) |
| S14 유지보수 모드 | 늘 비활성 + 툴팁 | 서버 계약(유지보수 API) 없음 — 서버 카드에 요청 |
| S14 보기 전용 | 캔버스는 버튼을 숨기고 칩만, 클라이언트는 버튼 비활성 + 툴팁 + 칩 | 공통 규칙 "권한" — 숨기지 않는다 |
| S14-08 | "✓ 유효 · 11시간 남음" → "✓ 유효 · 메모리에만" | 로그인 응답에 재개 자격 만료가 없다(dto.LoginResponse) |
| S14 | 노드 부하 · 이중 녹화 수 · 하트비트 실패 · witness_name · archive · clients · placement.session_limited · gop_long · history.overlap_ms · lease_ms | 있을 때만 읽는다 — 서버 계약 추가 필요 |
| 공통 | AppBar 제목 · 배지 값 · 설정 목록 · 왼쪽/오른쪽 도크 자리 · 상태 표시줄 | 공용 부품 — AppBar · MainWindow(이 카드에서 고치지 않음) |

## 5. 전후 이미지
- 전: img/storage_cluster/Storage-base-before.png · Cluster-base-before.png · Cluster-dialog-before.png
- 후: img/storage_cluster/Storage-base-after.png · Storage-node-b-after.png · Storage-vol-dialog-after.png · Storage-pass-1-after.png · Storage-pass-2-after.png · Storage-backup-2-after.png · Cluster-base-after.png · Cluster-dialog-after.png · Cluster-run-after.png · Cluster-indep-after.png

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
| 8 | passNext | step 2 | `S13-05-pass-next` → 2 + 노드 확인(GET /cluster/status) | 됨 | KekChangeThreeStepsThenBackup |
| 9 | closeDlg(2 실패 취소) | dlg = null | `S13-05-pass-cancel-2`(실패 · 준비 공용) | 됨 | KekChangeWaitsForBothNodesAndRecheck |
| 10 | recheckB | nodeBUp 다시 확인 | `S13-05-pass-recheck` | 됨 | 같음 |
| 11 | closeDlg(2 준비 취소) | dlg = null | `S13-05-pass-cancel-2` | 됨 | 같음 |
| 12 | passApply | step 3, 백업 필요 | `S13-05-pass-apply` → PUT /keys/kek → 3(실패면 2 에 남고 다시 누름) | 됨 | 둘 다 |
| 13 | closeDlg(3 닫기) | dlg = null | `S13-05-pass-close-3` | 됨 | KekChangeWaitsForBothNodesAndRecheck |
| 14 | openBackup(3 키 백업) | dlg = backup | `S13-05-pass-backup` → 패스 닫고 askBackup | 됨 | KekChangeThreeStepsThenBackup |
| 15 | closeDlg(백업 ✕) | dlg = null | `S13-05-backup-dialog-close` | 됨 | BackupMakeThenTestDecrypt |
| 16 | closeDlg(백업 1 취소) | dlg = null | `S13-05-backup-cancel` | 됨 | 같음 |
| 17 | bkMake | bk 2, backedUp | `S13-05-backup-make` → POST /keys/backup → 2(파일 · SHA-256 · ▲ 시험 복호화 전) · 키 카드 "▲ 만듦 · 시험 복호화 전" | 됨 | 같음 |
| 18 | closeDlg(백업 2 닫기) | dlg = null | `S13-05-backup-close-2` | 됨 | 같음 |
| 19 | runTest | tested = true · 버튼 사라짐 | `S13-05-backup-test` → verify → ✓ · 버튼 숨김 · 키 카드 "✓ 시험 복호화 통과" | 됨(서버 없으면 서버 준비 중) | BackupMakeThenTestDecrypt · BackupVerifyMissingOnServerIsPending |
| 20 | closeDlg(볼륨 ✕) | dlg = null | `S13-01-remove-close` | 됨 | RemoveVolumeDialogNeedsReasonAndPath |
| 21 | closeDlg(볼륨 취소) | dlg = null | `S13-01-remove-cancel` | 됨 | 같음 |
| 22 | closeDlg(볼륨 제거) | dlg = null | `S13-01-remove-ok`(사유 + 경로 일치일 때만) → drain · DELETE | 됨 | 같음 |
| (+) | [이중화 보기] | href Cluster | `S13-nodeband-cluster` → openCluster → settings.open cluster | 됨 | RegistersSettingsPagesAndClusterLink |
| (+) | [볼륨 추가] · [다시 시도] | (와이어프레임 핸들러 없음) | askAddVolume · retryTarget | 됨 | AddVolume… · RetryRemoteTarget |

### Cluster.dc.html — onClick 8개
| # | 바인딩 | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| 1 | v.pick(예시 상태) | view | 캔버스 시연 장치 — 서버 상태(switching · independent · 권한)로 띠 · 버튼이 바뀐다 | 남김(4절) | ServerReportedSwitchingAndIndependentBanners · WithoutClusterManageIsReadOnly |
| 2 | openDlg | dlg, ack = false | `S14-06` → askSwitchover(`S14-06-dialog`) | 됨 | SwitchoverDialogHandlers |
| 3 | closeDlg(✕) | dlg = false | `S14-06-dialog-close` | 됨 | 같음 |
| 4 | modeOverlap | mode = overlap | `S14-06-overlap` — 표 · 안내 · 확인 글 | 됨 | 같음 |
| 5 | modeNow | mode = now | `S14-06-immediate` | 됨(확인을 다시 받음 — 4절) | 같음 |
| 6 | toggleAck | ack = !ack | `S14-06-ack` | 됨 | 같음 |
| 7 | closeDlg(취소) | dlg = false | `S14-06-cancel` | 됨 | 같음 |
| 8 | startRun | run = true(띠 · epoch 7 → 8) | `S14-06-start` → POST switchover · requested → ↻ 띠 · epoch 7 → 8 · 실패면 띠 걷고 글 | 됨 | StartRunShowsSwitchingBannerUntilAnswer · SwitchoverDialogHandlers |

### 대화 상자 공통(PanelDialog)
- 열리면 첫 입력 칸(사유 · 경로 · 비밀번호)에 초점 — 닫기(✕)가 먼저 초점을 가져가지 않는다(와이어프레임 사유 칸 강조와 같음). 시험 RemoveVolumeDialogNeedsReasonAndPath.

### 다시 확인(2026-10-26 재개)
- ctest `-R "GrabTest|StoragePage|ClusterPage|StorageCluster"` 39/39 통과. 대조 그림(GrabTest)은 이제 로그인한 세션(권한 storage.manage · system.config · cluster.manage)으로 띄운다.
- 후 이미지 10장 다시 만듦. Storage-vol-dialog-after.png 캔버스 쪽 영향 칩 글은 `-State` 인자에 한글을 넘기지 못해 "x"(모양만 대조).

## 7. 다룬 SB 흐름 · 시나리오
- S13 — apps/nvr-client/e2e/scenarios/s13-storage.json(고침 · 돌리지 않음)
- S14 · SB5 — apps/nvr-client/e2e/scenarios/s14-cluster.json(고침 · 돌리지 않음)
- SB12 — apps/nvr-client/e2e/scenarios/s13-sb12-keys.json(새로 · 돌리지 않음). 실서버에 /keys · /storage/shred-log 가 없어 키 단계는 서버 준비 중으로 확인하고, 3단계 흐름은 가짜 서버 시험이 덮는다.
