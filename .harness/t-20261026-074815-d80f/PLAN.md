# PLAN — 실 카메라로 서버 · 클라이언트 시험 경로 (t-20261026-074815-d80f)

## 목표
같은 LAN 의 실 ONVIF 카메라 3대(192.168.202.66 TRUEN TX-P5236N20R · .108 · .109 Dahua IPC-HFW1230S)로
1) `scripts/real-camera-smoke.ps1` — Dev 서버(포트 슬롯)로 카메라마다 (a) WS-Discovery · 조사 (b) REST 등록 (c) 라이브 (d) 녹화 (e) 재생 (f) PullPoint (g) PTZ 를 확인하고 결과 표를 `docs/cert/real-camera-smoke-2026-10-26.md` 에.
2) `-Client` — 헤디드 클라이언트로 3대를 라이브 2×2 에, 스크린샷, e2e.lock + 화면 위 안내 창.
3) 실 카메라에서만 드러나는 결함을 고치고 고정 샘플 XML 단위 시험(ctest).
완료: `scripts/check.ps1` 종료 코드 0 + 결과 표. 계정은 `C:\workspace_cpp\nvr-deps\cameras.local.json` 에서만 읽는다(코드 · 로그 · 보고에 쓰지 않음).

## 진행
- [x] 카메라 3대 ONVIF 80 · RTSP 554 닿음 확인, ONVIF 응답 XML 직접 수집(카메라 시계: +65초 · −12초 · −30초)
- [x] `scripts/e2e/overlay.ps1` — 화면 위 안내 창 도우미(없어서 새로 — TopMost · 클릭 통과 · 부모 죽으면 닫힘). UTF-8 BOM 필수(PS 5.1)
- [x] `scripts/real-camera-smoke.py` — 측정 도우미(live · playback · sse · ptz), `scripts/real-camera-smoke.ps1` — 흐름 · 결과 표
- [x] 1차 실행(60초 녹화): a · b · d · f 3대 통과, e 2대 통과, c 실패(도우미 문제), g PTZ 판정 오류 → 도우미 수정
- [x] 결함 1: 조사가 카메라당 24~35초 — 캡처 프록시로 서버가 본문을 헤더보다 정확히 ~1초 늦게 보내는 것을 확인. 원인은 httplib 0.63 이 1 KiB 이상 본문에 자동으로 붙이는 `Expect: 100-continue`(100 Continue 를 1초 기다림) — 실 카메라는 100 을 보내지 않는다. (처음 추정한 Nagle 은 아니었다 — Python 실험으로 분리 전송도 빠름을 확인 후 되돌림.) → `soap.cpp` 가 빈 `Expect` 를 미리 넣어 자동 추가를 막음 + `OnvifSoap.LargeBodyIsNotSentWithExpectContinue`. 효과: 조사 34980 → 643 ms(TRUEN) · 27~28 s → 2.6 s(Dahua). PullPoint PullMessages 지연도 함께 사라짐
- [x] 결함 2: 라이브 프로파일 선택이 fps 를 보지 않아 TRUEN 에서 1024×768 5fps 를 고름 → `selectProfiles` 10fps 하한 · PRD 829행 수정 · 단위 시험 2개 + TRUEN `trt_GetProfiles.xml` 고정 샘플
- [x] 결함 3: 헤디드 2×2 에서 영상은 나오지만 타일이 "녹화 상태 모름" — 서버 `GET /cameras` 가 PRD R12 의 `recording_state` 를 빠뜨려, SSE 전이 이벤트 뒤에 접속한 클라이언트는 상태를 모름 → `routes_cameras.cpp` cameraOut 에 recording(녹화 채널 streaming) · not_recording(끔) + `ApiTest.CameraListCarriesRecordingState`
- [x] 서버 재빌드(build/e2e) → 실 카메라 재실행: 조사 643 ms~2.7 s, TRUEN 라이브 720×480 30fps
- [x] `-Client` 헤디드 실행(build/e2e) → 3대 ● REC(T1) · 스크린샷 · 결과 표 최종본(실패 0)
- [x] `scripts/check.ps1` 종료 코드 0(변경 뒤 2차: 1757/1757 통과)

## 발견 · 맥락
- 서버에 PTZ REST 없음(클라이언트 PtzPanel 은 '서버 준비 중') → (g) 는 카메라에 ONVIF 직접(DECISIONS 1).
- PullPoint 알림은 `setEventSink` 를 앱이 잇지 않아 서버 로그(`onvif.notification`)에만 남음 → (f) 는 로그로 판정(DECISIONS 2).
- 개발 판 서버는 Media 를 `tls://` 로 알리지만 TLS 공급자 없이 평문으로 연다 → 도우미가 평문으로 다시 붙는다(`.dev/check-playback.py` 와 같음).
- recording_state 는 SSE 로만 나온다 → 도우미 `sse` 를 시험 내내 백그라운드로.
- 실행 폴더 `data/realcam/slot-NN`(실행마다 비움): 서버 로그 · `sse.jsonl` · `results.json`.
- 이 PC 는 VS 2026 만 있어 e2e 프리셋 구성에 `-G "Visual Studio 18 2026"` 이 필요(스크립트가 고른다).

## 검증 기록
(아래에 명령 · 결과를 이어 적는다)
- 1차: `scripts/real-camera-smoke.ps1 -RecordSeconds 60 -Report data/realcam-try1.md` → 실패 5건(c 3 · e 1 · g 1 — 모두 측정 도우미 문제, 고침)
- 2차: `scripts/real-camera-smoke.ps1 -Client -BuildDir build/e2e`(TCP_NODELAY 판) → 서버 항목 전부 통과지만 조사 여전히 24~35초, 클라이언트 3타일 "녹화 상태 모름"(실패 3) → 결함 1 진짜 원인(Expect) · 결함 3 발견
- 캡처 프록시(서버 → 127.0.0.1:28081 → real-108): 인증 요청마다 헤더 242B 뒤 본문이 0.96~1.02초 뒤에 옴, 헤더에 `Expect: 100-continue`
- Python 실험: 헤더 · 본문 분리 전송(Nagle 켬/끔)도 5~93 ms · 빈 `Expect:` 헤더도 세 카메라 200
- 3차(최종): `scripts/real-camera-smoke.ps1 -Client -BuildDir build/e2e` → 실패 0 — 결과 `docs/cert/real-camera-smoke-2026-10-26.md` · 스크린샷 `…-client.png`(3타일 ● REC)
- 단위: `ctest -R "Ingest.FastStart…|OnvifSoap|OnvifSelectProfiles|ApiTest.Camera|OnvifProbe|OnvifParsers" --repeat until-fail:3` → 34/34 통과
- 기준 검사(변경 전 빌드): `scripts/check.ps1` → 1753 중 1 실패 `AuditPageTest.VerifyRunsThenPasses`(부하 중 흔들림 — 단독 3회 통과)
- 변경 뒤 1차 `scripts/check.ps1` → 1757 중 2 실패: 위 AuditPageTest + `Ingest.FastStartOnlyForLiveAndStaleCacheFallsBackWithoutBackoff`(107초 — 부하, 단독 3회 4초 통과). 둘 다 변경과 무관한 클라이언트 · RTSP 수집 시험- 변경 뒤 2차 `scripts/check.ps1` → 100% tests passed, 0 tests failed out of 1757(6개는 조건부 건너뜀)

## 남은 일 · 후속 후보(이 작업 범위 밖)
- 서버 PTZ REST(`/api/v1/cameras/:id/ptz`) — 생기면 도우미 `cmd_ptz` 를 REST 로
- `OnvifManager::setEventSink` 연결 — PullPoint 알림을 이벤트 저장소 · SSE 로
- `recording_state` 의 gap · reason · since_us(R15 녹화 무결성 감시)
- 개발 판 Media 가 `tls://` 로 알리면서 평문으로 여는 불일치
