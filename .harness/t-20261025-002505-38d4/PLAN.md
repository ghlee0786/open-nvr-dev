# PLAN — S7 재생 경로 확인 (다시 넣기)

## 목표
playback_session 에서 `peekHeader → keys_.byId → BlockReader(path, aead)` 를 `BlockReader::open(path, resolver)` 로 바꾼다.
resolver 는 KeyRing 에서 DEK 를 찾는다. 헤더 태그 실패 파일은 열지 않고 `recording.integrity` 이벤트를 남긴다.
Downgrade 레코드는 건너뛰고 경고한다. DEK · 파일 키 · 감싼 키 바이트가 STREAM_INFO · FRAME 에 없음을 회귀 시험으로 고정한다.

## 배경
- 앞선 시도 t-20261024-224539-5d76(커밋 4fa2708, 병합 b92f4aa)이 같은 일을 끝냈지만 통합 브랜치에서 되돌려졌다(3353364).
  되돌린 까닭은 check.ps1 이 vcpkg 파일 잠금(`vcpkg-running.lock`) 대기로 시간 초과가 난 것이다. 코드 실패는 아니었다.
- 그 사이 `apps/nvr-server/src/playback` · `tests/playback` · `libs/nvrstore/include` 는 바뀌지 않았다(`git diff a575898 HEAD -- …` 결과 없음).
  그래서 4fa2708 의 apps/ 변경을 그대로 다시 적용했다(`git apply`).

## 진행
- [x] 4fa2708 의 변경 다시 적용 — playback_session.cpp, tests/playback/{synth.h, synth.cpp, playback_integrity_test.cpp}
- [x] 결정 기록 복사(DECISIONS.md — 앞선 시도와 같음)
- [x] scripts/check.ps1 종료 코드 0 확인

## 코드 위치
- `apps/nvr-server/src/playback/playback_session.cpp` — `CameraReader::openSegment`(열기 · 예외 분류), `resolve`(KeyRing → DataKey), `skipBad`(AuthFailed · Downgrade), `integrity`(events.db 에 파일당 한 번)
- `apps/nvr-server/tests/playback/playback_integrity_test.cpp` — NoKeyMaterialOnWire · TamperedHeaderFileSkippedWithEvent · TamperedRecordSkippedWithEvent
- `apps/nvr-server/tests/playback/synth.{h,cpp}` — 새 쓰기 API(`BlockWriter::create`) · `wrappedKeys()`

## 확인
- 1차 `scripts/check.ps1` → 종료 8. 734개 중 `onvif_sim_tests` 1건 실패(`test_reboot`: 재부팅 창이 부하로 짧아져
  ffprobe 가 이미 성공 — `tools/onvif-sim` 의 시각 경합, 이 카드와 무관). PlaybackIntegrityTest 3건 · PlaybackTest 전부 통과.
- `ctest -R "onvif_sim_tests|^Playback|MediaServer"`(check.ps1 밖에서 직접) → 재생 · Media 36건 통과, onvif_sim_tests 는 시간 초과(check.ps1 이 잡는 환경이 없어서로 보임).
- 2차 `scripts/check.ps1` → 종료 0, `100% tests passed, 0 tests failed out of 734`(Disabled 4 · Skipped 1 은 원래 그대로).
- Linux GCC 13 빌드는 이 PC 에서 돌려 보지 못했다.

## 남은 일
없음. 남은 틈(헤더 key_id 만 바꾼 파일은 이벤트 없이 경고만)은 DECISIONS.md 4 에 적었다.
