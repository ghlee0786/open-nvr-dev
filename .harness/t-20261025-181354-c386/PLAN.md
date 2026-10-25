# PLAN — c03 (a) C++ 서버 시험 지원 · 서버 시험의 포트 · 경로 격리

## 목표
`nvr::test::allocatePort()` 를 포트 슬롯 블록(`slots::processAllocator().take(1)`) 위로 옮기고, 서버 시험 전체에서 고정 포트 ·
"bind(0) 후 닫고 자식에 넘김" · 고정 이름 임시 파일 · 기본 데이터 폴더 · 기계 전역 자원 사용을 찾아 격리한다.
완료 조건: `scripts/check.ps1` 종료 코드 0 + 같은 빌드에서 `ctest -R (integration|media|rtsp|ingest|live) -j 4` 2번 실패 0.

## 관련 코드(새로 온 사람용)
- 슬롯 규칙 · 블록 할당기(c02): `apps/nvr-server/tests/support/port_slot.h/.cpp` — 이 카드는 고치지 않는다(경로 밖).
- 시험 지원: `apps/nvr-server/tests/support/test_support.h/.cpp`(allocatePort · allocateRtpPortPair · TestCamera),
  시험 `test_support_test.cpp`. 같은 폴더의 `*_test.cpp` 는 한 exe `nvr_test_support_test` 로 묶인다.
- 서버 자식 프로세스: `apps/nvr-server/tests/integration/server_env.h/.cpp`(`ServerProcess`).
- 판 시험: `tests/edition/edition_server_test.cpp`(`--port-base` 시험).
- mediamtx 를 직접 띄우는 시험: `apps/nvr-server/tests/rtsp/rtsp_client_test.cpp`(`RtspClientUdp.StreamsOverUdp`).

## 진행
- [x] `allocatePort()` = `slots::processAllocator().take(1)`(서명 유지, 주석 갱신). 예전 bind(0)→닫기 구현과 `given` 집합 제거.
- [x] `allocateRtpPortPair()` 추가 — `take(3)` 안의 짝수 시작 짝(mediamtx 는 RTP 짝수 · RTCP 그다음). DECISIONS 1.
- [x] TestCamera mediamtx 설정: rtsp 는 블록 포트, rtpAddress · rtcpAddress 도 블록 포트로 적음(TCP 전용이라 열리지 않지만
      기본 :8000 · :8001 로 두지 않음). api · metrics · pprof · playback · rtmp · hls · webrtc · srt · moq 는 이미 false.
- [x] `RtspClientUdp.StreamsOverUdp`: `allocatePort() & ~1`(RTCP = 남의 포트일 수 있었다) → `allocateRtpPortPair()`.
- [x] `ServerProcess`: `peer_port`(allocatePort) 추가 — 예전엔 주지 않아 판 기본 노드 간 포트(개발 판 17444)를 썼다.
      개발 판이면 `--data-dir <dir>/data` 도 준다(start · --import-cert 같은 `baseArgs()`). DECISIONS 4.
- [x] edition `--port-base` 시험: 판 오프셋 포트(80 · 81 · 443 · 444)가 걸친 슬롯 블록 둘의 잠금을 시험이 직접 쥔다. DECISIONS 3.
- [x] 새 시험 `AllocatePort.ComesFromSlotBlock` · `AllocatePort.ChildProcessesOfDifferentExesGetDisjointPortsInSlot`
      (원본 exe + 다른 이름 복사본을 같은 NVR_PORT_BASE · 시험 전용 NVR_DEV_LOCK_DIR 로 동시에 띄워 60개씩 — 블록 둘씩). DECISIONS 2.
- [ ] `scripts/check.ps1` 종료 코드 0
- [ ] `ctest -R` 네트워크 묶음 `-j 4` 2번

## 점검 결과(찾아본 것 · 고치지 않은 이유)
- 고정 포트 숫자: 시험 안의 `8554` · `7080` 등은 모두 URL 문자열 비교 · DTO 값이라 bind 하지 않는다(rtsp/auth_test · sdp_test ·
  libs/nvrcore/tests/dto_test 등) — 그대로.
- 프로세스 안에서 그 자리에서 bind 해 쥐는 `listen(0)`(rtsp_client_fake_test · libs/nvrtls/tests/tls_provider_test)은 계약 1 이
  허용 — 그대로.
- in-process 서버(api · ingest · media · playback · cluster 단위 시험)는 `allocatePort()` 를 쓰므로 이번 변경으로 블록 포트가 된다.
- 임시 파일 · 폴더: 모두 TempDir 이나 난수 · UUID 이름(nvrcore log_test · nvrintegrity · nvrtls tls_test_util · fuzz nvb_reader).
- 기본 데이터 폴더: `apps/nvr-export/tests/export_test.cpp` 의 `DataDirComesFromEditionAndOtherEditionIsRejected` 가
  판 기본 데이터 폴더(`data/dev/export-test-none`)의 keys.db 를 찾게 하지만 nvr-export 는 없는지 확인만 하고(`is_regular_file`)
  아무것도 만들지 않는다 — 시험의 목적(기본값이 판에서 온다)이라 그대로. edition 시험의 설치판 경로 · 포트도 거부만 확인한다.
- 기계 전역 자원: 서버의 인증서 저장소(CertStore)는 `<data_dir>/tls`, KWK(DPAPI 머신 범위)는 `<keys>/kwk.dpapi` 파일이라
  데이터 폴더 단위다. 서비스 등록(`--install-service`)은 개발 판에서 거부되는 것만 확인한다. 방화벽 · 레지스트리 · 전역 뮤텍스는
  서버 코드에 없다. → 고칠 것 없음.
- 서버 검색(onvif.discovery): tests/onvif(c07 몫) 밖의 서버 시험은 검색을 부르지 않는다 → targets 넣을 곳 없음.

## 검증(명령 · 결과)
(아래에 채운다)

## 남은 일
- 이 카드 밖: `port_slot.h` 에 블록 잠금 헬퍼를 공개하면 edition 시험의 잠금 파일 이름 조립을 지울 수 있다(DECISIONS 3).
