# fix-f3 — allow_basic_auth 를 끌 때(true→false) camera.basic_auth 감사가 남지 않는다

## 목표
차터 (4): allow_basic_auth 를 켜고 끄면 `camera.basic_auth` 감사가 두 행 남는다. 회귀 시험을 먼저 실패시키고, 원인을 고친다.

## 원인
`apps/nvr-server/src/ingest/audio_policy.cpp` `cameraSecurityAudits` 가 `!b.allow_basic_auth && after.allow_basic_auth`(켤 때)만 행을 만들었다. 라우트(api/routes_cameras.cpp)는 이 함수의 결과를 그대로 쓰므로 고칠 곳은 여기 하나다.

## 진행
- [x] 회귀 시험 `ApiTest.BasicAuthToggleWritesAuditBothWays`(apps/nvr-server/tests/api/api_test.cpp) — 켬 · 같은 값 다시 켬(행 없음) · 끔 → 2행, detail {false→true}, {true→false}
- [x] 수정: 조건을 `b.allow_basic_auth != after.allow_basic_auth`, detail 은 실제 이전 · 이후 값. 경고 로그는 켤 때만(`writeCameraSecurityAudits`).
- [x] PRD 감사 표 `camera.basic_auth` 행: "RTSP Basic 허용을 켜거나 끔(detail 에 이전 · 이후 값, 켤 때는 경고 로그도 남긴다)"
- [x] 결정 기록: DECISIONS.md 1

## 검증
- 빌드는 `$TEMP\bld`(build/check 는 쓰기 소유 경로 밖이라 쓰지 않음), 생성기 Visual Studio 18 2026.
- 수정 전: `nvrsrv_api_test.exe --gtest_filter=*BasicAuth*:*AudioPolicy*` → BasicAuthToggleWritesAuditBothWays FAILED(`rows.size()` 1, 기대 2). AudioPolicy 시험은 통과.
- 수정 후: `nvrsrv_api_test.exe` 전체 → 16 tests PASSED.
- 전체 검사: `scripts/check.ps1 -BuildDir $TEMP\bld` → 빌드 성공, ctest 992개 중 991 통과 · 1 실패(`EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate`, 4.68초) → 종료 코드 8.
  - 그 시험만 `ctest -R EditionServer` 로 다시 돌리니 통과(0.58초). 서버 프로세스를 띄우는 판(edition) 시험이고 이 변경(감사 조건)과 닿지 않는다 — 다른 작업과 겹친 부하 때 흔들린 것으로 본다. 고치지 않았다.

## 남은 일
- 없음. 받아들일 때 check.ps1 에서 EditionServer 시험이 다시 흔들리면 이 카드와 무관한 문제다.
