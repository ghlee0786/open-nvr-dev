# 결정 기록 — c6 S15 단축키 · 명령 팔레트

## 1. 'palette.open' 의도가 팔레트 인스턴스를 어떻게 얻나
- options: (a) AppController 에 연결 줄 추가 (b) ActionRegistry 에 '팔레트 요청' 신호를 더해 팔레트가 구독 (c) installShortcuts 에서 주 창의 자식 `CommandPalette` 를 findChild 로 찾아 `popupWithQuery` 호출
- chosen: (c). 팔레트를 못 찾으면 app.palette 동작을 trigger 한다.
- why: app_controller.cpp 는 이 카드가 고칠 수 없다. 조립이 팔레트를 `new CommandPalette(actions_, window_)` 로 주 창 자식으로 만들고 installAll 보다 먼저(97행 < 268행) 만들므로 찾을 수 있다. 레지스트리에 UI 신호를 넣는 것보다 범위가 작다. (pattern: reuse · follow-recommended)
- effect: 조립이 팔레트를 주 창 자식이 아닌 곳에 만들면 query 없이 app.palette 로만 열린다. 바꾸려면 ScreenContext 에 팔레트 포인터를 더하거나 레지스트리 신호로 바꾼다.

## 2. `popup()` 에 query 인자를 더하지 않고 `popupWithQuery(QString)` 를 따로 둠
- options: popup(const QString& = {}) 기본 인자 / 오버로드 / 다른 이름
- chosen: 다른 이름 `popupWithQuery`
- why: app_controller.cpp 가 `&CommandPalette::popup` 을 인자 없는 신호(AppBar::paletteRequested)에 잇는다 — 인자를 더하거나 오버로드하면 그 connect 가 컴파일되지 않는다.
- effect: 없음(추가 API).

## 3. 팔레트의 '화면' 결과
- options: (a) 탭을 '화면'으로 부름 (b) 새 종류 Kind::Screen + 화면 목록(설정 페이지 · 인자 없이 여는 의도)
- chosen: (b). `PaletteItem::Kind::Screen` · `setScreenSource` · `screenChosen` 를 더하고, 목록 표는 screens/shortcuts/install.cpp 의 `kScreens`(설정 페이지 8 · 의도 9). 설정 페이지는 등록됐는지, 나머지는 hasIntent 로 켜고, 없으면 비활성 + "준비 중 — 이 화면은 아직 설치되지 않았다" 툴팁.
- why: 목표가 '카메라 · 화면 · 동작 결과'를 요구. 다른 카드가 아직 합쳐지지 않아도 부르는 쪽이 동작해야 한다는 계약에 맞게 비활성으로 보인다. events.search · grid.edit · camera.diagnose 처럼 인자가 필요한 의도는 넣지 않았다(작업 공간 동작이 이미 있다). (pattern: broad)
- effect: 새 화면을 팔레트에 보이려면 kScreens 에 한 줄 더한다.

## 4. 비활성 동작을 고르면
- options: 닫고 무시(이전 동작 — trigger 가 비활성이면 무시) / 닫지 않고 이유 안내
- chosen: 실행 · 최근 기록 없이 팔레트를 그대로 두고 아래 안내 줄(paletteHint)에 "실행할 수 없음: <이름> — <이유>" 를 보인다. 행 툴팁에도 같은 이유.
- why: 공통 규칙 '권한 · 범위는 숨기지 않고 비활성 + 툴팁'. 키보드 사용자는 툴팁을 볼 수 없어 안내 줄을 더했다.
- effect: 안내 줄을 없애려면 activate() 의 비활성 분기만 고친다.

## 5. 충돌 규칙은 레지스트리의 기존 규칙(같은 범위 · 한쪽이 전역) 그대로
- options: 설계 S15-03 의 범위 위계(전역 ⊃ 라이브 ⊃ 그리드 ⊃ PTZ)로 바꿈 / 기존 유지
- chosen: 기존 유지
- why: 위계 규칙이면 기본 키 그리드 Ctrl+1~8 과 PTZ 프리셋 Ctrl+1~9 가 충돌한다(기본 키는 바꾸지 말라는 목표). 레지스트리의 범위 순서 우선(applyState)이 이미 같은 키의 모호함을 막는다.
- effect: 위계 규칙이 필요하면 action_registry.cpp 의 `clashes()` 만 바꾸고 PTZ 프리셋 기본 키를 'P 다음 숫자'로 옮기는 작업이 함께 필요하다.

## 6. 덮어쓰기 확인 방식
- options: DangerConfirm(이름 입력 · 사유) / 충돌 문장 + [덮어쓰기] 버튼을 한 번 더 누르게
- chosen: 새 키를 누르면 바로 바꾸지 않고 "⚠ <키> 은(는) '<범위 · 동작>' 이(가) 쓰고 있다. 덮어쓰면 그 동작은 키가 없어진다." 와 [덮어쓰기]를 보인다. 누르면 `ActionRegistry::forceUserKey` 가 상대 키를 비우고 한 번에 적용(keysChanged 1회 → 서버 저장 1회).
- why: 와이어프레임(충돌 칸 · ⚠ 충돌 표시)과 같고, 단축키는 되돌릴 수 있는 사용자 설정이라 DangerConfirm(되돌릴 수 없는 동작 전용) 대상이 아니다.
- effect: forceUserKey 는 레지스트리 공개 API — 다른 곳에서도 쓸 수 있다.

## 7. 전체 되돌리기 2차 확인
- options: DangerConfirm / QMessageBox / 와이어프레임의 확인 띠
- chosen: 확인 띠(S15-03-resetAsk) "⚠ 바꾼 키 n개를 기본값으로 되돌릴까요?" + [취소](포커스) [되돌리기]. 확인하면 `applyUserOverrides({})`.
- why: 와이어프레임 Shortcuts.dc.html 의 resetAsk 와 같다. 모달 창 없이 영상 · 알람이 계속 보인다.
- effect: 없음.

## 8. 단축키 도움말 덮개 여는 길
- options: '?' 키 전역 단축키 추가 / 기존 help.shortcuts(F1) + 페이지의 [단축키 도움말] 버튼
- chosen: 기존 동작 help.shortcuts(F1)에 덮개를 잇고(누르면 열고 다시 누르면 닫음), S15 페이지의 [단축키 도움말] 버튼과 팔레트의 '단축키 도움말' 동작으로도 연다. 새 '?' 단축키는 만들지 않았다.
- why: '?' 를 ApplicationShortcut 로 잡으면 입력 칸에서 '?' 를 칠 수 없다. 기본 동작 id · 키는 바꾸지 않는다는 목표에 맞다. 와이어프레임 Help.dc.html 의 '?' 도움말 아이콘은 Toolbar::setHelp(HelpButton)로 페이지 머리 오른쪽 끝에 두었다.
- effect: '?' 키가 필요하면 새 동작(Scope::Global, 기본 키 Shift+/)을 install.cpp 에서 add 하고 toggle 에 잇는다.

## 9. 메뉴 '도구 › 단축키' 를 넣지 않음
- options: addMenuAction("도구", …) / 넣지 않음
- chosen: 넣지 않음
- why: tests/app/app_test.cpp(ScreensInstalledAfterLoginBuildMenu)가 로그인 뒤 하위 메뉴 수 2 · '도구' 메뉴 항목 1개를 고정해 두었다 — 다른 화면 카드(discovery · event_search · playback)도 같은 이유로 넣지 않았다. 설정 목록 '도구 › 단축키' · 팔레트 '화면' 결과 · 도움말 덮개의 [단축키 바꾸기…] 로 연다.
- effect: 시험이 풀리면 install.cpp 에서 동작 하나를 add 하고 addMenuAction("도구", id) 한 줄을 더한다.

## 10. 저장 버튼 없이 바로 적용
- options: 와이어프레임처럼 [저장] 을 눌러 한꺼번에 / 바꾸면 바로 적용
- chosen: 바로 적용. 저장 상태는 LayoutSync.dirty 로 "✓ 서버에 저장됨" / "● 저장 대기 — 이 PC 에 임시 적용, 연결되면 서버에 올린다"(S15-02-save).
- why: 기존 구조에서 레지스트리 keysChanged → AppController 가 layout.shortcuts 로 서버에 올린다(0.5초 디바운스 · 오프라인 캐시 · 재시도). 레지스트리는 충돌을 허용하지 않으므로 '충돌 n건 · 저장할 수 없음' 상태가 생기지 않는다. 설계의 '실패하면 이 PC 임시 적용 + 다시 시도' 는 LayoutSync 가 이미 한다.
- effect: 모아서 저장이 필요하면 페이지가 로컬 사본을 들고 [저장] 때 applyUserOverrides 로 넣게 바꾼다.

## 11. S15-04 입력 장치(조이스틱 · CCTV 키보드)는 이번 범위 밖
- options: 자리만 만들기 / 빼기
- chosen: 빼기
- why: 목표 (1)(2) 목록에 없고 장치 입력 계층이 클라이언트에 없다 — 가짜 데이터로 채우지 않는다는 공통 규칙.
- effect: 나중 카드에서 S15 페이지 아래에 구역을 더한다.

## 12. 추가 지시 — 기존 기반(main 407d171, factory f-20261024-002920-8040 c8) 위에 얹기
- options: (a) 레지스트리 · 팔레트를 새로 만들거나 갈아엎기 (b) 407d171 의 ActionRegistry · CommandPalette 를 그대로 두고 S15 에 필요한 것만 더하기
- chosen: (b). 확인: `git merge-base --is-ancestor 407d171 HEAD` → 조상. `git diff 407d171 HEAD --stat -- apps/nvr-client/src/actions apps/nvr-client/tests/actions` → 6파일 +219/−11. 지운 11줄은 팔레트 주석 · 여백 상수(8 · 6 → ui/metrics) · 비활성 동작 trigger 주석뿐이고, 기존 API · 동작 id · 기본 키 · 검색 점수 · 최근 항목 · Ctrl+K 연결(c8 결정 7)은 그대로다.
  더한 것: 레지스트리 `forceUserKey` · `isCustomized` · `def`(기존 `findConflict` · `applyState` · keysChanged 위에서 동작), 팔레트 `Kind::Screen` · `setScreenSource` · `screenChosen` · `popupWithQuery` · `disabled_reason` · 결과 없음 · 안내 줄. c8 의 기존 시험은 하나도 고치지 않고 시험만 더했다.
- why: 추가 지시가 '새로 만들지 말고 그것 위에' 를 요구하고, 이 카드는 처음부터 그 코드를 읽고 확장했다. (pattern: reuse)
- 남은 갈림: `forceUserKey` 는 `setUserKey(상대, {})` + `setUserKey(id, key)` 두 번으로도 같은 결과를 낼 수 있다. 한 번에 적용해 keysChanged · 서버 저장을 한 번만 내려고 작은 도우미로 더했다(기존 충돌 판정 `findConflict` 를 그대로 쓴다).
- effect: 기반 동작은 바뀌지 않는다. forceUserKey 를 빼려면 shortcuts_page.cpp 의 overwrite() 를 setUserKey 두 번으로 바꾸고 시험 ForceUserKeyClearsConflicts 를 지운다.
