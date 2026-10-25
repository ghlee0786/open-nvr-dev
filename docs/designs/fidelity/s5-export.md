# S5 내보내기 · 반출 요청 / S23 녹화 다운로드 — 대조 기록

## 1. 기준
- 보드: `Export.dc.html`(S5 내보내기) · `Download.dc.html`(S23 녹화 다운로드(날짜 · 시간 지정)) · 캔버스 1440×900 · 배율 1
- 문서: 설계 문서 "S5 내보내기 · 반출 요청" · "S23 녹화 다운로드" 표 · 공통 규칙(권한 · 화면 상태 · 위험 동작 · 색과 의미) ·
  디자인 시스템 3절(의미 색 · 모양 짝) · 4절(글자) · 5절(간격) · 11절(버튼 · 대화 상자 · 도움말)
- 서버 계약: PRD R16(exports) — 서버에 아직 없어 시험은 가짜 서버(`tests/screens_export/fake_exports.h`, listen(0))
- 클라이언트: 브랜치 `cs/s5-export`(기준 client-batch e27a3c7). 찍기 = `tests/screens_export/export_grab_test.cpp`
  (offscreen, 1440×900 판 · 위 72 는 AppBar 자리 · S5 는 1000×640 대화 상자를 가운데). 비교:
  `scripts/e2e-compare.ps1 -Board Export|Download -Client <png>`

## 2. 요소 대조표 — S5
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S5 머리 | 제목 · ? · 탭 세그먼트 · 닫기 | 있음 | 같음(제목 옆 ?, 그 뒤 [새 내보내기 \| 반출 요청 n], 오른쪽 ✕) | 46 | 같음 · "반출 요청 n" 늘 숫자 | pn · ln · seg(bg · ln2 · acb/act) | — | 있음(캔버스 글) | 고침 | 이전: 도구줄 tb · 탭 단추 따로 · 닫기 아래 · 숫자 0이면 숨김 |
| S5-01 | 구간 | 있음 | 같음(시작 · 끝 · 길이 알약 → bg 상자 안 레인 · 범례) | 입력 180 · 레인 10 · 이름/요약 120 | 같음 | bg · ln · lane · bb/rec 빗금 · ln3 | 공백 ✕ 범례 · ▲ 경고 상자(wb · wl · evt + triangle 아이콘) | 있음 | 고침 | 이전: FormRow 라벨 위 · 레인 14 · 상자 없음 · 경고 글자만. 카메라 0 안내는 상자 안(캔버스 noCam) |
| S5-02 | 카메라 | 있음 | 같음(머리 "재생 중 n대") | 28 | 같음 | pn · ln2 / 켜짐 acb · ac · act | 체크 상자(그림) | 있음 | 고침 | 이전: 체크 가능 도구 단추(상자 없음) · "⊘" 글리프. EXPORT 없는 카메라는 비활성 + 툴팁 "권한: EXPORT 필요"(권한 규칙 · S23 트리와 같게, 의도로 받아도 고르지 않음) |
| S5-03 | 형식 | 있음 | 같음(원본 · MP4 두 장, 가로) | 58 | 굵은 이름 + 흐린 설명(왼쪽 정렬) | ln2 / 켜짐 ac · sel | — | 있음 | 고침 | 이전: 가운데 정렬 한 글꼴 |
| S5-04 | 비밀번호 · 가림 · 워터마크 | 있음 | 같음(원본이면 비밀번호 칸 + "원본 형식 — 가림 · 워터마크 없음", MP4 면 가림 세그먼트 + 워터마크 체크 단추 + 처리 상자) | 세그먼트 24 | 같음 | 처리 상자 warn(wb · wl · evt) · ok(bg · ln · okt) | ▲ 재인코딩 필요 / ✓ 리먹스(아이콘) | 있음 | 고침 | 이전: 콤보 · 체크박스 · 원본일 때 비활성(캔버스는 숨김) · 상자 없음 |
| S5-05 | 반출 종류 · 사유 | 있음 | 같음 | 28 | "반출 사유 필수"(rect) | — | — | 있음 | 고침 | 기본 종류 = 수사기관 제공(캔버스 첫 항목) |
| S5-06 | 요약 | 있음 | 같음(오른쪽 tb 칸) | 330 폭 | 카메라 · 파일 · 예상 크기 · 처리 · 무결성 · 저장 위치(mono) · 결재 | tb · ln · 결재 evt/okt · 처리 재인코딩 evt | — | 있음 | 고침 | 이전: pn 바탕 · 처리 글 길게 · 결재 색 없음. "세그먼트" 칸은 "파일"(4절). 결재 = 형식으로(MP4 "필요 — …" evt / 원본 "불필요" okt) |
| S5-07 | 단계 · 최근 작업 | 있음 | 같음(요약 아래 알약, 선 아래 "최근 작업 ?") | 막대 5 | 같음 | 알약 cur acb · ac · act / done okt | ◔ ▶ ✓ ✕(아이콘 + 글자) | 있음 | 고침 | 이전: "진행" 머리 · 단계 글 한 줄 · 최근 작업 글 목록. 단계 수도 형식으로(MP4 4단계 "● 요청 › 결재 › 만들기 › 받기 · 종결", 원본 2단계 "만들기 › 받기 · 종결") |
| S5 아래 단추 | 단계별 | 있음 | 같음 | 28 | draft [취소][결재 요청(MP4) \| 내보내기 시작(원본)] · pending "결재 대기"[요청 취소] · running "서버에서 만드는 중"[닫기] | — | ◔ · ▶ 아이콘 | — | 고침 | 이전: [닫기][내보내기 \| 반출 요청] 하나 · 결재 여부를 카메라 권한으로 정함(10-26 형식으로 바꿈) |
| S5-08 머리 | 반출 · 열람 요청 | 있음 | 같음(제목 · 오른쪽 거름 알약 · ?) | 알약 20 | 같음 | chip ln2 / 켜짐 acb · ac | — | 있음 | 고침 | 이전: 알약 왼쪽 · [새로 고침] · 제목 없음 |
| S5-08 카드 | 요청 카드 | 있음 | 같음(꼬리표 · 제목 · 번호 · 상태 / 요청자 · 카메라 · 구간 · 형식 · 기한·접수·받기 완료 / 사유 / 단추) | — | 같음 | 대기 ln3 · bg, 그 밖 ln · pn · 열람 요구 pu · 기한 임박 evt | ◔ 결재 대기 · ✓ 승인 · 결재자 · ✕ 반려 · ■ 종결(아이콘) | — | 고침 | 이전: 승인 · 반려 · 종결 모두 대화 상자(DangerConfirm) · 본인 요청도 비활성 단추. 10-26: 순서 = 내가 결재할 대기 → 그 밖 → 본인 요청(서버 순서와 무관), 2줄 끝 "받기 완료 MM-dd"(downloaded_us · delivered_us) 또는 "접수 오늘 HH:mm" |
| S5 탭 숫자 | "반출 요청 n" | 있음 | 같음 | — | 캔버스 waitCount = 결재 대기 중 본인 요청을 뺀 수 | — | — | — | 고침 | 이전: 본인 요청까지 셈(캔버스 2 인 자료에 3) |

## 3. 요소 대조표 — S23
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시 | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| 배너 | 노드 전환 | 있음 | 같음 | 32 | "⇄ NODE-B 로 전환됨" + "시각 · 자동 재로그인 완료" + [닫기] | acb · ac 아래선 · act | arrows-clockwise 아이콘 | — | 고침 | 이전: 아래선 ln · 한 글 |
| 머리 | 제목 · ? · [반출 요청] | 있음 | 같음 | 40 | 같음 | tb | — | 있음 | 같음 | |
| S23-01 | 카메라 | 있음 | 같음(왼쪽 pn 260) | 트리 24 | "카메라 n대"(고른 수) · "검색" 라벨 · 자리표시 "이름 · IP" · 지역 "일부" | pn · ln · 권한 없음 tx4 + lock 아이콘 · 체크 상자 빈 ln3 / 켬 ac + inv 체크 / 일부 ac 막대 | 권한 없음 = lock 아이콘 + 글 · 툴팁 "권한: EXPORT 필요" | 있음 | 고침 | 이전: "n대 중 m대 가능" · "⊘" 글리프 · 일부 글 없음 · 안 고른 항목의 빈 상자가 어두운 바탕에서 안 보임(10-26 트리 전용 delegate 로 상자를 직접 그림) |
| S23-02 | 날짜 · 시각 | 있음 | 같음(제목 · 빠른 선택 · ? / 시작 ~ 끝 · 길이 알약) | 24 · 28 | 같음 | 켜짐 acb · ac · act | — | 있음 | 고침(일부 남김) | 날짜 · 시각 칸 분리 · 달력 단추는 4절 |
| S23-03 | 녹화 구간 | 있음 | 같음(카드 · 머리 오른쪽 범례 · 눈금 5 · 이름 위 요약 아래 150 · 레인 14 · ▲ 경고 상자) | | 같음 | card pn · ln · wb · wl | ▲ 아이콘 | 있음 | 고침 | 이전: 범례 아래 · 눈금 없음 · 이름/요약 가로 |
| S23-04 | 형식 · 화질 | 있음 | 같음(카드 · 세로 두 장 · 비밀번호 · 화질) | 58 | 같음 | 같음 | — | 있음 | 고침 | 이전: 가로 · 비밀번호와 화질 한 줄 |
| S23-05 | 파일 나누기 | 있음 | 같음(카드 · 단위 · 최대 · 공백에서 끊기 · 파일 이름 mono) | | 같음 | | — | 있음 | 고침 | |
| S23-06 | 옵션 | 있음 | 같음(같은 카드 · 선 아래 · 체크 단추 작게 · 처리 상자) | 24 | 같음 | 체크 단추 · 상자 | ▲ / ✓ 아이콘 | 있음 | 고침 | 원본이면 비활성 + 툴팁(권한 규칙과 같은 표기) |
| S23-07 | 사유 · 저장 · 예상 · 결재 · 시작 | 있음 | 같음(왼쪽 사유 · 저장 위치 / 오른쪽 예상 · 결재 · 주 단추) | | "반출 사유 필수" · MP4 "◔ 결재 필요 — 승인되면 자동으로 준비" + [결재 요청] / 원본 "✓ 결재 불필요" + [다운로드 시작] | rect · 결재 evt / okt | ◔ · ✓ 아이콘 + 글 | 있음 | 고침 | 이전: 늘 [다운로드 시작] · "○ 결재는 서버 정책"(10-26 캔버스 submitLabel · approveLabel 대로) |
| S23-08 | 대기열 | 있음 | 같음(오른쪽 tb 350 · 카드 · 막대 2겹 6) | | 제목 = 카메라 이름 · 시각 · 형식 | 카드 ln / 바쁨 ln3 · 막대 acb · ac · ok · rec | ◔ ▼ ↻ ⇄ ✓ ✕(아이콘 + 글자) | 있음 | 고침 | 이전: 줄 + 아래선 · 고스트 단추 · 해시 여러 줄(넘침) → 해시는 툴팁. 재요청한 카드 = 구간 줄어듦 · ◔ · "NODE-B 에 재요청함 · HH:mm 이후는 이전 노드 복구 뒤 따로" |

## 4. 핸들러(DCLogic) 대조표
### Export.dc.html
| 핸들러 | 캔버스 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| tabNew · tabReq | tab 바꿈 · ask = null | `ExportPage::showTab` → `RequestsPanel::clearAsk` | 예 | RequestsTabHandlersFollowWireframe |
| c.toggle | cams[id] 뒤집기(레인 · 요약 다시) | `S5-02-cam-n` CheckChip → refresh · 미리보기 | 예 | OpenFillsRangeAndPreviewsLanes |
| f.pick | fmt = nvb/mp4 (비밀번호 ↔ 가림 · 워터마크) · needApprove = isMp4(결재 "필요"/"불필요" · [결재 요청]/[내보내기 시작] · 4단계/2단계) | `S5-03-nvb/mp4` → `expectsApproval`(형식) | 예 | FormatMaskWatermarkHandlers · FormatPickSwitchesApprovalLabelStepsAndSubmit |
| m.pick | mask = none/manual, auto 는 무시 | `S5-04-mask-*` 세그먼트, auto 비활성 + 툴팁 "2단계 기능" | 예 | FormatMaskWatermarkHandlers |
| toggleWm | wm 뒤집기 → 재인코딩 안내 | `S5-04-watermark` → `S5-04-path` warn/ok | 예 | FormatMaskWatermarkHandlers |
| submit | step = 결재 필요(MP4) ? pending : running | `S5-submit` → 대기열 작업 · 단계 행 전환(`step` 속성), 서버가 답한 뒤 단계 수는 서버(awaiting_approval 를 거쳤는가) | 예 | SubmitNeedingApprovalGoesPendingThenRunsAndCompletes · FormatPickSwitchesApprovalLabelStepsAndSubmit(원본 → 바로 running) |
| (탭 숫자 waitCount) | 'wait' 만 셈(본인 'mine' 뺌) | `RequestsPanel::waitingCount` = 결재 대기 중 본인 요청이 아닌 것 | 예 | RequestsTabHandlersFollowWireframe · ExportGrab.ExportNewAndRequests |
| cancelReq | step = draft | `S5-cancel-request` → 서버 DELETE · draft | 예 | CancelRequestReturnsToDraft |
| r.approve | reqs[k] = approved · ask = null | `S5-08-card-<id>-approve` → POST approve · "✓ 승인 · 나" | 예 | RequestsTabHandlersFollowWireframe |
| r.askReject | ask = rj-k (카드 안 사유 줄) | `-reject` → `-rj-input` · `-rj-ok`(사유 없으면 꺼짐) · `-rj-no` | 예 | 같음 |
| r.reject | reqs[k] = rejected | `-rj-ok` → POST reject {reason} | 예 | 같음 |
| r.askClose | ask = cl-k (경고 줄) | `-close` → "▲ 종결하면 더 받을 수 없고 대장이 닫힙니다." `-cl-ok` · `-cl-no` | 예 | 같음 |
| r.close | reqs[k] = closed | `-cl-ok` → POST close · "■ 종결" | 예 | 같음 |
| clearAsk | ask = null | `-rj-no` · `-cl-no` | 예 | 같음 |
| (링크) 닫기 ✕ · 취소 · 닫기 | 재생으로 | 창 닫기(`S5-close` · `S5-cancel` · `S5-close-running`) | 예 | — |
| (링크) 증거 보존 보기 | Evidence | 의도 `bookmark.list`(S21) | 예 | 같음(intentRequested) |
| (캔버스 r.own) | 본인 요청 = 결재 단추 없음 + 안내 | `-own` 안내, 단추 없음 · approve() false | 예 | 같음 |
| (권한) | — | export.approve 없으면 [승인] · [반려] 비활성 + 툴팁, 열람 요구 종결은 request.manage | 예 | RequestsWithoutPermissionAreDisabledWithTooltip |

### Download.dc.html
| 핸들러 | 캔버스 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| hideBanner | banner = false | `S23-banner-close` → 대기열 알림 지움 | 예 | NodeSwitchShowsBannerAndWaitsForConfirm |
| q.pick | range = k (시작 · 끝 · 길이 · 눈금) | `S23-02-hour/today/yday/custom` | 예 | QuickRangesSpanLimitAndOptions |
| f.pick | fmt (원본이면 비밀번호 · 워터마크/가림 비활성) · submitLabel / approveLabel(MP4 = [결재 요청] · "◔ 결재 필요", 원본 = [다운로드 시작] · "✓ 결재 불필요") | `S23-04-mp4/nvb` → `S23-07-start` 글 · `S23-07-approval` | 예 | QuickRangesSpanLimitAndOptions · FormatPickSwitchesApprovalAndSubmitLabel |
| o.toggle | subs/wm/mask 뒤집기(원본이면 무시) | `S23-06-subs/wm/mask` CheckChip · 처리 상자 | 예 | QuickRangesSpanLimitAndOptions |
| submit | 대기열 맨 위에 새 작업(결재면 ◔ 결재 대기 + [요청 취소]) | `S23-07-start` → `S23-08-job-0`(서버가 awaiting_approval 이면 같은 표시 · "승인되면 준비 시작" · [요청 취소] → "결재 요청을 거둘까요?") | 예 | QueueDownloadsPausesFailsAndRetries · ApprovalRequestWaitsWithCancelThenDownloads |
| askCancel | ask = cx-id (▲ 확인 줄) | `-cancel` → `-ask`("작업을 취소할까요? 받은 파일은 남습니다." · 결재 대기면 "결재 요청을 거둘까요?") | 예 | CancelAndRemoveAskFirst |
| remove(확인) | removed[id] | `-ask-ok` → 취소(서버 DELETE) / 지우기(대기열에서 뺌) | 예 | CancelAndRemoveAskFirst |
| clearAsk | ask = null | `-ask-no` | 예 | CancelAndRemoveAskFirst |
| 일시정지 / 계속 | paused 뒤집기 | `-pause`("일시정지" ↔ "계속") | 예 | QueueDownloadsPausesFailsAndRetries |
| 지금 이어받기 | resume = run | `-resume`(연결이 끊기면 ↻ 이어받기 · 5초 뒤 자동, 누르면 바로) | 예 | ConnectionDropWaitsThenResumeNow |
| B 에 있는 구간만 요청 | node = requeued(◔ 준비 · 구간 12:00~12:41 로 줄어듦 · "NODE-B 에 재요청함 · 12:41 이후는 A 복구 뒤 따로") | `-confirm`(주 단추) → `ExportTask::confirmNodeSwitch`: 새 노드에 있는 구간만 새로 POST(구간 줄어듦), 만들던 옛 작업은 DELETE(이미 ready 면 만료에 맡김), 받다 만 .part 지움 · 검증한 파일은 남김, 카드 = ◔ · "NODE-B 에 재요청함 · HH:mm 이후는 이전 노드 복구 뒤 따로". 남은 구간이 모두 새 노드에 있으면(단추 "확인 · 이어받기") 같은 작업을 이어받기 | 예 | NodeSwitchRecalcShowsRangesPerNode(클릭 → 새 요청 구간 · 상태 · 알림 · 완료) · NodeSwitchRequeueAsksOnlyNewNodeRangesAndDropsUnfinishedJob · NodeSwitchShowsBannerAndWaitsForConfirm |
| 다시 시도 | (빈 함수) | `-retry` | 예 | QueueDownloadsPausesFailsAndRetries |
| 지우기(실패) | askCancel('fail') | `-remove` → 확인 줄 | 예 | CancelAndRemoveAskFirst(취소된 작업으로) |
| 폴더 열기 | (빈 함수) | `-folder` | 예 | QueueDownloadsPausesFailsAndRetries |
| (링크) 반출 요청 · 반출 기록 | Export | 의도 `export.requests` | 예 | — |

## 5. 화면 상태 대조표
| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 |
|---|---|---|---|---|
| 불러오는 중 | 열 때 GET /exports 전 · 미리보기 "계산 중…" | 같음 | 같음 | ScreenState(공용) |
| 빈 상태 | 반출 요청 없음 · 거름 결과 없음([전체 보기]) · 대기열 "대기열이 비어 있습니다" · 최근 작업 없음 · 카메라 0 "카메라를 하나 이상 고르세요" | 같음 | 고침(최근 작업 · 카메라 안내 위치) | |
| 오류 | 미리보기 실패 "예상 불가 · [다시 계산]" · 카메라 목록 실패 [다시 시도] · 작업 실패 원인 + [다시 시도] | 같음 | 같음 | |
| 권한 없음 | GET /exports 403 → 권한 없음 카드 · 결재 단추 비활성 + 툴팁 | 같음 | 같음 | |
| 서버 전환 중 | 대기열 ⇄ 노드 전환 · 배너 · 다시 계산 · 연결 끊김 ↻ 이어받기 | 같음 | 고침(다시 계산 · 이어받기) | |
| 저장 실패 | 해당 없음(설정 저장 없음) — 보내기 실패는 작업 ✕ 실패 + 원인 + [다시 시도] | — | — | |
| 서버 준비 중 | GET /exports 404 → 화면 전체 서버 준비 중(엔드포인트는 ?) | — | 같음 | 실서버 지금 상태(s5-export.json · s23-download.json) |

## 6. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| S5 전체 | 캔버스는 어둡게 덮은 재생 화면 위 대화 상자, 클라이언트는 별도 창(1000×640) | 설계 화면 목록(S5 = 별도 창) · 디자인 시스템 11절 "scrim 을 쓰지 않는다" |
| S5-01 · S23-03 범례 | "스케줄 외" 없음, 대신 "다른 노드" | 서버 계약(R16 estimate)에 스케줄 구간이 없다 — `other_node` 만 있다(서버 요청: estimate 에 `unscheduled:[[s,e]]`) |
| S5-06 | "세그먼트 150개 (4초)" 대신 "파일 n개 · 공백 n" | estimate 계약은 `files` 만 준다 |
| S5-06 · S23-07 | 결재자 이름("필요 — 이보안" · "◔ 결재 필요 — 이보안") 대신 "필요 — 결재자 승인 뒤 만듭니다" · "◔ 결재 필요 — 승인되면 자동으로 준비" | 계약에 결재자 조회가 없다(서버 요청: estimate 응답에 `approval:{required, approver}`). 결재 여부는 캔버스 규칙(needApprove = isMp4)으로 미리 보이고, 서버가 다르게 답하면(awaiting_approval 유무) 대기열 · 단계는 서버 답을 따른다 |
| S5-08 카드 끝 "받기 완료" | 계약 R16 상태 응답에 받은 시각이 없다 | `downloaded_us`(없으면 종결의 `delivered_us`)를 서버가 주면 "받기 완료 MM-dd", 없으면 "접수 …"(서버 요청: 목록에 `downloaded_us`) |
| S23-08 재요청 카드 | 캔버스는 남은 구간을 처음(12:00)부터 다시 계산 · 받은 막대 0 · "A 복구 뒤" | 클라이언트는 이미 검증한 파일 뒤부터(남은 구간 — 설계 S5-07 "남은 구간 재계산 → 확인 후 재요청") 다시 계산 · 이전 노드 이름은 세션이 주지 않아 "이전 노드" |
| S5-08 카드 제목 | 캔버스 자유 제목("정문 차량 출입 확인") 대신 "카메라 시각 · 형식" | 계약에 제목 칸이 없다 — 서버가 `title` 을 주면 그대로 쓴다 |
| S23-02 | 날짜 · 시각 칸이 한 칸(QDateTimeEdit) · 달력 단추 없음(칸의 ▾) · 빠른 선택에 "10/21 야간"(캔버스 예시) 없음 | 달력 부품(S4-02)은 재생 화면 모듈 안에 있어 다른 화면이 쓸 수 없다(공용 부품 — 달력 팝업을 ui/kit 로 옮겨 달라) |
| 모든 `?` | 캔버스는 제목 바로 옆, 클라이언트는 제목 줄 오른쪽 끝 | 공용 규칙(fidelity README · 디자인 시스템 11절 "모든 화면 같은 자리") |
| 상태 기호 | 캔버스 글리프(◔ ✓ ✕ ▲ ⇄) → SVG 아이콘 + 글자. "결재 대기 · 준비 · 받는 중" 은 circle-notch | 디자인 시스템 3절. 공용 아이콘에 clock · download · pause 가 없다(공용 부품 — 아이콘 더하기 요청) |
| 단계 알약 | 지난 단계 "✓" 는 글리프 | 알약 안 글(아이콘 자리 없음) — 작아 이모지 대체 위험 없음 |
| 위험 단추 | [반려 확정] 이 확인 대화 상자가 아닌 카드 안 확인 줄에 있음 | 캔버스 DCLogic(rj- 확인 줄)대로 — 줄 자체가 2차 확인 단계, 다른 단추와 16 떨어뜨림 |
| S23-01 트리 | 상자 모양은 CheckChip 과 같은 그림(캔버스는 브라우저 체크박스) — 빈 상자 · 켬 · 일부 · 비활성(흐리게) 모두 보임 | 화면 delegate(공용 QSS 를 건드리지 않음) |

## 7. 전후 이미지
- 10-26 2차(독립 검토 반영): 결재를 형식으로(S5 · S23) · S23 노드 전환 [B 에 있는 구간만 요청] = 새 노드 구간만 재요청 · 탭 숫자에서 본인 요청
  뺌 · 카드 순서 · 카드 끝 접수/받기 완료 · S23 트리 빈 상자. 예전 Download-after.png 에 레인 · 눈금이 빠진 까닭: 대기열 작업이 바뀔
  때마다(poll 20ms) 녹화 구간 레인을 다시 만들어, 새 부품이 보이기 전(지연 show)에 찍혔다 — 이제 조건이 같으면 레인을 다시 만들지 않고,
  찍기 시험이 레인 · 이름 · 요약 · 눈금이 보이는지 단언한다. S5 반출 요청 비교는 `-State '{"tab":"req"}'` 로 캔버스도 같은 탭을 그린다
- 10-26 다시 찍음: S5-06 저장 위치는 한 줄 mono(길면 가운데 "…", 원문 툴팁) · 최근 작업 · 대기열 제목은 끝 "…"(ElidedLabel) ·
  S23 찍기에 "⇄ 노드 전환" 카드(받는 중 노드 바뀜 → 다시 계산 상자 + [확인 · 이어받기])를 더해 캔버스 "로비 10/09 점심" 카드와 맞댐
- img/export/Export-new-before.png · Export-new-after.png
- img/export/Export-requests-before.png · Export-requests-after.png(after 는 캔버스도 반출 요청 탭 — `-State '{"tab":"req"}'`)
- img/export/Download-before.png · Download-after.png

## 8. 다룬 SB 흐름 · 시나리오(헤디드 — 돌리지 않음, 서버 R16 필요)
- SB3 끝 컷 · SB9 결재 — apps/nvr-client/e2e/scenarios/s5-sb3-export-approval.json
- SB13 녹화 다운로드 — apps/nvr-client/e2e/scenarios/s23-sb13-download.json
- 서버 준비 중 화면은 기존 s5-export.json · s23-download.json
