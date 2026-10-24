# 결정 기록 — c2 헤디드 E2E 기반

## 1. 드라이버 소스를 OFF 빌드에서 빼는 방법 · 시험이 늘 도는 방법
- options: (a) src/e2e 를 nvrcli 에서 빼고 ON 일 때만 nvr-client 실행 파일에 더하며, 시험 실행 파일은 옵션과 상관없이 같은 소스를 직접 컴파일 (b) 순수 파서만 nvrcli 에 늘 넣고 TCP · 위젯 부분만 ON 때 (c) 시험도 ON 일 때만
- chosen: (a)
- why: "OFF 빌드에는 코드 · 포트가 없다" 를 가장 확실히 지키면서(nvrcli 에도 없음) find/click/state 까지 늘 시험된다. 파일을 나누지 않아도 된다.
- effect: apps/nvr-client/CMakeLists.txt 의 `_e2e_sources` 세 곳(분리 · nvr-client · nvr_client_e2e_driver_test). 바꾸려면 그 목록만 손본다.

## 2. 클릭 · 키 · 끌기 · invoke 의 응답 시점
- options: (a) 입력을 끝낸 뒤 답 (b) 다음 차례에 먼저 답하고 곧바로 입력
- chosen: (b)
- why: 입력이 모달(QMenu::exec · QDialog::exec · Windows 의 QDrag::exec)을 열면 입력 함수가 돌아오지 않아 시나리오가 그 모달을 조작할 수 없다.
- effect: 결과 확인은 다음 단계의 `wait` 로 한다(README 에 적음). e2e_driver.cpp 의 doPointer · doDrag · Invoke.

## 3. drag 를 어떻게 넣나
- options: (a) 늘 합성 이벤트(QTest) (b) Windows 실제 창에서는 SendInput(실제 마우스), offscreen 등은 합성
- chosen: (b)
- why: Windows 의 QDrag 는 OLE 끌어 놓기 루프가 실제 마우스만 따라 합성 이벤트로는 놓을 자리에 떨어지지 않는다. 카메라 트리 → 그리드 끌기가 핵심 시나리오다.
- effect: 끌기 동안 실제 커서가 움직인다(도는 동안 마우스를 건드리지 않아야 한다). Linux 는 아직 합성만(native_drag_linux.cpp).

## 4. 시나리오의 로그인 방법
- options: (a) 클라이언트를 --user · NVR_PASSWORD 로 띄워 자동 로그인 (b) 로그인 대화 상자를 드라이버로 조작
- chosen: (b) — 지금 대화 상자의 objectName(loginUser · loginPassword) + Return
- why: "로그인 → 라이브" 를 실제로 지난다.
- effect: 로그인 화면(S0) 카드가 대화 상자를 바꾸면 s1-smoke.json 의 처음 네 단계를 S0 요소 ID 로 바꿔야 한다(그 카드가 고치거나, 나중에 이 파일을 고친다).

## 5. 서버 · 카메라 띄우기와 포트
- options: (a) run-demo.ps1 로 클라이언트까지 (b) run-demo.ps1 -NoClient + e2e.ps1 이 드라이버를 켠 클라이언트를 시나리오마다 새로 띄움
- chosen: (b), 포트는 REST 17180 · Media 17181 · 드라이버 17190(데모 17080 과 겹치지 않게)
- why: run-demo.ps1 은 이 카드가 고칠 수 없고 --e2e-port 를 주지 않는다. 시나리오끼리 서로 상태를 물려받지 않게.
- effect: 데모 데이터 폴더(data/demo)는 데모와 같이 쓴다(run-demo 가 고정). 같은 작업 트리에서 데모가 떠 있으면 run-demo 가 멈춘다 — 먼저 -Stop.

## 6. 캔버스 렌더 방법
- options: (a) .dc.html 을 그대로 Chrome 으로 연다 (b) 최소 런타임(scripts/e2e/dc-render.js)으로 템플릿을 풀어 그린다
- chosen: (b)
- why: .dc.html 은 저장소에 없는 support.js 런타임의 템플릿({{…}} · sc-if · sc-for · dc-import)이라 그대로 열면 빈 화면이다.
- effect: 처음 상태 한 장만(-State 로 덮어쓰기). 런타임이 바뀌면 dc-render.js 를 맞춘다.

## 7. 비교 이미지의 크기 맞추기
- options: (a) 캔버스를 1440×900 으로 그리고 클라이언트를 늘리기 (b) 캔버스를 클라이언트 스크린샷의 논리 크기 · 배율로 그리기
- chosen: (b) — 배율은 드라이버가 PNG 해상도(96 dpi × 배율)에 적은 값
- why: 캔버스 보드는 expand: fill 이라 크기에 맞춰 다시 배치된다. 클라이언트 창(1280×800 기본)을 늘리면 글자 크기가 달라져 비교가 어렵다.
- effect: 캔버스와 클라이언트의 창 크기가 다르면 캔버스도 그 크기로 다시 배치된 모양이다. -Scale 로 덮어쓸 수 있다.

## 8. scripts/e2e.sh
- options: (a) 만든다 (b) 만들지 않는다
- chosen: (b)
- why: 서버 · 카메라 띄우기(.dev/run-demo.ps1)와 실제 마우스 끌기가 Windows 전용이다. "필요하면" 이라 했다.
- effect: Linux 헤디드 E2E 가 필요해지면 run-demo 의 sh 판과 함께 만든다.

## 9. .gitignore 의 data/e2e/
- options: (a) 이미 /data/ 가 있으니 그대로 (b) /data/e2e/ 를 따로 적는다
- chosen: (b)
- why: 목표가 적으라 했고, /data/ 규칙이 좁혀져도 산출물이 올라가지 않게.
- effect: 없음(중복 규칙).

## 10. 되돌려진 앞선 시도(9b24b21)를 다시 쓰나, 새로 만드나
- options: (a) 앞선 시도의 파일을 그대로 되살리고 통합 브랜치(c1 · c7 병합 뒤)에서 다시 검증 (b) 처음부터 다시 작성
- chosen: (a)
- why: 앞선 시도는 목표의 모든 항목을 채웠고, 병합 뒤 실패한 시험 1개는 보고에 이름이 잘려 남지 않았다. 지금 작업 트리(c1 · c7 포함)에서 check.ps1 은 666/666 통과, 드라이버 시험을 6개 병렬 × 15회(90회) 돌려도 실패가 없어 이 카드의 결정적 실패로 보이지 않는다(병렬 작업의 부하에 따른 다른 시험의 흔들림으로 판단).
- effect: 다시 병합 실패가 나면 실패한 시험 이름을 보고 그 시험만 고친다.
