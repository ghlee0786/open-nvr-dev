# 결정 기록 — c14 S8 카메라 검색 · S9 기능 조사 · 채널 선택

## 1. 마법사를 어디에 띄우나(주 창 덮개 vs 설정 페이지)
- options: (a) S3 처럼 주 창 위 덮개로 띄우고 설정 페이지는 따로 둠 · (b) 마법사 위젯 하나를 설정 페이지 "discovery" 로 두고 camera.add · Ctrl+Shift+D 는 `settings.open {page:"discovery"}` 로 연다
- chosen: (b)
- why: 캔버스의 AppBar 가 '설정' 작업 공간을 켠 채 마법사를 그리고, 목표가 설정 페이지 discovery(addSettingsPage)를 요구한다. 같은 화면을 두 곳에 두지 않아 코드도 하나다.
- effect: 마법사 왼쪽에 설정 목록(settingsNav)이 함께 보인다(캔버스엔 없음). 덮개로 바꾸려면 `install.cpp` 에서 `DiscoveryWizard` 를 `host->overlayParent()` 자식으로 만들고 camera.add 가 그것을 띄우게 하면 된다(위젯은 그대로).

## 2. "카메라 › 카메라 추가" 메뉴 항목
- options: (a) `addMenuAction("카메라", "camera.add")` · (b) 넣지 않고 Ctrl+Shift+D · 명령 팔레트 · 설정 목록 · camera.add 의도로만 연다
- chosen: (b)
- why: `tests/app` 의 `ScreensInstalledAfterLoginBuildMenu` 가 주 메뉴의 하위 메뉴 수를 2개로 고정해 두어, 화면 모듈이 메뉴를 하나라도 더하면 기존 시험이 깨진다(c8 · c12 도 같은 이유로 보류).
- effect: 동작 `camera.add`(이름 "카메라 추가", Ctrl+Shift+D, 전역)는 등록되어 팔레트 · 단축키로 쓰인다. 시험이 풀리면 `install.cpp` 에 `host->addMenuAction(QStringLiteral("카메라"), QStringLiteral("camera.add"))` 한 줄을 넣는다. **고칠 곳(다른 카드)**: `apps/nvr-client/tests/app/app_test.cpp` 의 하위 메뉴 수 단언.

## 3. "채널 선택"의 뜻
- options: (a) 멀티 센서 카메라의 영상 채널(video source)마다 카메라로 등록 · (b) 프로파일 사다리에서 녹화 · 라이브 스트림(채널)을 고르는 것
- chosen: (b)
- why: 캔버스 S9-03 도움말이 "녹화 채널은 항상 받고, 라이브는 … 사다리에서 고릅니다" 로 쓰고, 서버의 등록 전 조사(`POST /discovery/probe`)는 video source 별 프로파일을 나눠 주지 않는다(`io.video_sources` 개수만). 멀티 센서는 비고에 "멀티 센서 n채널" 로만 알린다.
- effect: 녹화 · 라이브 칸을 누르면 `record_profile` · `live_profile` 이 바뀌어 등록 본문에 실린다. 채널별 등록은 **서버 필요: probe 결과의 media_profiles[].video_source_token** 이 생기면 S9 에 채널 체크를 더한다.

## 4. 이미 등록된 카메라 · e2e 의 S9 시나리오
- options: (a) 캔버스대로 등록된 줄은 고를 수 없음 · (b) 등록된 줄도 다시 조사용으로 고를 수 있음
- chosen: (a). e2e 의 S9 시나리오는 직접 입력에 `127.0.0.2:18081`(등록된 `127.0.0.1` 과 다른 루프백 주소 — `localhost` 는 서버 조사가 닿지 않아 '응답 없음' 이 됐다)을 넣어 실서버 조사를 끝까지 보고, [다음: 지역 · 그룹](등록)은 누르지 않는다.
- why: 데모 · e2e 서버는 더미 카메라 10대가 모두 등록돼 있어 새 카메라가 없다. 등록까지 누르면 같은 `data/demo` 를 쓰는 다른 시나리오의 카메라 수가 매번 늘어난다. 등록 본문 · 다음 단계 의도는 오프스크린 시험(가짜 REST)이 본다.
- effect: 직접 입력의 같은 카메라 판정은 host · 포트(와 EPR) 글자 비교라 이름 · 주소를 바꿔 쓰면 같은 카메라로 알아보지 못한다. MAC · serial 비교를 더하려면 `noteFor` 에 `cameras[].mac` 비교를 넣는다.

## 5. 서버에 없는 요소를 어떻게 보이나
- options: (a) 요소를 빼기 · (b) 자리는 두고 끈 채 `screenState=server_pending` 속성 + 툴팁 · 도움말에 필요한 서버 항목
- chosen: (b) — c12 의 `S6-01-state` 와 같은 방식
- why: 화면 구조는 캔버스대로 두되 가짜 동작을 하지 않는다. 이 요소들은 부를 엔드포인트가 없어 실제 호출로 판정할 수 없다.
- effect: **서버 필요** — 검색 위치(서버 NIC 목록 `GET /api/v1/system/nics`, '망 다름' 안내 포함) · RTSP Basic 허용(카메라 `rtsp_basic_allowed`) · 3단계 프로파일(카메라 `third_profile`) · 권고 [카메라에 적용](ONVIF SetVideoEncoderConfiguration) · [NTP 를 서버로](ONVIF SetNTP) · 등록 전 조사의 단계별 진행 · ms(현재 한 번의 요청으로 끝나 칸 아래 ms 가 없다) · 카메라 잠김 응답(423 · 풀림 시각). 검색 · 조사 · 등록 자체는 실제 호출 결과(404 · 405 · 501 → 서버 준비 중, 403 → 권한 없음, 연결 실패 → 오류)로 판정한다.

## 6. IP 범위 검색을 누가 하나
- options: (a) 서버 준비 중으로 둠 · (b) 클라이언트가 범위의 주소마다 `POST /discovery/probe {host, port:80}` 를 동시에 4개씩 보낸다(최대 256개)
- chosen: (b)
- why: 조사는 서버가 하므로 "검색은 서버가 한다" 는 원칙을 지키고, 이미 있는 엔드포인트로 기능이 된다. 응답(HTTP)이 온 주소만 표에 남긴다.
- effect: 범위가 넓으면 느리다(죽은 주소마다 서버 SOAP 시간 초과). 서버가 범위 검색(`POST /discovery/scan {range}`)을 주면 `startSearch` 의 Range 갈래만 바꾼다.

## 7. 인증 실패 · 배치만 · 등록 뒤
- options: 인증 실패 카메라를 (a) 등록에서 빼기 · (b) 접속 정보만 등록(배치만)
- chosen: (b) — 캔버스 바닥 글 "인증 안 된 1대는 배치만 진행" 대로. 자동 재시도는 하지 않고 [다시 조사] 를 사람이 누를 때만 조사한다. 조사가 실패한 카메라는 조사 결과(`probe_state` · 프로파일)를 싣지 않아 서버가 다음 시작 때 다시 조사한다.
- why: 카메라 계정 잠김을 막는 설계 결정(재시도 멈춤)과 "중간에 닫아도 등록한 카메라는 미배치로 남음" 을 따른다.
- effect: 모두 등록되면 `settings.open {page:"region_group"}` 을 부르고 마법사를 처음으로 되돌린다. 하나라도 실패하면 상태 칸에 "✕ 등록 실패"(툴팁에 원인)를 두고 다음 단계로 가지 않는다 — 다시 누르면 등록 안 된 것만 다시 보낸다.

## 8. 닫기 · 취소
- options: (a) 설정 작업 공간에 남기 · (b) 마법사를 처음으로 되돌리고 라이브로
- chosen: (b)
- why: 캔버스의 닫기 · 취소가 Main(라이브)으로 간다.
- effect: 다음에 열면 자동 검색을 다시 한다. `install.cpp` 의 closeRequested 처리 한 곳.

## 9. 통합 브랜치에서 실패한 3건을 어떻게 다루나(이번 재시도)
- options: (a) 앞선 결과물을 그대로 되살리고 실패를 재현해 원인을 고친다 · (b) 처음부터 다시 만든다
- chosen: (a) — 37ae937 의 파일 9개를 그대로 되살렸다. 이 작업 공간(= 86ded68 + 되돌림, 즉 통합 때와 같은 기반)에서 전체 검사를 돌리면 788건 모두 통과해 실패를 재현하지 못했다. 통합 때 총수도 785 + 3 = 788 로 같다.
- why: 실패 로그에는 어느 시험인지가 잘려 있다. 이 카드의 시험(17건)은 CPU 부하 8개를 건 채 `--gtest_repeat=30` 도 통과했고, 이 카드가 바뀌게 하는 `nvr_client_app_test`(모든 화면 설치)도 부하 아래 10회 통과했다. 그래서 그때의 실패는 부하 · 타이밍에 따른 다른 시험의 흔들림으로 본다.
- effect: 코드는 앞선 시도와 같다. 다시 실패하면 실패한 시험 이름을 보고 그 시험부터 본다.

## 10. 서버 검색의 camera_id 가 한 IP 의 카메라들을 하나로 묶는 문제
- options: (a) 서버 값을 그대로 믿음 · (b) 클라이언트가 카메라 목록과 EPR · host:port 로 다시 맞춰 봄 · (c) 서버를 고침(이 카드의 범위 밖)
- chosen: (b) — 서버가 준 camera_id 의 카메라가 목록에 있는데 EPR · host:port 가 맞지 않으면 버리고 다시 찾는다. 목록을 못 받았거나 목록에 없는 id 는 서버 값을 그대로 쓴다.
- why: 이번 E2E 에서 더미 카메라 10대(모두 127.0.0.1, 포트만 다름)의 비고가 모두 "등록됨 · Warehouse Door" 로 나왔다. 서버 `apps/nvr-server/src/onvif/onvif_manager.cpp` 의 검색 결과 처리가 `c.host == d.ip` 만 보고 마지막으로 맞은 카메라를 붙이기 때문이다.
- effect: **서버 필요**: `GET /api/v1/discovery/{scan_id}` 의 `devices[].camera_id` 를 고를 때 host 와 함께 포트(xaddrs 의 포트 ↔ 카메라 http_port)도 비교. 서버가 고쳐져도 클라이언트 쪽 확인은 해가 없다(`discovery_logic.cpp` 의 `markRegistered`).
