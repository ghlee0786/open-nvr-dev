# PLAN — c06 (d) scripts · run-demo 슬롯화 · 실행 폴더 · 데스크톱 잠금

factory f-20261025-152126-deaa 의 카드 c06. 이미 합쳐진 것: c01(검사 복구) · c02(포트 슬롯 공용 헬퍼) · c03(C++ 시험 포트) ·
c05(onvif-sim 슬롯 포트 · 유니캐스트 검색) · c07(서버 onvif.discovery 설정) · c08(클라이언트 --settings-dir).

## 목표
scripts/check.ps1 · scripts/e2e.ps1 · .dev/run-demo.ps1 이 시작할 때 `scripts/lib/NvrPortSlot.psm1` 로 포트 슬롯을 잡고
NVR_PORT_BASE 를 자식에 넘긴다. 고정 포트를 모두 계약 2 오프셋(`Get-NvrPort`)으로, 데이터 · 로그 · run.json · pid 파일은
`Get-NvrRunDir`(data/demo/slot-NN · data/e2e/slot-NN) 아래로. -Keep 동안은 보관 프로세스(-Keeper -WatchPidFile)가 슬롯을 쥔다.
e2e: 클라이언트 --e2e-port B+3 · --settings-dir <실행 폴더>/client-<시나리오>, 계약 7 변수, needs_focus 시나리오만 데스크톱 잠금.

## 진행
- [x] scripts/check.ps1 — SelfTest 다음에 `Enter-NvrPortSlot`(자동 1..49 또는 물려받음), 슬롯 번호를 출력. 잠금은 프로세스 끝에 풀림.
- [x] .dev/run-demo.ps1 — `-Slot`(기본 "0", auto, 번호). NVR_PORT_BASE 가 있으면 물려받음. 아니면 보관 프로세스로 잡음
      (auto 는 번호를 먼저 알아낸 뒤 — DECISIONS 2). 사용 중이면 "-Slot auto 또는 다른 번호" 안내 후 실패.
      -ApiPort · -MediaPort 기본 0 = 슬롯 포트. 서버 설정에 api_port · media_port · peer_port · onvif.discovery{multicast:false,
      targets:[127.0.0.1:B+15]} 를 실행마다 써 넣고 `--data-dir` 로 띄움. sim 은 `up --port-base B`(멀티캐스트 없음),
      cameras.json 의 카메라 포트(오프셋)를 B+오프셋으로 풀어 조사 · 등록. 클라이언트 --settings-dir + NVR_CLIENT_DATA_DIR.
      run.json(slot · port_base · keeper_pid · pid 들) · pids.txt(보관 프로세스 감시) 는 data/demo/slot-NN.
      -Stop 은 자기 슬롯만(잠그지 않음), 보관 프로세스까지 끝냄. 기록 없으면 sim 을 건드리지 않음(DECISIONS 5).
- [x] scripts/e2e.ps1 — Get-FreePort 없앰. `-Slot` 추가(시작: 선택, -Stop: 필수 — DECISIONS 4). 평소엔 이 프로세스가 슬롯을 쥐고,
      -Keep 이면 보관 프로세스(감시 파일 data/e2e/slot-NN/pids.txt = e2e PID + 서버 · sim PID). 드라이버 포트 B+3.
      데모 run.json 은 data/demo/slot-NN 에서 읽음. 계약 7 변수 ${port_base} · ${sim_rtsp_port} · ${sim_camera_port_<k>}.
      클라이언트 --settings-dir data/e2e/slot-NN/client-<시나리오>(시작 전 비움) + NVR_CLIENT_DATA_DIR. needs_focus 시나리오만
      Enter-NvrDesktopLock … Exit-NvrDesktopLock. 산출물 · compare · results.json 은 data/e2e/slot-NN.
- [x] scripts/e2e-compare.ps1 — 기본 -Out 은 NVR_PORT_SLOT 이 있으면 data/e2e/slot-NN/compare. 임시 HTML · 헤드리스 브라우저
      프로필을 실행마다 따로(PID+GUID) 만들고 끝에 지움(같은 프로필을 두 브라우저가 쓰면 뒤의 것이 실패).
- [x] .dev/check-playback.py — --slot(기본 NVR_PORT_SLOT → 0) 의 run.json 에서 api_base · fingerprint, https/tls:// 지문 확인(DECISIONS 6).
- [x] scripts/check.sh — 변경 없음(DECISIONS 7).
- [x] 문서: .dev/README-demo.md(슬롯 · 실행 폴더 · 포트 표) · apps/nvr-client/e2e/README.md(슬롯 · 폴더 · needs_focus · 변수 · drag 설명 — c04 DECISIONS 2 의 요청 반영).
- [x] scripts/e2e.ps1 — 프리셋 생성기(VS 2022 고정)를 Find-Generator 로 덮어쓰기(VS 2026 만 있는 PC), 생성기가 다른 캐시면 --fresh.
- [x] 검증(아래 "검증" 에 결과)

## 코드 위치
- 공용 헬퍼(읽기 전용, c02): scripts/lib/NvrPortSlot.psm1 — Enter-NvrPortSlot · Exit-NvrPortSlot · Get-NvrPort · Get-NvrRunDir · Enter/Exit-NvrDesktopLock.
- onvif-sim(읽기 전용, c05): tools/onvif-sim/onvif_sim.py(`--port-base`, `--multicast`), cameras.json 의 포트는 오프셋.
- 서버 설정(읽기 전용, c07): apps/nvr-server/src/onvif/discovery.cpp parseDiscoveryOptions, app/config.cpp(api/media/peer_port, --data-dir).
- 클라이언트(읽기 전용, c08): apps/nvr-client/src/app/main.cpp `--settings-dir` · `--e2e-port`.

## 검증
(명령과 결과는 아래에 차례로 적는다)
- 슬롯 사용 중 경로(격리 잠금 폴더 NVR_DEV_LOCK_DIR=$TEMP/locks 로 슬롯 0 을 잡아 둔 채):
  `run-demo.ps1 -NoClient` → "포트 슬롯 0 이 사용 중이다 … -Slot auto 또는 다른 번호를 준다", 종료 1.
  `run-demo.ps1 -Stop -Slot auto` → "-Stop 에는 … -Slot 으로 준다", 종료 1. `run-demo.ps1 -Stop -Slot 3`(기록 없음) → 안내만, 종료 0.
  `e2e.ps1 -Stop`(-Slot 없음) → "-Stop 에는 … -Slot 으로 준다", 종료 1.

- 인자 없는 데모: `powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1` → 종료 0. "포트 슬롯 0(기준 포트 20000) ·
  실행 폴더 data/demo/slot-00", onvif-sim ONVIF 20021~ · RTSP 20011 · WS-Discovery UDP 20015, REST https://127.0.0.1:20000 ·
  Media tls://127.0.0.1:20001, 탐색 10대(유니캐스트), 10대 등록 · 녹화 10/10, 클라이언트 --settings-dir data/demo/slot-00/client.
  run.json 에 slot · port_base · keeper_pid · sim/server/client pid, pids.txt 에 PID 4개.
  - 같은 상태에서 한 번 더 `run-demo.ps1 -NoClient` → "포트 슬롯 0 이 사용 중이다 … -Slot auto 또는 다른 번호를 준다", 종료 1.
  - `python .dev/check-playback.py` → "재생 확인 10/10대"(Media 는 평문 재시도 — DECISIONS 8).
  - `run-demo.ps1 -Stop` → 클라이언트 · 서버 · onvif-sim · 보관 프로세스 종료, 종료 0. 네 PID 모두 사라짐 확인.
- `scripts/e2e.ps1 -Scenario apps/nvr-client/e2e/scenarios/s1-smoke.json`(PowerShell 에서, build/e2e 새로 빌드) → 슬롯 1(20400),
  "s1-smoke 통과 28.4 10/10", "모두 통과 1 / 1", 종료 0. grid.png 에 2×2 라이브 영상 · 비교 이미지 data/e2e/slot-01/compare/s1-smoke-S1.png.
- s8-discovery 격리: 먼저 `run-demo.ps1 -Slot auto -NoClient` → 슬롯 1(sim 20421~20430) 을 띄운 채
  `scripts/e2e.ps1 -NoBuild -Keep -Scenario …/s8-discovery.json` → 슬롯 2(20800), "s8-discovery 통과 24.8 28/28".
  두 서버에 REST 로 다시 검색($TEMP/scan.py): 슬롯 2 → 10대, xaddr 포트 20821~20830 만 / 슬롯 1 → 10대, 20421~20430 만.
  클라이언트 search.png 도 "응답 10" · 127.0.0.1:20821~20830. -Keep 의 보관 프로세스 살아 있음 확인 →
  `e2e.ps1 -Stop -Slot 2`(종료 0, 서버 · sim · 보관 프로세스 종료) · `run-demo.ps1 -Stop -Slot 1`(종료 0). 남은 프로세스 없음.
- needs_focus: `e2e.ps1 -NoBuild -Scenario …/s1-live-tab-undo.json` → "needs_focus — 데스크톱 잠금을 기다린다" 후 잠금을 얻고 진행.
  시나리오 자체는 단계 #8 `wait S1-13` 시간 초과로 실패 — 새 탭은 생겼으나 objectName `S1-13` 이 클라이언트에 없다(단축키 전 단계,
  시나리오 · 클라이언트 쪽 문제로 이 카드 밖).
- check.ps1: (1차) 종료 8 — ctest 의 gtest 목록 수집(DISCOVERY_TIMEOUT 5초, cmake/NvrGlob.cmake)이 nvrcore_test 에서 시간 초과.
  (2차) 종료 1 — 데모 서버를 build/check 에서 띄워 둔 채 돌려 kcrypto.dll 이 잠겨 링크 실패(내 실행 순서 실수).
  (3차) 종료 8 — 같은 gtest 목록 수집 시간 초과(nvr_client_screens_discovery_test). 원인 조사: 이 PC 에서 새로 빌드한 실행 파일은
  빈 `int main(){return 0;}` 까지 시작에 3~6초 걸린다(whoami.exe 0.06초, PATH 무관, main checkout 의 빌드도 9초) — OS 의 실행 파일
  검사로 보이며 CPU 100%(다른 worktree 빌드) 일 때 5초를 넘는다. 내 변경(NVR_PORT_BASE 유무)과 무관(둘 다 3.1초).
  (4차, PowerShell 에서 · 데모 등 아무것도 띄우지 않은 채) "check: 포트 슬롯 1(기준 포트 20400)" → "100% tests passed, 0 tests failed
  out of 1006", 종료 0.

## 남은 일 · 참고
- data/demo/slot-00 · slot-03 빈 폴더는 위 시험이 만든 것(gitignore 된 data/, 소유 경로 밖이라 Bash 로 지우지 못함). 데모 · e2e
  실행 폴더(data/demo/slot-00·01·02, data/e2e/slot-01·02)도 남아 있다 — 다음 실행이 다시 쓴다.
- Git Bash 에서 e2e.ps1 을 띄우면 `_CL_=/MP2` 가 경로로 바뀌어 cmake 구성이 실패한다(check.ps1 은 Repair-ClEnv 로 고침). e2e 는
  PowerShell 에서 돌린다. 필요하면 Repair-ClEnv 를 공용 모듈로 옮겨 e2e.ps1 도 쓰게 한다(이번 범위 밖).
- e2e.ps1 의 `cmake --preset e2e` 는 프리셋의 "Visual Studio 17 2022" 때문에 VS 2026 만 있는 이 PC 에서 실패했다 → `-G (Find-Generator)`
  와, 캐시의 생성기가 다르면 `--fresh` 를 붙이도록 고쳤다.
- 서버 Media 가 tls:// 로 알리면서 평문으로 여는 불일치(DECISIONS 8) — 서버 카드가 고쳐야 한다.
- -Keep 으로 돌린 e2e 를 다른 프로그램이 파이프로 받으면(예: PowerShell `*>`) 남은 서버가 출력 핸들을 물려받아 호출 쪽이 기다린다 — 예전과 같은 성질.
