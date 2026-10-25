# S19 이벤트 규칙 — 대조 기록

## 1. 기준
- 보드: `EventRules.dc.html`(canvas.json 제목 "S19 이벤트 규칙(트리거 → 동작)") · 캔버스 1440×900 · 배율 1(클라이언트 PNG 해상도에서 읽음)
- 메모: canvas.json `n_s19` — S19-01 규칙 목록 · S19-02 트리거 · S19-03 조건 · S19-04 동작 · S19-05 시험 실행 · S19-06 실행 통계 · 삭제(끄기만 제안)
- 문서: 설계 문서 "S19 이벤트 규칙" 요소 표(S19-01 ~ S19-06) · 공통 규칙 · 화면 상태 6종 · 권한(event.rule.manage) · 위험 동작 규칙,
  디자인 시스템(토큰 · 글자 척도 · 버튼 3종 · 상태 기호 = SVG 아이콘 + 글자 · hex 금지)
- 서버 계약: PRD `GET · POST · PUT · DELETE /api/v1/event-rules`(아직 서버에 없음 → 404 이면 목록 '서버 준비 중' · 저장 실패로 남음),
  통계는 `GET /api/v1/alarms?from=&to=`(rule_id · count · state), 실제 출력 시험은 계약 제안 `POST /api/v1/event-rules/test`(없으면 "보내지 않음")
- 클라이언트: 브랜치 `cs/s19-rules` · 화면 폴더 `apps/nvr-client/src/screens/rules` ·
  비교 PNG 는 `tests/screens_rules/rules_grab_test.cpp`(offscreen · 가짜 서버 listen(0) · 캔버스와 같은 규칙 6개 · 알람 통계,
  `NVR_TEST_GRAB_DIR=<폴더>` 일 때만 PNG 저장) → `scripts/e2e-compare.ps1 -Board EventRules -Client <png>`

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S19-head | 머리줄(이벤트 규칙 · ? · 저장 상태 · 시험 실행 · 저장) | 있음 | 같음 | Toolbar 높이(공용) | 같음 | tb · ln · tx3/evt/okt | 저장됨 / ● 저장 안 됨 / ✓ 저장됨 HH:mm / ✕ 저장 실패 / ▲ 고칠 곳 N건 / 자물쇠 읽기 전용 (아이콘 + 글자) | 있음(캔버스 글 + 서버 API) | 같음 | [되돌리기](고스트) 추가 — 공통 규칙 '되돌리기' |
| S19-toast | 알림 띠(✓ … · ✕ 닫기) | 있음 | 머리줄 아래 | 같음 | '…' 꺼짐 · 저장하면 적용 / 삭제됨 · 감사 로그 기록 | okb · okt | check-circle-fill + 글자 | — | 같음 | |
| S19-01 | 규칙 목록 | 있음 | 왼쪽 300 | 300(캔버스 240~300) | 규칙 N · + 규칙 | pn · ln · sel · ac(선택 3px 왼쪽 선) | 우선순위 ◆/▲/● 아이콘(rect/evt/ac) · ● 사용(okt) / ○ 꺼짐(tx4) | 있음 | 같음 | 검색 · [선택 중지] · 행 체크 추가(일괄 중지 — 위험 동작 규칙) |
| S19-01 빈 상태 | 규칙 없음 | 있음 | 목록 칸 | — | "규칙 없음 · 카메라 이벤트는 기록만 되고 알람은 울리지 않습니다" + [+ 규칙] | ScreenState(공용) | — | — | 같음 | |
| S19-name · on · prio | 이름 · 사용 · 우선순위 | 있음 | 같음 | 이름 280 | 같음 | acb · act · ac | ● 사용 / ○ 꺼짐 아이콘, 우선순위 seg 아이콘 + 글자 | 있음(우선순위) | 같음 | |
| S19-02 | 트리거(하나라도) | 있음 | 첫 카드 | 늘림 24 | 라벨 + ONVIF 토픽(mono) · ✕ 빼기 | pn · ln · ln3 · tx3 | — | 있음 | 같음 | [+ 트리거] 옆 고르기(콤보) 추가 |
| S19-03 | 조건(모두) | 있음 | 둘째 카드 | 늘림 24 · 이름 열 44 | 카메라 · 시간 · 객체 · 지속 · 억제 · 무장 | tx3(이름) · tx | — | 있음 | 같음 | 줄을 누르면 값 입력 펼침 · [+ 조건] 추가 |
| S19-04 | 동작(순서대로) | 있음 | 셋째 카드 | 늘림 29 | 번호(mono) · 제목 · 설명 · ✕ | ln · tx3 · tx4 | — | 있음 | 다름(경미) | 카드가 좁아 제목 · 설명이 말줄임(아래 4절) |
| S19-05 | 시험 실행 패널 | 있음 | 카드 아래 | 같음 | 모의 / 실제 출력 포함 · 가상(최근) 이벤트 · 판정 · 단계 · 동작 태그 | ac 테두리 · okt/evt/rect · wl/wb | 단계 ✓/▲/✕ 아이콘 + 글자, 판정 ▲ 통과(무장 조건 제외) | 있음 | 같음 | |
| S19-05-realAsk | 실제 출력 확인 줄 | 있음 | 패널 머리 아래 | 같음 | "경광등 · 웹훅 · 메일이 실제로 나갑니다" · [실제로 실행] · [취소] | wb · wl · evt | triangle-fill + 글자 | — | 같음 | 실행마다 확인 |
| S19-06 | 최근 7일 통계 · 삭제 | 있음 | 맨 아래 | 같음 | 발동 · 알람 · ▲ 오경보 N (r%) · 전후 비교 · 규칙 삭제 | pn · evt · ac · rect | ▲ 30% 넘으면 triangle-fill + 글자 | 있음 | 같음 | |
| S19-06 삭제 창 | 규칙 삭제 확인 | 있음 | 가운데 | DangerConfirm(공용) | '이름' 규칙을 삭제합니다 · 영향 · 기록은 남음 · [삭제] [끄기만] [취소] | DangerConfirm | — | — | 다름(규칙) | 위험 동작 규칙대로 사유 + 대상 이름 입력이 더 있음(아래 4절) |

## 3. 화면 상태 대조표
캔버스 보드에는 '상태 보기' 버튼이 없다 — 설계 문서 공통 규칙의 6종으로 대조한다.

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 불러오는 중 | `reload()` 직후 `S19-state`·`S19-01-state` showLoading | 공용 ScreenState | 같음 | 시험 LoadsListAndFillsEditor |
| 빈 상태 | 규칙 0개 → "규칙 없음" + [+ 규칙] | 캔버스 noRules 와 같음 | 같음 | EmptyListOffersNewRule |
| 오류 | 목록 GET 5xx/연결 없음 → 오류 카드 + 다시 시도 | 공용 | 같음 | |
| 권한 없음 | 403 → 권한 없음 카드 · 권한 없는 세션 → 읽기 전용(입력 · 저장 · 삭제 · 실제 출력 비활성 + 툴팁) | 같음 | 같음 | ForbiddenIsNoPermission · InstallIntentAndReadOnly |
| 서버 전환 중 | SessionManager Reconnecting → "서버 전환 중 · 저장 잠김" + 입력 잠김 | 같음 | 같음 | |
| 저장 실패 | PUT/POST 실패 → `S19-failed` 띠(다시 저장 · 버리기) · 편집 유지 | 같음 | 같음 | SaveFailureKeepsEditAndRetries · MissingApiIsServerPendingButDraftWorks |

## 4. DCLogic 핸들러 대조표(17개)
| 핸들러 | 캔버스 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| setTheme | theme dark/light | AppBar 테마 버튼(공용) → ThemeManager · 화면 QSS 토큰 · 아이콘 다시 칠함 | 됨 | rules_grab_test(light PNG) |
| r.pick | sel=r · test idle · realAsk false | `selectRule` → setDraft(fresh): 시험 패널 닫음 · 확인 줄 닫음(편집 중이면 알림 후 무시) | 됨 | PickClosesTestAndToastCloses |
| tg.remove | 트리거 i 빼기 · save dirty | `S19-02-remove-i` → draft 트리거 빼기 · 저장 안 됨 | 됨 | RemoveTriggerAndActionAndExpandAction |
| ac.remove | 동작 i 빼기 · save dirty | `S19-04-remove-i` → draft 동작 빼기(펼침 당김) · 저장 안 됨 | 됨 | RemoveTriggerAndActionAndExpandAction |
| pr.pick | prio=k · dirty | `S19-prio-*` → 우선순위 · 알람 동작 제목 심각도 · 저장 안 됨 | 됨 | ToggleOnPriorityAndSaveStatus |
| save | save 'just'(✓ 저장됨 hh:mm) | `save()` → 검증 → PUT/POST → ✓ 저장됨 HH:mm + 알림 / 실패 띠 / 고칠 곳 | 됨 | EditAndSaveSendsPut · NewRuleIsPosted · ToggleOnPriorityAndSaveStatus |
| toggleOn | on 반전 · dirty | `S19-on` → enabled 반전 · ● 사용 / ○ 꺼짐 · 저장 안 됨 | 됨 | ToggleOnPriorityAndSaveStatus |
| runTest | test running → done | `runTest()` → 모의: running → done(최근 이벤트 또는 가상) / 실제: 확인 줄 | 됨 | DryRunUsesRecentEventAndSendsNothing · rules_grab_test |
| closeTest | test idle · realAsk false | `closeTest()` → 패널 숨김 · testState idle · 진행 중 결과 버림 | 됨 | RealOutputTestAsksEveryTimeThenPosts |
| modeMock | mode mock · realAsk false | `modeMock()`(모의 · 확인 줄 [취소]) | 됨 | RealOutputTestAsksEveryTimeThenPosts |
| modeReal | mode real · realAsk true | `modeReal()` → 확인 줄(읽기 전용이면 무시 · 버튼 비활성 + 툴팁) | 됨 | RealOutputTestAsksEveryTimeThenPosts · InstallIntentAndReadOnly |
| realGo | realAsk false · runTest | `realGo()` → POST /event-rules/test{real:true} → 실행함/실패/보내지 않음 태그 | 됨 | RealOutputTestAsksEveryTimeThenPosts · RealOutputWithoutServerApiSaysNotSent |
| askDelete | del true | `askDelete()` → DangerConfirm(영향 · 사유 · 이름 입력 · [끄기만]) | 됨 | DeleteNeedsReasonAndName |
| cancelDelete | del false | 창 [취소] → 아무것도 안 바뀜 | 됨 | DeleteDialogCancelChangesNothing |
| offInstead | on false · del false · 토스트 "… 꺼짐 · 저장하면 적용" | [끄기만] → enabled false · 저장 안 됨 · 같은 알림 | 됨 | DeleteDialogOffersTurnOffInstead · PickClosesTestAndToastCloses |
| doDelete | 규칙 빼기 · 첫 규칙 선택 · test idle · 토스트 "… 삭제됨 · 감사 로그 기록" | 확인 → DELETE {reason} → 목록에서 빼기 · 첫 규칙 · 시험 닫음 · 같은 알림 | 됨 | DeleteNeedsReasonAndName |
| closeToast | toast '' | `S19-toast-close` → 띠 숨김 | 됨 | PickClosesTestAndToastCloses |

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| 화면 전체 | 클라이언트는 설정 작업 공간 안(왼쪽 설정 탐색 열 · 위 탭) 페이지라 본문 폭이 캔버스보다 약 200px 좁다 | 공용 부품 — MainWindow 설정 작업 공간 배치(이 카드 범위 밖) |
| S19-04 | 동작 제목 · 설명이 말줄임(…) | 위 폭 차이 + 카드 늘림 비율 24:24:29 를 캔버스대로 지킴. 툴팁으로 전체 글 |
| S19-06 삭제 창 | 사유 · 대상 이름 입력이 있음, [삭제] 는 입력 전 비활성 | 설계 문서 위험 동작 규칙(영향 범위 + 사유 + 이름 입력) — 공용 DangerConfirm |
| S19-head | [되돌리기] 가 더 있음 | 공통 규칙(편집 화면의 되돌리기) |
| S19-01 | 검색 · [선택 중지] · 행 체크가 더 있음 | 설계 문서 S19-01 · 일괄 중지(위험 동작) |
| S19-05 | 가상 이벤트 대신 서버의 최근 맞는 이벤트를 쓰면 "최근 이벤트" 로 표시 | 시험을 실데이터로(없으면 가상) |
| S19-head [저장] | 바뀐 것이 없으면 비활성(회색) — 캔버스는 늘 주 버튼 색 | 공통 규칙(저장할 것이 없으면 비활성) · 시험 계약(ToggleOnPriorityAndSaveStatus) |
| S19-04 · S19-05 | 동작 제목이 "PTZ 프리셋" + 설명 "정문 PTZ-01 · 프리셋 2"(캔버스는 제목 한 줄 "정문 PTZ-01 프리셋 2"), 알람은 "알람 콘솔 · 심각"(캔버스 "◆ 심각") | 서버 계약의 동작 필드(type · camera · preset …)로 만든 글 — 기호는 우선순위 seg · 목록에만 둔다 |
| AppBar 지표 | CPU · GPU … 값이 '–' | 공용 AppBar · 시험에 지표 공급 없음 |

## 6. 전후 이미지
만드는 법: `NVR_TEST_GRAB_DIR=<폴더>` · `QT_QPA_FONTDIR=C:\Windows\Fonts`(offscreen 글꼴) 로
`ctest -R ^RulesGrab` → `scripts/e2e-compare.ps1 -Board EventRules -Client <폴더>\s19-*.png -State '{\"test\":\"done\"}'`
(PowerShell 5.1 에서 다른 powershell 로 넘길 때는 JSON 의 `"` 를 `\"` 로 — 아니면 상태가 무시되고 처음 화면이 그려진다).

- 시작(r1 선택): `img/rules/EventRules-start-before.png` · `-after.png` · 캔버스만 `-after-canvas.png`
- 시험 결과(모의 · 무장 ▲): `img/rules/EventRules-test-before.png` · `-after.png`
- 실제 출력 확인 줄: `img/rules/EventRules-realask-after.png`
- 삭제 창: `img/rules/EventRules-delete-before.png` · `-after.png`
- 밝은 테마: `img/rules/EventRules-test-light-before.png` · `-after.png`
