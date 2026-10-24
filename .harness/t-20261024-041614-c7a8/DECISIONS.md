# DECISIONS — c9 멀티 모니터 창 관리(탭 분리 · 화면 식별 · 복원)

## 1. "geometry 일치" 의 뜻
- options: (a) 기억한 geometry 와 똑같은 화면 · (b) 가장 많이 겹치는 화면(디자인 S3-04 "좌표 겹침")
- chosen: (a) 정확히 같은 [x,y,w,h]
- why: 카드 문구가 "geometry 일치" 다. (b) 는 모니터가 빠졌을 때 옆 모니터를 "같은 모니터" 로 잘못 고를 수 있어, 못 찾으면 주 모니터로 보내는 규칙과 부딪힌다.
- effect: `screen_ref.cpp` 의 `resolveScreen` 세 번째 단계만 바꾸면 (b).

## 2. 같은 serial · name 후보가 여럿일 때 · serial 도 같은 규칙인가
- options: (a) 이름에만 index → geometry 규칙 · (b) 시리얼이 겹칠 때도 같은 규칙
- chosen: (b). "geometry 가 가까운 것" = 화면 중심 거리가 가장 짧은 것.
- why: 시리얼을 빈 값 · "0" 으로 똑같이 보고하는 모니터가 있다. 같은 함수(`pickAmong`)를 쓰므로 코드가 늘지 않는다.
- effect: `pickAmong`.

## 3. windowsChanged 의 모양
- options: (a) `windowsChanged(nlohmann::json)` · (b) 인자 없는 `windowsChanged()` + `toJson()`
- chosen: (b)
- why: 이 저장소의 신호에는 json 인자가 하나도 없다(`LayoutModel::windowsChanged()` 도 인자 없음 + `windows()` 조회). json 을 신호 인자로 쓰면 QMetaType 등록 · QSignalSpy 가 걸린다.
- effect: 조립(c11)은 `connect(mgr, &WindowManager::windowsChanged, [=]{ model->setWindows(mgr->toJson()); })`.

## 4. 새로 분리한 창의 크기 · fullscreen 인자
- options: (a) 대상 화면 최대화 · (b) 전체 화면 · (c) 대상 화면의 80% 크기로 가운데, 창 모드
- chosen: (c). `detachTab(tab, step)` 에는 fullscreen 인자를 두지 않는다 — 전체 화면은 창에서 바꾸면(F11 등) WindowStateChange 로 기억된다.
- why: 디자인 S3-03 이 "보낸 뒤 전체 화면" 을 따로 둔 것은 기본이 전체 화면이 아니라는 뜻. 최대화는 오프스크린 플랫폼에서 실제 화면으로 끌려가 가짜 화면 목록 시험이 성립하지 않는다.
- effect: `window_manager.cpp` 의 `fitRect`(rect 가 없을 때 0.8).

## 5. 기억한 창 자리(rect)를 다른 좌표의 같은 모니터로 옮길 때
- chosen: rect 는 가상 데스크톱 좌표로 저장하고, 복원 · 이동 때는 "기억한 화면 왼쪽 위 기준 오프셋 + 크기" 를 대상 화면에 옮긴 뒤 화면 안으로 줄이고 당긴다. 해상도 비율 보정(S3-04)은 하지 않는다.
- why: 다른 PC 에서 같은 모니터가 다른 좌표에 있어도(SB2) 화면 안 같은 자리에 뜬다. 비율 보정은 카드 범위 밖.
- effect: `fitRect`.

## 6. 실행 중 빠진 모니터의 창(displaced)을 사용자가 옮기면
- chosen: 주 모니터 안에서 옮기는 것은 무시(원래 화면을 계속 기억), 주 모니터가 아닌 화면으로 옮기면 그 화면을 새로 기억한다. 모니터가 돌아오면(ScreenSource::changed) 기억한 화면 · 자리 · 전체 화면으로 되돌린다.
- why: 목표 "toJson 에는 원래 screen 이 남음 · 돌아오면 원래 화면으로". 화면 변경 때 refresh 를 먼저 하지 않는 것은 OS 가 이미 창을 주 모니터로 옮겼을 수 있어서다.
- effect: `WindowManager::refresh` · `onScreensChanged`.

## 7. restore 를 열린 창이 있을 때 부르면 / 같은 탭 spec 이 둘이면
- chosen: 열린 창을 먼저 모두 되붙이고(tabReattached) 새로 연다. 같은 탭의 뒤 spec 은 버린다. contentFactory 가 widget 을 주지 않는 탭(지워진 탭)의 spec 도 버린다. kind 가 "tab" 이 아니면 그대로 보존(왕복만).
- why: 한 탭 = 창 하나. 지워진 탭의 창을 기억할 이유가 없다.
- effect: `WindowManager::restore`.

## 8. 계약 밖에 더한 것
- `ScreenResolution{index, match}`(resolveScreen 이 어떻게 찾았는지 — Primary 면 못 찾음), `WindowManager::windowForTab`, `setDebounceMs`, 창의 `WA_QuitOnClose=false`.
- why: 못 찾음 판정이 복원 · displaced 규칙에 필요하고, 조립(c11)이 "이 탭이 분리돼 있나" 를 물어야 한다. WA_QuitOnClose 를 끄지 않으면 메인 창을 닫아도 분리 창 때문에 앱이 끝나지 않는다.
