# PLAN — c01 흔들리는 시험을 조건 대기 · OS 포트로 (factory f-20261025-105715-5b12)

## 목표
1. `apps/nvr-server/tests/media/media_tls_test.cpp` 의 `MediaTlsTest.ClientMessageFloodIsRateLimited` · `StreamIdRangeAndStreamLimits`
   가 동시 실행 · 부하에서도 흔들리지 않게(고정 sleep 제거 → 조건 대기, 고정 포트 → 0 bind).
2. `tools/onvif-sim` 시험이 고정 포트 대신 실행마다 OS 가 고른 빈 포트를 쓰고, 준비는 응답을 조건으로 기다리게.
3. 완료: 고친 시험을 여러 번 · 병렬로 돌려 통과, `scripts/check.ps1` 종료 코드 0.

수정 허용 경로: media_tls_test.cpp · media_env.h · tools/onvif-sim/** (나머지는 다른 카드가 병렬로 고친다).

## 원인 분석
- 서버(`apps/nvr-server/src/media/media_server.cpp` `takeToken()`)의 C→S 토큰 버킷(초당 100 · 순간 200)은 서버가 메시지를
  **처리한 시각** 으로 채워진다. 예전 StreamIdRange 시험은 12 ms sleep 으로 초당 80건을 맞췄지만, 서버 io 스레드가 부하로
  멈췄다가 쌓인 메시지를 몰아 처리하면 그 사이 버킷은 200 에서 멈추고(상한) 쌓인 것이 200 을 넘으면 rate_limited 로 끊긴다.
- 예전 Flood 시험은 PING 을 하나씩 '쓰기 완료'를 기다리며 보냈다 — 부하로 송신이 초당 100건보다 느려지면 버킷이 끝내 비지
  않아 ERROR 를 못 받고 5초 대기에 걸린다.
- fixture(media_env.h)는 `allocatePort()`(0 bind → 닫음 → 그 번호로 다시 bind)를 써서 닫았다 여는 틈이 있었다.

## 한 일
- [x] media_env.h: `server_->start("127.0.0.1", 0)` — OS 가 고른 포트를 `server_->port()` 로 읽는다(모든 media 시험이 이미
      `server_->port()` 만 쓴다 — 동작 같음). `waitUntil` 을 static 으로(PacedSender 가 쓴다, 기존 호출 그대로).
- [x] media_tls_test.cpp: `MediaTlsTest::PacedSender` — 묶음(20건)+PING 을 보내고 PONG 을 받은 뒤에만 다음 묶음, 토큰은
      'PONG 받은 뒤 ~ 다음 송신' 시간으로만 채워 센다(서버 버킷 ≤ 이 셈이 늘 성립). 그사이 받은 ERROR 를 모아 돌려준다.
      StreamIdRangeAndStreamLimits 는 sync() 로 받은 ERROR 목록을 정확히 검사(개수 · stream_id · code · limit).
- [x] Flood: PING 1000건(16 KB, TLS 레코드 하나)을 한 번의 쓰기로 묶어 보내고 ERROR 또는 연결 종료까지 되풀이(마감 60초).
      ERROR 를 받으면 rate_limited · fatal 검사 후 종료 확인, ERROR 없이 끊겼으면 종료로 판정(DECISIONS 2).
- [x] onvif-sim: `tests/cameras_test.json` 포트를 모두 0 으로. 시험(`assign_ports`)이 0 bind 로 빈 포트를 받아(모두 고를 때까지
      쥐고 있어 서로 안 겹침, RTP 는 짝수 + 다음 번호 UDP 짝) 임시 폴더의 구성에 써서 setup/up. 띄우기 실패 · Discovery 실패면
      새 포트로 최대 3번. 끝나면 `sim-media/run-<제어 포트>` 와 임시 폴더를 지운다. `ctl()` 은 CFG 에서 포트를 읽는다.
      지난 실행 잔여를 내리던 `down`(고정 포트 전제)은 뺐다.
- [x] simmedia.py: setup 임시 파일 이름에 pid(같은 sim-media 를 쓰는 setup 이 동시에 돌 때 충돌 방지).
- [x] README · CMakeLists 의 고정 포트 설명 고침.

## 검증(명령 · 결과) — 모두 이 세션에서 돌림
- 빌드: `cmake -S . -B build/check -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:\workspace_cpp\nvr-deps` → `cmake --build build/check --config Release --target nvrsrv_media_test` 종료 0.
- 두 시험을 프로세스 8개 동시 × `--gtest_repeat=20`
  (`nvrsrv_media_test.exe --gtest_filter=MediaTlsTest.ClientMessageFloodIsRateLimited:MediaTlsTest.StreamIdRangeAndStreamLimits`)
  → 8개 모두 20회 PASSED, exit 0(160회 통과).
- `nvrsrv_media_test.exe` 전체 → 25 tests PASSED(다른 media 시험도 그대로).
- onvif 시험 3개를 동시에(`python -m unittest discover -s tools/onvif-sim/tests -v` ×3) → 셋 다 `Ran 23 tests … OK`.
  끝난 뒤 sim-media 에 이번 실행의 run-<포트> 폴더가 남지 않음(run-28000 은 예전 고정 포트 실행이 남긴 것이라 둠).
- `ctest --test-dir build/check -C Release -R "onvif_sim_tests|MediaTlsTest" --repeat until-fail:20 -j 8 --timeout 900`
  → `100% tests passed, 0 tests failed out of 12`(1184초, 그사이 check.ps1 빌드도 겹쳐 돌아 부하 조건).
- `scripts/check.ps1`: 1회째는 위 ctest 반복이 kcrypto.dll 을 쥐고 있어 링크 LNK1104(제가 겹쳐 돌린 탓).
  2회째 종료 코드 8 — 734개 중 1개 실패: `RealServer.LoginLayoutAndLiveVideoFromServerProcess`
  (apps/nvr-client/tests/e2e/real_server_test.cpp:95, 탭 t4 대기 시간 초과). 혼자 돌려도 실패한다. 이 시험은 onvif-sim 을 쓰지 않고
  이 카드는 시험 소스만 바꿨으므로 원래 있던 실패다(앞선 작업 t-20261025-103340 · t-20261025-104457 이 바로 이 실패를 다룸).
  apps/nvr-client 는 이 카드 범위 밖이라 고치지 않았다. 고친 시험(MediaTlsTest 11개 · onvif_sim_tests)은 check 에서도 모두 통과.

## 남은 일 / 메모
- 다른 media 시험(media_server_test.cpp 의 API 서버 `allocatePort` 등)은 카드 범위 밖이라 그대로 둔다.
- onvif 시험 안의 짧은 sleep(PTZ 이동 0.6초, 잠금 풀림 대기, 폴링 간격)은 시간 자체를 재는 시험이거나 마감 있는 폴링이라 둔다.
