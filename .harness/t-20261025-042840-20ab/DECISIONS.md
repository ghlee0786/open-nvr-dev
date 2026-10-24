# 결정 기록 — c10 S3 분리 창 · 멀티 모니터 배치

## 1. "창 › 창 배치" 메뉴 항목을 넣을까
- options: ScreenHost::addMenuAction("창", "monitors.arrange") 로 넣기 / 넣지 않고 Ctrl+Shift+W · 명령 팔레트로만 열기
- chosen: 넣지 않았다. 동작 `monitors.arrange`(Ctrl+Shift+W, 전역)만 등록했다.
- why: `tests/app/app_test.cpp` 의 `ScreensInstalledAfterLoginBuildMenu` 가 메인 메뉴의 하위 메뉴 수를 2개(시험이 직접 더한 파일 · 도구)로 단언한다. 이 카드는 그 파일을 고칠 수 없다(c6 · c8 도 같은 이유로 넣지 않음).
- effect: 필요한 변경 — app_test 의 그 단언을 "시험이 더한 메뉴가 있다" 로 바꾸면 `screens/multimonitor/install.cpp` 에 `ctx.host->addMenuAction(QStringLiteral("창"), multimonitor::kArrangeId);` 한 줄을 더한다.

## 2. "모니터 N 으로 보내기" 동작을 몇 개 등록하나
- options: 모니터 수만큼 그때그때 / 고정 개수(4 · 9)
- chosen: `window.send.1` … `window.send.4` 고정, 키 없음. 번호 = 창 배치 화면의 번호(연결된 화면 목록 순서 → 기억만 하는 화면).
- why: ActionRegistry 는 등록만 하고 지우지 않으며 단축키 목록(S15)에 모두 보인다. 관제석은 대개 4대 이하. 창 배치 화면의 탭 메뉴는 모니터 수만큼 버튼을 만들어 4대를 넘어도 보낼 수 있다.
- effect: `window_actions.h` 의 `kSendSlots` 만 바꾸면 된다. 연결 여부는 동작의 동적 속성 `connected` · `monitorName` 으로 알린다 — setEnabled 는 범위(Scope) 관리와 겹쳐 쓰지 않았다.

## 3. 탭 메뉴 동작이 어느 탭에 쓰이나
- options: 활성 탭만 / QAction::data() 에 탭 id
- chosen: data() 에 탭 id 가 있으면 그 탭(쓰고 나면 비운다), 없으면 활성 탭.
- why: 탭 바 오른쪽 클릭은 활성 탭이 아닌 탭에도 열린다. c6 이 메뉴를 띄우기 전에 `action->setData(tab)` 만 하면 된다. 단축키로 부르면 활성 탭.
- effect: c6 의 `LivePage::tabMenu` 에서 `ctx.actions->action("window.send.N")` 등을 `setData(tab)` 한 뒤 메뉴에 넣는다.

## 4. "보낸 뒤 전체 화면" 을 어디에 기억하나
- options: 서버 레이아웃 / 이 PC 의 client.ini / 기억 안 함
- chosen: client.ini `monitors/send_fullscreen`, 처음 값 켬(캔버스 기본값).
- why: 모니터 구성에 딸린 PC 별 습관이고, 레이아웃 형식(서버 계약)을 바꾸지 않아도 된다.
- effect: 동작 `window.send.fullscreen`(체크형). 서버로 옮기려면 WindowActions 의 읽기 · 쓰기 두 곳만 바꾼다.

## 5. 기억 지우기의 뜻
- options: 분리 창을 모두 닫기 / 기억(화면 · 자리 · 모드)만 비우고 창은 두기
- chosen: `WindowManager::forgetScreens()` — windows[] 의 screen 을 {} · rect 없음 · fullscreen false 로. 지금 창은 그대로, 사용자가 그 창을 옮기거나 다시 보내기 전까지 지금 자리를 다시 적지 않는다.
- why: 캔버스 문구 "다음 실행부터 모든 창이 주 모니터에". 빈 기억은 복원 때 resolveScreen 이 주 모니터 · 창 모드로 연다.
- effect: 창도 닫고 싶으면 forgetScreens 뒤 reattach 를 부르면 된다.

## 6. 모니터 역할 · 알람 모니터(캔버스 오른쪽 "역할" 칸)
- options: 만들기(저장 자리 필요) / 빼기
- chosen: 뺐다. 이 카드 목표는 배치도 · 창 목록 · 탭 메뉴 동작이고, 알람 모니터를 둘 저장 자리(레이아웃 필드 또는 client.ini)와 알람 화면 쪽 소비자가 아직 없다. 가짜로 두지 않았다.
- effect: 비교 이미지에서 오른쪽 "역할 [일반][알람 모니터]" 줄이 빠져 있다. 알람 카드가 저장 자리를 정하면 `ArrangeScreen::buildSide` 의 모니터 정보 아래에 더한다.

## 7. 저장 상태 글자
- options: LayoutSync 에 실패 신호 추가(소유 밖) / dirty 가 오래 이어지면 실패로 보기
- chosen: dirty(올리지 못한 바뀐 내용이 이 PC 캐시에 있음)가 3초 넘게 이어지면 "⚠ 저장 안 됨 · 이 PC 에 임시 기억", 그 전엔 "저장 중…", 올라가면 "✓ 서버에 저장됨 HH:MM".
- why: LayoutSync 는 실패 신호가 없다(c9 와 같은 사정). dirty 동안 캐시에 남으므로 "이 PC 에 임시 기억" 은 사실이다.
- effect: LayoutSync 에 실패 신호가 생기면 `ArrangeScreen` 의 save_timer_ 대신 그것으로.

## 8. 메인 창 줄의 "결과"
- chosen: "—". 메인 창 자리는 WindowManager 가 기억하지 않아(다른 영역) 복원 결과가 없다. 캔버스는 "✓ 시리얼 일치".

## 9. 병합 뒤 실패 1건(되돌려진 앞 시도)을 어떻게 다루나
- options: 앞 시도를 그대로 다시 올리기 / 새로 쓰기 / 앞 시도를 되살리고 시간에 민감한 시험만 단단히
- chosen: 앞 시도(6ad0029)의 파일을 그대로 되살리고, `tests/screens_multimonitor` 의 고정 80ms 대기 두 곳을 조건 대기로 바꿨다(창 수 글자 "창 2" · 끌어 놓은 창 상자의 부모). 끌기 시험은 디바운스가 끝난 뒤 창 상자를 잡는다.
- why: 병합 판(= 지금 이 작업 공간과 같은 트리)에서 `scripts/check.ps1` 을 다시 돌리니 740개 모두 통과했다. 실패 이름은 하네스 출력이 잘려 알 수 없다. 이 저장소에는 부하 때 흔들리는 소유 밖 시험(`MediaServerTest.LiveLatencyP99IsRecorded` · `RtspClientAuth.CredentialsAndFastReconnectCache`, t-20261024-095136-14d1 PLAN)이 알려져 있다. 그래도 이 카드의 시험 중 고정 시간에 기대는 곳을 없앴다.
- effect: 다시 실패하면 그 시험 이름으로 원인을 본다. 부하 시험은 `.harness/t-20261025-042840-20ab/stress.sh`.
