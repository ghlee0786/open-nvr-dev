# 결정 기록 — t-20261025-115344-1be4(c1 전체 검사 복구 · 클라이언트 TLS · 흔들리는 시험)

## 1. TLS 설정을 어디에 둘까 — 화면 · 호출부 API 를 바꾸지 않고 RestClient · SseClient · MediaConnection 안에서 처리
- options: (a) 프로세스 전역 `net::TlsTrust`(CA · 지문 · TOFU 기억 · Media TLS 표)를 세 클라이언트가 안에서 읽음 (b) MediaAuth · MediaEndpoint · connectTo 에 tls 인자를 더하고 호출부(app_live_source · playback_engine)를 고침
- chosen: (a). Media 의 TLS 여부는 SessionManager 가 주소를 읽을 때 `TlsTrust::setMediaTls(host, port)` 로 적고 MediaConnection 이 `mediaTls(host, port)` 로 본다
- why: 계약 5("TLS 는 RestClient · MediaConnection 안에서 투명하게 — 화면 카드는 신경 쓰지 않는다"). 다른 카드가 병렬로 playback 등을 고치고 있어 호출부 변경은 충돌을 부른다(pattern: follow-recommended · reuse)
- effect: 화면 코드 변경 없음. 나중에 호출부가 TLS 를 직접 정해야 하면 MediaAuth 에 필드를 더하고 mediaTls 조회를 대체하면 된다

## 2. Media 주소의 TLS 판단 규칙
- options: (a) scheme 이 정함(tls · ssl · tcps = TLS, tcp = 평문), scheme 이 없으면 REST(https 면 TLS) (b) REST 가 https 면 Media 는 무조건 TLS (c) tls:// 만 TLS
- chosen: (a)
- why: 이 브랜치 서버는 `tcp://`, 공개 main 의 TLS 판 서버는 `tls://` 를 알린다. 명시된 scheme 을 따르는 것이 가장 덜 놀랍고, 서버가 Media 주소를 모를 때(404 대체 경로)만 REST 를 따른다
- effect: `session_manager.cpp` 의 `parseMediaUrl` 한 곳. (b) 로 바꾸려면 그 식만 고친다

## 3. 고정 지문과 CA 검증의 우선순위 · TOFU 저장
- options: (a) 고정된 지문(서버별 기억 또는 --fingerprint)이 있으면 지문이 같아야만 받고, 같으면 자체 서명 · 이름 불일치도 받음. 없으면 CA(--ca 또는 시스템) 검증 (b) CA 검증 통과면 지문 무시
- chosen: (a). 처음 보는 지문은 로그인 대화상자(QMessageBox `loginTrustFingerprint`)에서 확인받아 `appDataDir()/known_servers.json` 에 `host:port → 지문` 으로 남긴다. 지문이 바뀐 서버는 `tls_mismatch` 로 막고 다시 묻지 않는다
- why: 지문 고정의 뜻(인증서가 바뀌면 막는다)을 지키는 쪽. 지문이 바뀐 서버를 다시 묻는 것은 MITM 을 사용자에게 떠넘기는 것이라 최소 UI 에서는 뺐다(pattern: follow-recommended)
- effect: 바뀐 인증서를 받으려면 known_servers.json 에서 그 줄을 지우거나 `--fingerprint` 를 준다. S0 로그인 화면(c2)이 들어오면 같은 `TlsTrust::lastUntrusted · trust` 로 화면 안 확인을 만들 수 있다

## 4. 시험 · 데모 인증서를 어떻게 준비할까
- options: (a) openssl 로 한 번 만든 PEM(P-256 · SAN localhost · 127.0.0.1 · 50년)을 tests/net/data 에 두고 시험 · 데모 · E2E 가 함께 씀 (b) 시험 안에서 libs/nvrtls 의 test_pki 로 만들기(클라이언트 CMake 에 nvrtls_testing 링크 필요) (c) 데모마다 서버 `--gen-cert` 로 자체 서명
- chosen: 처음에는 (a), main 을 들인 뒤 (b)+(c) 로 바꿨다(9번)
- why(처음): 클라이언트 CMakeLists 를 건드리지 않고(계약 1), Qt 만으로 읽을 수 있다. 서버 인증서 저장소가 P-256 또는 RSA 3072 이상만 받으므로(libs/nvrtls validate) P-256 으로 만들었다. `--gen-cert` 의 SAN 인자 이름은 이 브랜치에서 확인할 수 없어 쓰지 않았다(pattern: reuse · speed)
- effect: 개인 키가 저장소에 있으므로 개발 · 시험 전용(README 에 적음). 다시 만드는 명령은 `apps/nvr-client/tests/net/data/README.md`

## 5. 데모 · E2E 스크립트가 "서버가 TLS 판인가" 를 어떻게 알까
- options: (a) nvr-server.exe 안에 `--import-cert` 옵션 이름이 있는지 본다 (b) 서버를 띄워 http · https 로 차례로 물어본다 (c) 스크립트 인자로 받는다
- chosen: (a). TLS 판이면 `--import-cert server.pem --key server.key` 로 인증서를 넣고(이미 `data/demo/tls/active.pem` 이 있으면 건너뜀), REST 주소를 https 로, 스크립트 자신의 REST 호출은 데모 서버 인증서 지문(SHA-1 thumbprint)으로만 믿고, 클라이언트에는 `--ca ca.pem` 을 준다. e2e.ps1 은 데모 스크립트가 run.json 에 남긴 `api_base` · `ca` 를 읽는다
- why: TLS 판 서버는 인증서 없이는 REST 를 열지 않아 (b) 는 기동 전에 판단할 수 없다. 사람이 인자를 기억할 필요가 없다(pattern: autonomy)
- effect: 옵션 이름이 바뀌면 `.dev/run-demo.ps1` 의 감지 한 줄만 고친다

## 6. scripts/e2e.ps1 의 고정 포트(17180 · 17181 · 17190)
- options: (a) 기본값을 0 으로 두고 실행마다 빈 포트(포트 0 bind)를 고름 (b) 고정 유지
- chosen: (a). 데모 스크립트는 남아 있는 data/demo/nvr-server.json 의 포트도 이번 값으로 맞춘다(안 그러면 서버가 옛 포트로 뜬다)
- why: 목표 4 "고정 포트 → 빈 포트" — 여러 카드가 헤디드 E2E 를 함께 돌린다(pattern: broad). 앞서 취소된 시도(t-20261025-105250-d697)의 같은 방향을 이어받았다
- effect: 고정하려면 `-ApiPort · -MediaPort · -DriverPort` 를 준다. onvif-sim 포트(tools/onvif-sim/cameras.json)는 이 카드 범위 밖이라 그대로다

## 7. 고정 qWait 중 "일어나지 않음" 을 보는 것은 그대로 둔다
- options: (a) "일어났다" 를 단언하는 고정 대기만 조건 대기로 (b) 모든 qWait 제거
- chosen: (a) — multimonitor `settle()`(80 ms) · 기억 지우기 뒤 `settle()` · pipeline `repaintNow`(100 ms) · I-ONLY 들어가기/돌아오기의 바퀴 수 상한(6 · 12바퀴)을 조건 · 시간 상한으로 바꿨다
- why: "X 가 일어나지 않는다" 는 조건으로 기다릴 수 없다 — 부하로 길어지면 더 엄격해질 뿐 흔들리지 않는다. feedPaced 의 33 ms 는 30 fps 입력 흉내(시험 입력)다(pattern: follow-recommended)
- effect: 남은 고정 대기 목록은 PLAN.md '조사 결과'

## 8. 서버 쪽에서 바뀌어야 할 것(이 카드는 서버 · libs 를 고치지 않는다)
- 공개 main 스냅샷(서버 보안 2차)의 nvr-server 는 클라이언트에 Media 주소를 `tls://…` 로 알리지만 Media 리스너에는 아직 TLS 를 붙이지 않는다(`apps/nvr-server/src/app/server.cpp` — "Media 리스너 자체의 TLS 는 따로 붙는다", `MediaDeps.tls` 를 넘기지 않음). 이 클라이언트는 `tls://` 면 TLS 로 붙으므로 그 판과 합치면 실서버 종단 시험의 2단계(영상)가 TLS 핸드셰이크 실패로 멈춘다. 서버가 `MediaDeps{…, tls}` 로 Media 리스너에 TLS 를 붙이거나, 붙이기 전까지는 `tcp://` 를 알려야 한다
- 공개 CI Linux 의 `Failover.ReplicatesToStandbyAndPromotesWhenWitnessIsVisible` · `Failover.StandbyDoesNotPromoteWithoutWitness`(SIGPIPE)는 서버 이중화 시험(apps/nvr-server/tests)이다. Linux 에서 끊긴 소켓에 쓸 때 SIGPIPE 로 프로세스가 죽는 것(신호 무시 · MSG_NOSIGNAL 필요)으로 보이며 서버 · 시험 지원 코드 쪽에서 고쳐야 한다

## 9. (main 을 들인 뒤) 시험 · 데모 인증서를 저장소에 두지 않는다
- options: (a) tests/net/data 의 PEM(개인 키 포함)을 그대로 쓴다 (b) 시험은 실행 때 libs/nvrtls 시험용 PKI(`nvr::tls::testing::makePki`)로 만들고, 데모 · E2E 는 개발 판 서버가 첫 실행 때 스스로 만드는 자체 서명 인증서(`data/demo/tls/active.pem`)의 지문을 쓴다 (c) 시험 안에서 openssl 명령을 부른다
- chosen: (b). `apps/nvr-client/CMakeLists.txt` 에서 `nvr_client_net_test` 에 `nvrtls_testing` 을 링크하고 `tests/net/data` 는 지웠다. run-demo.ps1 은 `--import-cert` 를 하지 않고 서버가 만든 active.pem 의 첫 인증서로 자기 REST 호출(SHA-1 thumbprint)을 믿고, 클라이언트에는 SHA-256 지문을 `--fingerprint` 로 준다(run.json `fingerprint`, e2e.ps1 이 읽는다)
- why: 앞 턴에 둔 `*.pem` · `*.key` 는 하네스 커밋에 들어가지 않았다(개인 키 파일은 커밋되지 않는다) — 깨끗한 체크아웃 · CI 에서 tls_test 가 깨진다. main 의 O22 로 개발 판 서버가 인증서를 스스로 만들게 되어 데모용 인증서도 필요 없다(pattern: reuse)
- effect: CMakeLists 에 링크 한 줄이 더해졌다(c1 은 시험 기반 카드). 설치판 빌드로 데모를 돌리면 서버가 인증서를 만들지 않으므로 `--gen-cert` 를 먼저 해야 한다

## 10. (main 을 들인 뒤) 서버가 tls:// 를 알리지만 Media 리스너는 평문인 판 — 클라이언트 처리
- 원인: main 의 `apps/nvr-server/src/app/server.cpp:269` 가 `MediaDeps{auth, perms, hub, *index, keyring, &tickets, &ladder}` 로 Media 서버를 만들어 TLS 공급자(`tls`)를 넘기지 않는다(평문). 그런데 211행은 Media 주소를 늘 `tls://` 로 알린다. 클라이언트가 TLS 로 붙으면 서버가 ClientHello 를 잘못된 프레임으로 보고 끊는다 → RealServer 2단계 "conn=3 reason=서버가 연결을 끊었다"
- options: (a) 서버를 고친다 — 소유 경로 밖이라 막혔다(pilot guard) (b) tls:// 를 평문으로 본다 — 서버가 TLS 를 붙이는 순간 깨지고, 설치판에서 평문으로 내려가게 된다 (c) 개발 판(nvr::Edition::current().isDev())에서만, TLS 연결이 서버 인증서를 받기 전에 끊기면(RemoteHostClosed · 인증서 없는 핸드셰이크 실패) 그 주소를 평문으로 적고 한 번 다시 붙는다. 대기열의 OPEN 은 지키고, 인증서를 받았는데 못 믿은 경우와 설치판은 내려가지 않는다
- chosen: (c) — `MediaConnection::plainFallback`
- why: 시험을 약하게 하지 않고 지금 서버와 앞으로의 TLS Media 서버 둘 다에서 돈다. 내려가기는 개발 판에만 있고 PRD R17.4(출시 빌드에는 평문 클라이언트 경로 없음)를 지킨다(pattern: follow-recommended)
- effect: 서버가 `MediaDeps{…, &ladder, tls}` 로 Media 리스너에 TLS 를 붙이면 재시도는 일어나지 않는다(그때 이 재시도를 지워도 된다). **서버 쪽 필요 변경**: server.cpp 269행에 `tls` 를 넘긴다(MediaDeps 의 8번째 필드)

## 11. (main 을 들인 뒤) RolesPageTest.LoadsUsersProfilesAndMatrix
- 원인: main 이 서버 전역 권한 목록(`libs/nvrcore/include/nvrcore/dto.h` `kGlobalAll`)에 `request.manage` 를 더했다. 화면은 목록에 있는 권한을 켠 칸으로 보이는데(정상), 시험은 "서버가 모르는 권한이라 흐림" 을 단언하고 있었다 — 계약이 바뀐 것이지 흔들림이 아니다
- chosen: 시험을 새 계약으로 고쳤다 — 이제 `known` 속성 참 · 켜짐 · 사유 툴팁 없음을 단언한다(단언 수는 늘었다). 기능 코드는 그대로이고 낡은 주석만 고쳤다
- effect: 모르는 권한을 흐리게 하는 경로는 코드에 남아 있지만 지금 nvrcore 로는 닿지 않는다

## 12. (main 을 들인 뒤) MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets — 서버 시험의 경합, 고칠 수 없음
- 구분: 부하와 무관하다. 다른 일 없이 `nvrsrv_media_test --gtest_filter=MediaTlsTest.OneTicket* --gtest_repeat=60` 에서 4/60 실패(늘 sid 2, `media_tls_test.cpp:226`, 5초 대기 끝). 클라이언트 · O22 와도 무관(서버 Media 단위 시험)
- 원인: 서버는 라이브 STREAM_INFO 를 스트림(구독)마다 LiveHub 전달 스레드에서 보낸다(`media_server.cpp` subscribeDelivery 콜백) — sid 2 의 STREAM_INFO 가 sid 1 것보다 먼저 올 수 있다. 시험은 `for (sid : {1, 2}) c.next(pred(sid))` 로 차례로 기다리는데 `Client::next` 는 맞지 않는 앞 메시지를 버리므로, sid 1 을 기다리며 먼저 온 sid 2 의 STREAM_INFO 를 버리고 sid 2 대기가 5초 뒤 실패한다
- 고칠 곳(소유 경로 밖 — 서버 시험): `apps/nvr-server/tests/media/media_tls_test.cpp` 221~228행을 "두 sid 의 STREAM_INFO(또는 ERROR)를 순서와 상관없이 모두 받을 때까지" 한 번의 대기로 바꾼다. 예: `std::set<uint32_t> seen; while (seen.size() < 2) { auto m = c.next([](auto& m){ return m.header.type == StreamInfo && (sid==1||sid==2) || m.header.type == Error; }); ASSERT_TRUE(m); ASSERT_EQ(type, StreamInfo) << dump; seen.insert(m->header.stream_id); }`. 같은 꼴(차례로 next)이 다른 서버 시험에도 있으면 함께 본다
- 이 작업에서 한 것: 없음(쓰기 차단). 전체 검사에서는 대개 통과하지만(main 들인 뒤 두 번의 전체 검사 모두 통과) 단독 반복에서 약 7% 로 실패한다
