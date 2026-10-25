# PLAN — c1 전체 검사 복구: 실서버 종단 시험 · 클라이언트 TLS · 흔들리는 시험

factory f-20261025-115026-eb25 · 카드 c1. 바꿀 수 있는 곳: `apps/nvr-client/**` · `.dev/run-demo.ps1` · `scripts/e2e.ps1` · `scripts/e2e-compare.ps1`.

## 목표
1. RealServer.LoginLayoutAndLiveVideoFromServerProcess(탭 t4 대기 시간 초과)의 진짜 원인을 밝혀 고친다.
2. 클라이언트 TLS: RestClient · SseClient · MediaConnection(+ SessionManager 주소 처리)이 http/https · tcp/tls 를 모두 받고, CA 파일 · 지문 고정 · 로그인 TOFU 로 서버를 믿는다. 평문 서버는 그대로.
3. 실서버 종단 시험 · scripts/e2e.ps1 · .dev/run-demo.ps1 이 TLS 판 서버면 인증서를 준비해 넘기고 클라이언트에 CA/지문을 준다.
4. 부하 때 흔들리는 시험 — 고정 대기 · 고정 포트 → 조건 대기 · 빈 포트. `tests/support/qt_test_util.h` 에 `waitUntil(pred, timeout_ms)`.
5. 완료 기준: check.ps1 종료 0, 바꾼 시험 3회 연속 통과(병렬 부하 아래), 원인 · 조치 요약.

## 진행
- [x] 원인 조사(아래 '원인')
- [x] `net/tls_trust.{h,cpp}` — 전역 신뢰 설정(CA 파일 · 전역 지문 · 서버별 기억 지문(known_servers.json) · 마지막 불신 기록 · Media TLS 표)
- [x] RestClient · SseClient: https 이면 TLS 설정 + sslErrors/encrypted 규칙. 오류 코드 `tls_untrusted` · `tls_mismatch`
- [x] MediaConnection: 주소가 TLS 면 QSslSocket(connectToHostEncrypted), 핸드셰이크 · 지문 확인 뒤 HELLO
- [x] SessionManager: Media 주소 scheme(tls/ssl/tcps · tcp · 없음=REST 따름) → `TlsTrust::setMediaTls`
- [x] main.cpp: `--ca <pem>` · `--fingerprint <sha256>`, 로그인 실패가 `tls_untrusted` 면 `confirmServerFingerprint`(QMessageBox `loginTrustFingerprint`) → 믿으면 기억하고 다시 로그인
- [x] 시험 인증서: `apps/nvr-client/tests/net/data`(ca.pem · server.pem · server.key, P-256, 2076년까지, README 에 다시 만드는 법)
- [x] 단위 시험 `tests/net/tls_test.cpp` 8건(QSslServer 가짜 TLS 서버)
- [x] real_server_test: TLS 판(url() 이 https)이면 `<data>/tls/active.pem` 첫 인증서 지문을 고정, 실패 메시지에 login_error
- [x] run-demo.ps1 · e2e.ps1: TLS 판 감지 → `--import-cert` 로 데모 인증서, REST https, 스크립트 REST 는 지문으로 신뢰, 클라이언트 `--ca`. e2e.ps1 빈 포트 · 데모 설정 포트 맞추기
- [x] 흔들리는 시험: multimonitor `settle()` · 기억 지우기 뒤 대기, pipeline `repaintNow` · I-ONLY 바퀴 수
- [x] `waitUntil(pred, timeout_ms)` (waitFor 를 감싼 공통 이름)
- [x] 바꾼 시험 3회 연속 · 병렬 부하 아래 3회 반복
- [x] check.ps1 최종 실행 — 종료 0, 858/858 통과(아래 '검증')

## 원인(1번)
- 이 브랜치(client-phase2-wip)의 nvr-server 에는 TLS 코드가 없다(`apps/nvr-server/src` 에 nvrtls 사용 없음, `ServerProcess::url()` 은 `http://`). 이 브랜치에서 check.ps1 을 처음 돌렸을 때 RealServer 시험은 **통과**했다(3.86초) — 실패하지 않는다.
- 실패는 공개 CI(ghlee0786/open-nvr, run 40145038713, main 스냅샷)에서 났다. 그 스냅샷은 서버 보안 2차가 들어간 판이다:
  `apps/nvr-server/tests/integration/server_env.h` 의 `ServerProcess` 가 첫 기동 전에 `nvr-server --import-cert` 로 시험 인증서(자체 서명 P-256)를 넣고 `url()` 이 `https://127.0.0.1:<port>` 를 준다.
  클라이언트는 그 인증서를 믿을 방법이 없어(TLS 설정 자체가 없었다) 로그인이 TLS 핸드셰이크에서 실패 → `loginFailed` → LoggedOut. 로그에 `state=0 tabs=0`(0 = LoggedOut)으로 남았다 — 레이아웃 · 탭 문제가 아니라 로그인 실패였다. Windows · Linux 둘 다 같은 줄(real_server_test.cpp:95)에서 실패.
- 조치: 클라이언트 TLS(2번) + 시험이 TLS 판이면 서버 인증서 지문을 고정. 실패하면 이제 `login_error=tls_untrusted: …` 처럼 원인이 메시지에 나온다.
- 남는 위험: 그 스냅샷의 서버는 Media 주소를 `tls://` 로 알리면서 Media 리스너에는 TLS 를 아직 붙이지 않았다 → 합친 뒤 2단계(영상)가 막힐 수 있다. 서버 쪽 변경이 필요(DECISIONS 8).
- 공개 CI Linux 의 나머지 2건(`Failover.*` SIGPIPE)은 서버 이중화 시험 — 이 카드 범위(서버 · libs 수정 금지) 밖. DECISIONS 8 에 적었다.

## 이 브랜치 기준 검사 결과(바꾸기 전)
- `scripts/check.ps1` → 종료 8: 850건 중 `RtspClientUdp.StreamsOverUdp`(서버 시험, "UDP 를 연 mediamtx 를 띄우지 못했다" 3회) 1건 실패. 클라이언트 코드와 무관한 시험 환경(UDP mediamtx 기동) 문제 — 다른 작업과 겹쳐 도는 PC 의 영향으로 보인다. 서버 시험이라 고치지 않는다. 부하 작업으로 830건을 돌린 때는 이 시험을 빼고 돌렸다.

## 조사 결과 — 클라이언트 시험의 고정 대기 · 포트
- 고정 sleep(`std::this_thread::sleep_for` · `QThread::msleep`)은 없다. 시험이 bind 하는 고정 포트도 없다(가짜 서버는 모두 `listen()`=포트 0). 숫자 포트는 문자열 데이터뿐.
- `QTest::qWait(N)` 38곳 중 "일어났다" 를 단언하던 곳: multimonitor_test `settle()`(272 · 329), pipeline_test `repaintNow`, I-ONLY 바퀴 수 — 고쳤다.
- 나머지(app_test 314 · net_test 303/452 · media_connection_test · layout_sync_test · region_group · sysmon · timeline · kit · event_search · playback_engine · grid_view)는 "일어나지 않는다" 를 보는 대기 — 부하로 길어지면 더 엄격해질 뿐이라 그대로 둔다(DECISIONS 7). feedPaced 의 33 ms 는 30 fps 입력 흉내.
- 헤디드 E2E 시나리오의 `wait` 는 모두 objectName 조건 대기(드라이버가 조건 없는 wait 를 거부). `scripts/e2e.ps1` 의 고정 포트(17180 · 17181 · 17190)는 빈 포트로 바꿨다.

## 코드 위치
- `apps/nvr-client/src/net/tls_trust.{h,cpp}` — 신뢰 규칙(파일 머리 주석에 규칙 전체)
- `apps/nvr-client/src/net/rest_client.cpp` · `sse_client.cpp` · `session_manager.cpp`(parseMediaUrl) · `src/media/media_connection.{h,cpp}`
- `apps/nvr-client/src/app/main.cpp`(--ca · --fingerprint · TOFU) · `src/app/login_dialog.{h,cpp}`(confirmServerFingerprint)
- `apps/nvr-client/tests/net/tls_test.cpp` · `tests/net/data/*` · `tests/e2e/real_server_test.cpp` · `tests/support/qt_test_util.{h,cpp}`
- `apps/nvr-client/tests/screens_multimonitor/multimonitor_test.cpp` · `tests/video/pipeline_test.cpp`
- `.dev/run-demo.ps1` · `scripts/e2e.ps1` · `apps/nvr-client/e2e/README.md`

## 검증(명령 · 결과)
- 기준: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 8, 850건 중 1건 실패(RtspClientUdp.StreamsOverUdp, 위). RealServer 통과.
- 빌드: `cmake --build build/check --config Release --parallel --target nvr_client_net_test nvr_client_video_test nvr_client_screens_multimonitor_test nvr_client_e2e_test nvr_client_media_test nvr-client` → 오류 없음
- `nvr_client_net_test --gtest_filter=TlsTest.*` → 8/8 통과(CA 파일 · CA 아님 · TOFU 기억/파일 · 지문 고정 · 틀린 지문(CA 검증돼도) 거부 · Media TLS 접속 · Media 틀린 지문 거부 · media-endpoint scheme)
- `ctest -C Release -j 16 -R "TlsTest|RealServer|MultiMonitor|LivePipeline|Decode|VideoWidget|^Session|^RestClient|^Sse|MediaConnection|AppTest"` 3회 → 3회 모두 70/70 통과
- 부하 아래: 다른 시험 830건(-j 16)을 함께 돌리며 `ctest -j 16 --repeat until-fail:3 -R "TlsTest|RealServer|MultiMonitor|LivePipeline|Decode|VideoWidget"` → 27/27 통과(3회 반복), 부하 쪽 830/830 통과
- 스크립트: PowerShell 파서로 run-demo.ps1 · e2e.ps1 구문 오류 0. TLS 판 감지 — 이 브랜치 nvr-server.exe 는 False(평문 판 그대로), `--import-cert` 를 담은 파일은 True. 지문 고정 Add-Type 코드가 PS 5.1 에서 컴파일되고 thumbprint 가 openssl sha1 지문과 같음(D256…DC0E)
- `nvr-client --ca C:\no\such.pem` → 종료 코드 2(읽지 못한 CA 거부)
- 최종: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **종료 0, 100% tests passed, 0 tests failed out of 858**(TlsTest 8건 · RealServer 포함. 기준 때 실패한 RtspClientUdp.StreamsOverUdp 도 이번에는 통과 — 그 시험은 환경에 따라 흔들리는 서버 시험이다)
- 헤디드 E2E(scripts/e2e.ps1)는 돌리지 않았다 — onvif-sim 이 고정 포트 · `down` 으로 메인 체크아웃이 쓰는 더미 카메라를 내릴 수 있어서(서비스를 건드리지 말라는 규칙). TLS 판 서버로 run-demo 를 끝까지 돌려 보는 것도 이 브랜치 서버가 평문이라 못 했다.

## 남은 일
- 서버 TLS 판과 합친 뒤: 실서버 종단 시험 · 데모 · E2E 를 TLS 판에서 한 번 돌려 본다. Media 리스너 TLS 가 서버에 붙어 있어야 영상 단계가 통과한다(DECISIONS 8).
- S0 로그인 화면(c2)이 들어오면 TOFU 확인을 그 화면 안으로 옮길 수 있다(`TlsTrust::lastUntrusted` · `trust`).

---

# 2차(추가 지시): main(서버 c01 · c02 O22 판 분리 · 서버 보안 2차) 을 들인 뒤 실패 3건

지시: main 을 들인 뒤 RealServer.LoginLayoutAndLiveVideoFromServerProcess · RolesPageTest.LoadsUsersProfilesAndMatrix ·
MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets 가 실패 — 원인을 찾아 check.ps1 을 0 으로(시험을 지우거나 약하게 하지 않는다).
O22 판 · 경로 · 포트(nvr::Edition)와 클라이언트 TLS · 실서버 시험의 상호작용인지, 부하 흔들림인지 먼저 구분.

## 진행
- [x] main 을 들인 뒤 기준 검사(check3): 종료 8, 976건 중 RealServer · RolesPageTest 실패(MediaTlsTest 는 이 회차엔 통과)
- [x] RealServer: 1단계(TLS 로그인 · 레이아웃)는 1차의 클라이언트 TLS 로 통과. 2단계(영상)가 "conn=3 reason=서버가 연결을 끊었다" —
      서버가 Media 주소를 `tls://` 로 알리지만 Media 리스너는 평문(server.cpp 269행이 MediaDeps 에 tls 를 넘기지 않음). O22 판 · 포트와는 무관
      (서버 기동 · 포트 · 데이터 폴더는 정상, 로그에 api https · media tls://). 부하 흔들림 아님(늘 실패). 조치: 개발 판에서만 평문 재시도(DECISIONS 10)
- [x] RolesPageTest: main 이 nvrcore kGlobalAll 에 request.manage 를 더해 "서버가 모르는 권한" 가정이 틀려짐 — 계약 변경. 시험을 새 계약으로(DECISIONS 11)
- [x] MediaTlsTest: 서버 시험 자체의 경합(STREAM_INFO 순서) — 부하와 무관, 단독 4/60 실패. 서버 시험이라 소유 경로 밖 → 고칠 곳 · 방법을 DECISIONS 12 에
- [x] 앞 턴의 시험 인증서(`tests/net/data/*.pem · *.key`)가 하네스 커밋에 들어가지 않았다 → 시험은 nvrtls 시험용 PKI 로 실행 때 만들고(CMake 링크),
      데모 · E2E 는 개발 판 서버가 스스로 만드는 인증서의 지문을 쓴다(DECISIONS 9). tests/net/data 삭제
- [x] 새 시험 `TlsTest.MediaFallsBackToPlainOnlyInDevWhenServerDoesNotSpeakTls`(평문 가짜 Media 서버 + tls 표시 → 개발 판은 재시도해 ready · OPEN 도착, 설치판은 끊김)

## 바뀐 곳(2차)
- `apps/nvr-client/src/media/media_connection.{h,cpp}` — `plainFallback`
- `apps/nvr-client/tests/net/tls_test.cpp` — 인증서를 makePki 로, 새 시험 1건(이제 9건)
- `apps/nvr-client/CMakeLists.txt` — nvr_client_net_test 에 nvrtls_testing 링크
- `apps/nvr-client/tests/screens_roles/roles_page_test.cpp` · `src/screens/roles/roles_page.cpp`(주석만)
- `.dev/run-demo.ps1` · `scripts/e2e.ps1` · `apps/nvr-client/e2e/README.md` — --import-cert · --ca 대신 서버가 만든 인증서의 지문(--fingerprint)

## 검증(2차)
- 기준(main 들인 뒤, 내 2차 변경 전): `scripts/check.ps1` → 종료 8, 99% / 976건 중 2건 실패(RealServer · RolesPageTest)
- `ctest -R "TlsTest|RealServer|RolesPageTest|MediaConnection"` → 59/59 통과
- MediaTlsTest 재현: 부하 + `--repeat until-fail:40` 에서 실패(media_tls_test.cpp:226, sid 2), 부하 없이 `nvrsrv_media_test --gtest_repeat=60` → OK 58 · FAIL 4 — 부하와 무관한 경합
- 최종: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **종료 0, 100% tests passed, 0 tests failed out of 977**
- 부하 아래 3회: 다른 시험 924건(-j 16)을 함께 돌리며 `ctest -j 8 --repeat until-fail:3 -R "TlsTest|RealServer|RolesPageTest|MultiMonitor|LivePipeline|Decode|VideoWidget|MediaConnection"` → 77/77 통과, 부하 쪽 924/924 통과
- 스크립트: PowerShell 파서 구문 오류 0(run-demo.ps1 · e2e.ps1). 데모 TLS 경로를 서버를 띄워 끝까지 돌려 보지는 못했다 — $TEMP 에 시험 스크립트를 쓰는 것이 승인 없이 막혔고, onvif-sim `down` 이 다른 mediamtx 를 내릴 위험이 있어 run-demo 자체도 돌리지 않았다

## 남은 일
- 서버: server.cpp 269행 MediaDeps 에 `tls` 를 넘긴다(그 뒤 클라이언트의 개발 판 평문 재시도는 지워도 된다) — DECISIONS 10
- 서버 시험: media_tls_test.cpp 221~228행의 차례 대기를 순서 무관 대기로 — DECISIONS 12(그때까지 전체 검사가 약 7% 로 흔들릴 수 있다)
- 데모 · 헤디드 E2E 를 TLS 판 서버로 한 번 끝까지 돌려 본다
