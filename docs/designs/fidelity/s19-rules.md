# S19 이벤트 규칙 — 대조 기록

## 1. 기준
- 보드: `EventRules.dc.html`(canvas.json 제목 "S19 이벤트 규칙(트리거 → 동작)") · 캔버스 1440×900 · 배율 1(클라이언트 PNG 해상도에서 읽음)
- 메모: canvas.json `n_s19` — S19-01 규칙 목록 · S19-02 트리거 · S19-03 조건 · S19-04 동작 · S19-05 시험 실행 · S19-06 실행 통계 · 삭제(끄기만 제안)
- 문서: 설계 문서 "S19 이벤트 규칙" 요소 표(S19-01 ~ S19-06 · 상태 줄 '읽기 전용 = 입력 잠김 · 저장 숨김') · 공통 규칙 · 화면 상태 6종 ·
  위험 동작 규칙(목록: 녹화 끄기 · 원본 마스킹 · 파기 · 잠금 해제 · 수동 전환 · 권한 축소 · 일괄 적용 · 지역 삭제 · 볼륨 제거 — 규칙 삭제는 들지 않음),
  디자인 시스템(토큰 · 글자 척도 · 버튼 3종 + danger · 상태 기호 = SVG 아이콘 + 글자 · hex 금지)
- 서버 계약: PRD `GET · POST · PUT · DELETE /api/v1/event-rules`(아직 서버에 없음 → 404 이면 목록 '서버 준비 중' · 저장 실패로 남음),
  통계는 `GET /api/v1/alarms?from=&to=`(rule_id · count · state), 실제 출력 시험은 계약 제안 `POST /api/v1/event-rules/test`(없으면 "보내지 않음").
  규칙 JSON 계약 제안(이번에 더함): 트리거 `{type:"camera.line", direction:"a_to_b|b_to_a|both"}` · `{type:"camera.io", input:"1"}`,
  `conditions.schedule.holidays`(공휴일 종일), 동작 값(record `clip` · preset `preset_name` `home_s` · relay `output_name` · webhook `name` `retries` ·
  notify `channel` `to` `address` `delay_min` · 새 종류 `audit` 감사 경보), 서버가 주는 `updated_us`(마지막 저장 시각 — 보내지 않음),
  `sop`(S16-03 대응 절차 체크리스트 — 화면은 개수만 보이고 받은 그대로 돌려보냄)
- 클라이언트: 브랜치 `cs/s19-rules` · 화면 폴더 `apps/nvr-client/src/screens/rules` ·
  비교 PNG 는 `tests/screens_rules/rules_grab_test.cpp`(offscreen · 가짜 서버 listen(0) · 캔버스와 같은 규칙 6개 · 알람 통계 · 어제 23:10 최근 이벤트,
  `NVR_TEST_GRAB_DIR=<폴더>` 일 때만 PNG 저장) → `scripts/e2e-compare.ps1 -Board EventRules -Client <png>`

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S19-head | 머리줄(이벤트 규칙 · ? · 저장 상태 · 시험 실행 · 저장) | 있음 | 같음 | Toolbar 높이(공용) | "저장됨 14:20"(서버 updated_us) / ● 저장 안 됨 / ✓ 저장됨 HH:mm / ✕ 저장 실패 / ▲ 고칠 곳 N건 / ⟳ 전환 뒤 저장 / 자물쇠 읽기 전용 | tb · ln · tx3/evt/okt | 아이콘 + 글자 | 있음(캔버스 글) | 같음 | [되돌리기](고스트) 추가 — 공통 규칙 '되돌리기'. 읽기 전용이면 [저장] · [되돌리기] 숨김 |
| S19-toast | 알림 띠(✓ … · ✕ 닫기) | 있음 | 머리줄 아래 | 같음 | "NAME 꺼짐 · 저장하면 적용" / "NAME 삭제됨 · 감사 로그 기록"(따옴표 없음, 캔버스 글) · 저장 때는 띠 없음 | okb · okt | check-circle-fill + 글자 | — | 같음 | |
| S19-01 | 규칙 목록 | 있음 | 왼쪽 262 | 262(캔버스 flex 1 1 260 → 1440 에서 262) | 규칙 N · + 규칙 · 행(기호 · 이름 · 사용/꺼짐 · 요약 한 줄) | pn · ln · sel · ac(선택 3px 왼쪽 선) | 우선순위 ◆/▲/● 아이콘(rect/evt/ac) · ● 사용(okt) / ○ 꺼짐(tx4) · 저장 안 한 편집본 ●(evt) | 없음(캔버스처럼) | 같음 | 검색 · [선택 중지] · 행 체크 · 머리 ? 를 뺐다(설계 S19-01 에 없음). rules.open {camera} 로 열면 카메라 칩만 |
| S19-01 요약 | 행 둘째 줄 | 있음 | 같음 | 한 줄 말줄임 | 구조에서 만든 글: "침입 · 라인 → 알람 · 녹화 · PTZ 프리셋 · 릴레이 · …" · "IO 입력 1 → 알람 · PTZ 프리셋 · 녹화" · "탬퍼 → 알람 · 메일 시설팀" · "로그인 실패 → 감사 경보 · 메일 보안관리자" · "모션 → 이벤트 녹화만" | tx3 | — | — | 다름(경미) | 캔버스 요약은 손으로 쓴 글(r1 녹화 생략 · r2 '팝업') — 아래 5절 |
| S19-01 빈 상태 | 규칙 없음 | 있음 | 목록 칸 | — | "규칙 없음 · 카메라 이벤트는 기록만 되고 알람은 울리지 않습니다" + [+ 규칙] | ScreenState(공용) | — | — | 같음 | |
| S19-name · on · prio | 이름 · 사용 · 우선순위 | 있음 | 같음 | 이름 280 | 같음 | acb · act · ac | ● 사용 / ○ 꺼짐 아이콘, 우선순위 seg 아이콘 + 글자 | 있음(우선순위) | 같음 | |
| S19-02 | 트리거(하나라도) | 있음 | 첫 카드 | 늘림 24 | "침입 감지" · "라인 통과 — 방향 A→B" · "IO 입력 1" + ONVIF 토픽(mono, 글자 어디서든 줄바꿈 = break-all) · ✕ | pn · ln · ln3 · tx3 | — | 있음 | 같음 | [+ 트리거] 는 글자 버튼만 — 누르면 그 자리에 고르기(콤보 · 더하기 · ✕). 라인 · IO 줄을 누르면 방향 · 입력 번호 |
| S19-03 | 조건(모두) | 있음 | 둘째 카드 | 늘림 24 · 이름 열 44 | 카메라 · 시간("매일 22:00 ~ 06:00 · 공휴일 종일") · 객체 · 지속 · 억제 · 무장 | tx3(이름) · tx | — | 있음 | 같음 | 줄을 누르면 값 입력 펼침. [+ 조건] 은 더할 것이 없으면 숨김(r1 은 캔버스처럼 없음) |
| S19-04 | 동작(순서대로) | 있음 | 셋째 카드 | 늘림 29 | 번호 · "알람 콘솔 ◆ 심각"(아이콘 + 글자) · "이벤트 녹화 + 클립 / −5초 · +30초" · "정문 PTZ-01 프리셋 2 / 30초 후 홈" · "릴레이 1 — 경광등 / 10초" · "알람 모니터 화면 전환 / 없으면 주 창 팝업" · "웹훅 → 통합관제 / 재시도 3회" · "메일 · SMS 당직자 / 5분 미처리 시" · ✕ 24 | ln · tx3 · tx4 | 우선순위 아이콘 + 글자 | 있음 | 다름(경미) | 글은 캔버스와 같다. 카드가 좁아(4절 · 5절) 설명부터 말줄임, 툴팁에 전체 글. [+ 동작] 은 글자 버튼 → 고르기 |
| S19-05 | 시험 실행 패널 | 있음 | 카드 아래 | 같음 | 모의 / 실제 출력 포함 · "최근 이벤트 주차 BulletCam7 · 침입 · 사람 · 4초 · 23:10" · 판정 · 단계 · 동작(대상까지: "정문 PTZ-01 프리셋 2" …) · 태그 | ac 테두리 · okt/evt/rect · wl/wb | 단계 ✓/▲/✕ 아이콘 + 글자, 판정 ▲ 통과(무장 조건 제외), 실행 중 circle-notch | 있음 | 같음 | 서버 최근 이벤트를 쓰면 "최근 이벤트"(없으면 "가상 이벤트") |
| S19-05-realAsk | 실제 출력 확인 줄 | 있음 | 패널 머리 아래 | 같음 | "경광등 · 웹훅 · 메일이 실제로 나갑니다" · [실제로 실행] · [취소] | wb · wl · evt | triangle-fill + 글자 | — | 같음 | 실행마다 확인 |
| S19-06 | 최근 7일 통계 · 삭제 | 있음 | 맨 아래 | 같음 | 발동 · 알람 · ▲ 오경보 N (r%) · 전후 비교 · 규칙 삭제 | pn · evt · ac · rect | ▲ 30% 넘으면 triangle-fill + 글자 | 있음 | 같음 | 시험 패널을 열어도 1440×900 안에 다 보임(grab 시험이 단언) |
| S19-06 삭제 창 | 규칙 삭제 확인 | 있음 | 화면 가운데 · 화면 전체 흐린 판(sh) | 카드 420 · 안쪽 18 · 간격 12 · 둥글기 10 · 테두리 ln3 · 그림자 sh | 규칙 삭제 / 'NAME' 규칙을 삭제합니다. / [bb·bl 상자] 최근 7일 발동 N회 · 대응 절차 N개 연결 / 지난 이벤트 · 알람 기록은 남습니다. / 잠시 멈추려면 삭제 대신 끄기를 쓰세요. / [삭제](빨강 danger) [끄기만] (빈칸) [취소] | pn · ln3 · sh · bb · bl · rec · tx3 | — | — | 같음 | 사유 · 이름 입력을 뺐다 — 규칙 삭제는 위험 동작 목록에 없다. 주 창 안의 자식 판(RuleDeleteDialog) |

## 3. 화면 상태 대조표
캔버스 보드에는 '상태 보기' 버튼이 없다 — 설계 문서 공통 규칙의 6종으로 대조한다.

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 시험 |
|---|---|---|---|---|
| 불러오는 중 | `reload()` 직후 `S19-state`·`S19-01-state` showLoading | 공용 ScreenState | 같음 | LoadsListAndFillsEditor |
| 빈 상태 | 규칙 0개 → "규칙 없음" + [+ 규칙] | 캔버스 noRules 와 같음 | 같음 | EmptyListOffersNewRule |
| 오류 | 목록 GET 5xx/연결 없음 → 오류 카드 + [다시 시도] → 다시 받음 | 공용 | 같음 | ServerErrorShowsErrorAndRetries(500 → 다시 시도 → Ready) |
| 권한 없음 | 403 → 권한 없음 카드 · 권한 없는 세션 → 읽기 전용(입력 잠김 · [저장] · [되돌리기] 숨김 · 삭제 · 실제 출력 비활성 + 툴팁) | 설계 S19 상태 줄과 같음 | 같음 | ForbiddenIsNoPermission · InstallIntentAndReadOnly |
| 서버 전환 중 | SessionManager Reconnecting → "⟳ 서버 전환 중 · 저장 잠김" + 입력 잠김 · [저장] 은 미뤄 둠("⟳ 전환 뒤 저장") → sessionRestored 에 다시 보냄. 보내는 중 연결이 끊겨도(0 · 503) 전환 뒤 다시 보냄 | 공통 규칙 '변경 잠김 · 전환 뒤 다시 보냄' | 같음 | SwitchingLocksInputsAndResendsAfter(실제 SessionManager · 가짜 서버 로그인 · reportConnectionLost) |
| 저장 실패 | PUT/POST 실패 → `S19-failed` 띠(다시 저장 · 버리기) · 편집 유지 | 같음 | 같음 | SaveFailureKeepsEditAndRetries · MissingApiIsServerPendingButDraftWorks |

## 4. DCLogic 핸들러 대조표(17개) — 시험은 모두 버튼 · 줄을 눌러서 한다
| 핸들러 | 캔버스 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| setTheme | theme dark/light | AppBar 테마 버튼(공용) → ThemeManager · 화면 QSS 토큰 · 아이콘 다시 칠함 · 삭제 창 그림자 | 됨 | ThemeChangeRepaintsIconsWithTokens(사용 · 심각 아이콘 화소 = 테마별 okt · rect) · rules_grab_test(light PNG) |
| r.pick | sel=r · test idle · realAsk false | 행 클릭 → 언제나 그 규칙으로. 시험 패널 · 확인 줄 닫음. 저장 안 한 편집본은 규칙마다 남아(행 ●) 다시 고르면 이어서 고침 | 됨 | PickWhileDirtySwitchesAndKeepsEdit · PickClosesTestAndToastCloses |
| tg.remove | 트리거 i 빼기 · save dirty | `S19-02-remove-i` → 빼기 · "● 저장 안 됨" | 됨 | RemoveTriggerAndActionAndExpandAction(글자 · 아이콘 · 토큰) · ValidationErrorsBlockSave |
| ac.remove | 동작 i 빼기 · save dirty | `S19-04-remove-i` → 빼기(펼침 당김) · "● 저장 안 됨" | 됨 | RemoveTriggerAndActionAndExpandAction |
| pr.pick | prio=k · dirty | `S19-prio-*` → 우선순위 · 알람 동작의 심각도 아이콘 + 글자 · 저장 안 됨 | 됨 | ToggleOnPriorityAndSaveStatus |
| save | save 'just'(✓ 저장됨 hh:mm) | [저장] → 검증 → PUT/POST → "✓ 저장됨 HH:mm"(알림 띠 없음) / 실패 띠 / 고칠 곳 / 전환 중이면 전환 뒤 | 됨 | EditAndSaveSendsPut · NewRuleIsPosted · ToggleOnPriorityAndSaveStatus · SwitchingLocksInputsAndResendsAfter |
| toggleOn | on 반전 · dirty | `S19-on` → 사용/꺼짐 · 목록 행도 바로 | 됨 | ToggleOnPriorityAndSaveStatus · EditAndSaveSendsPut |
| runTest | test running → done | [시험 실행] → running(circle-notch "실행 중…") → done | 됨 | DryRunUsesRecentEventAndSendsNothing(running 상태 · 아이콘 단언, 이벤트 응답 600ms 늦춤) |
| closeTest | test idle · realAsk false | 패널 ✕ → 숨김 · idle · 진행 중 결과 버림 | 됨 | RealOutputTestAsksEveryTimeThenPosts · DryRun… |
| modeMock | mode mock · realAsk false | [모의] · 확인 줄 [취소] | 됨 | RealOutputTestAsksEveryTimeThenPosts |
| modeReal | mode real · realAsk true | [실제 출력 포함] → 확인 줄(읽기 전용이면 비활성 + 툴팁) | 됨 | RealOutputTestAsksEveryTimeThenPosts · RealOutputWithoutServerApiSaysNotSent(버튼) · InstallIntentAndReadOnly |
| realGo | realAsk false · runTest | [실제로 실행] → POST /event-rules/test{real:true} → 실행함/실패/보내지 않음 | 됨 | RealOutputTestAsksEveryTimeThenPosts · RealOutputWithoutServerApiSaysNotSent(버튼) |
| askDelete | del true | [규칙 삭제] → 캔버스 모양 확인 창 | 됨 | DeleteButtonOpensCanvasDialogAndDeletes(버튼 · 제목 · 영향 · 안내 · 빨간 [삭제] · 버튼 순서 · 판 크기) |
| cancelDelete | del false | 창 [취소] → 아무것도 안 바뀜 | 됨 | DeleteDialogCancelChangesNothing(버튼 클릭) |
| offInstead | on false · del false · 토스트 "NAME 꺼짐 · 저장하면 적용" | 창 [끄기만] → 꺼짐 · 저장 안 됨 · 같은 알림 | 됨 | DeleteDialogOffersTurnOffInstead · PickClosesTestAndToastCloses |
| doDelete | 규칙 빼기 · 첫 규칙 · test idle · 토스트 "NAME 삭제됨 · 감사 로그 기록" | 창 [삭제] → DELETE → 첫 규칙 · 시험 패널 닫음 · 같은 알림 | 됨 | DeleteButtonOpensCanvasDialogAndDeletes(열린 시험 패널이 닫히고 idle) |
| closeToast | toast '' | `S19-toast-close` → 띠 숨김 | 됨 | PickClosesTestAndToastCloses |

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| 화면 전체(공용) | 설정 작업 공간의 왼쪽 설정 탐색 열(약 220) · 양옆 도크 열 2개(각 약 72, '…' · 띄우기 · 닫기) · 아래 상태 표시줄(24) 때문에 본문이 캔버스보다 약 360px 좁고 24px 낮다. AppBar 이름 'Open NVR'(캔버스 'NVR Client') · 본문 글꼴(캔버스 Pretendard/IBM Plex Sans KR, offscreen 은 Windows 글꼴)이 달라 글 폭이 다르다 | 공용 부품(MainWindow · AppBar · 상태 표시줄 · 테마 글꼴) — 이 카드 범위 밖. 공용 변경 요청으로 보고 |
| S19-04 | 동작 줄의 설명(일부 제목 끝)이 말줄임 — 글 자체는 캔버스와 같다 | 위 폭 차이로 동작 카드가 캔버스 290 → 약 254. 카드 비율 240:240:290 은 캔버스대로, 제목을 먼저 보이고 설명부터 줄인다(툴팁에 전체) |
| S19-01 요약 | r1 "침입 · 라인 → 알람 · 녹화 · PTZ 프리셋 · 릴레이 · 화면 전환 · …"(캔버스 "→ 알람 · 프리셋 · 릴레이"), r2 "→ 알람 · PTZ 프리셋 · 녹화"(캔버스 "→ 팝업 · …"), r4 "SMS 당직자"(캔버스 "SMS 당직") | 서버 계약(event_rules)에 요약 글 열이 없어 동작 구조에서 만든다 — 캔버스 요약은 손으로 고른 글. r3 · r5 · r6 은 같다 |
| S19-head | [되돌리기] 가 더 있음 · 바뀐 것이 없으면 [저장] 비활성(회색) | 공통 규칙(편집 화면 되돌리기 · 저장할 것이 없으면 비활성) |
| S19-02 · S19-03 · S19-04 | [+ …] 를 누르면 그 자리에 고르기(콤보 · 더하기 · ✕)가 펼쳐진다 | 캔버스 [+ …] 에는 핸들러가 없다 — 평소 모양은 캔버스와 같은 글자 버튼 |
| S19-03 r1 | 시간 줄이 두 줄("매일 22:00 ~ 06:00 · / 공휴일 종일") | 조건 카드 폭(위 공용 폭 차이) |
| S19-05 | 이벤트 줄 시각이 실제 최근 이벤트 시각 · "최근 이벤트" 표시 | 시험을 실데이터로(없으면 "가상 이벤트") |
| S19-head · S19-06 삭제 창 | 대응 절차 개수는 규칙 JSON `sop`(계약 제안), 저장 시각은 `updated_us`(계약 제안) — 서버가 주지 않으면 "연결된 대응 절차 없음" · "저장됨"(시각 없음, 이번 세션에 저장하면 그 시각) | PRD event_rules 열에 아직 없음 |
| AppBar 지표 | CPU · GPU … 값이 '–' | 공용 AppBar · 시험에 지표 공급 없음 |

## 6. 전후 이미지
만드는 법: `NVR_TEST_GRAB_DIR=<폴더>` · `QT_QPA_FONTDIR=C:\Windows\Fonts`(offscreen 글꼴) 로
`ctest -R ^RulesGrab` → `scripts/e2e-compare.ps1 -Board EventRules -Client <폴더>\s19-*.png -State '{\"test\":\"done\"}'`
(PowerShell 5.1 에서 다른 powershell 로 넘길 때는 JSON 의 `"` 를 `\"` 로 — 아니면 상태가 무시되고 처음 화면이 그려진다).
`-before` 는 직전 검토 때의 `-after`(검토자가 본 그림), `-after` 는 이번 수정 뒤.

- 시작(r1 선택): `img/rules/EventRules-start-before.png` · `-after.png` · 캔버스만 `-after-canvas.png`
- 시험 결과(모의 · 무장 ▲, `{"test":"done"}`): `img/rules/EventRules-test-before.png` · `-after.png`
- 실제 출력 확인 줄(`{"test":"done","mode":"real","realAsk":true}`): `img/rules/EventRules-realask-before.png` · `-after.png`
- 삭제 창(`{"del":true}`): `img/rules/EventRules-delete-before.png` · `-after.png` — 흐린 판 · 영향 상자 · 빨간 [삭제] · 버튼 배치가 캔버스와 같음
- 밝은 테마(`{"test":"done","theme":"light"}`): `img/rules/EventRules-test-light-before.png` · `-after.png`
