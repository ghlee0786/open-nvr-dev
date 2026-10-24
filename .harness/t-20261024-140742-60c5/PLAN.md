# PLAN — c02 S1 · S2(.nvb v2 · 검증기 · 복구 v2) 앞선 구현 적용

## 목표
브랜치 harness/t-20261024-084850-e095 의 e682937 에 있던 S1 · S2 구현(`git diff 638fd53 e682937 -- libs/nvrstore`)을
이 브랜치에 그대로 적용하고, 기존 호출부(apps/nvr-server/src/record · playback · apps/nvr-export)가 고치지 않은 채 빌드되는지,
전체 check 가 통과하는지 확인한다. 호출부 전환은 다른 카드(c03 · c04 · c12 · c13)의 일이다.

## 진행
- [x] `git diff 638fd53 e682937 -- libs/nvrstore > $TEMP/s12.patch` → `git apply` (충돌 없음 — HEAD 의 해당 파일이 638fd53 과 같았다). 10개 파일.
- [x] 주석의 내부 문서 참조(PRD · R2.x · R16 · c38) 를 설명으로 바꿨다. 확인: `grep -nE "PRD|R[0-9]+\.[0-9]|\bR16\b|\bc[0-9]{2}\b"` 결과 없음.
- [x] 성능 단언: 세 시험 파일에 없음(시간 상한 단언 없음). 5초 상한 시험(`FsyncCapWithFakeClock`)은 `tick(now)` 에 실제보다 한 시간 앞선 가짜 시각을 넣는다(결정 4).
- [x] 옛 API 는 `[[deprecated]]` 어댑터로 유지(BlockWriter(AeadContext*) · BlockReader(AeadContext*) · recoverFile(AeadContext*)) — 호출부는 손대지 않음.
- [x] Linux: 배타 생성은 `createExclusive` 의 `#ifdef _WIN32`(CreateFileW CREATE_NEW) / else(`open(O_CREAT|O_EXCL|O_CLOEXEC)`). fdatasync · ftruncate · 부모 디렉터리 fsync 도 #ifdef. 시험에 Windows 전용 API 없음. std::min/max 는 같은 형(int64_t)끼리만. 이 PC 에 GCC · WSL 이 없어 Linux 빌드는 직접 돌리지 못했다(코드 읽기로만 확인).
- [x] 전체 check(`scripts/check.ps1`) — 결과는 아래 "검증".

## 코드 위치
- `libs/nvrstore/include/nvrstore/{block,recovery,verify}.h`, `libs/nvrstore/src/{block.cpp,block_internal.h,recovery.cpp,verify.cpp}`
- 시험: `libs/nvrstore/tests/{block,recovery,verify}_test.cpp` (nvrstore_test 하나로 glob). 시험 도구는 block_test.cpp 에 정의, 나머지는 선언만(결정 7).
- 소스는 `nvr_glob_sources` 로 모이므로 CMake 수정 불필요.

## 결정
DECISIONS.md 1~8(앞선 시도에서 이어받음). 특히 1: 새 `create()` 로 쓴 파일은 옛 리더가 못 읽으니 소비자 카드는 리더를 먼저 옮긴다.
PRD 변경 필요(R2.7 · R2.8 camera 대조)는 DECISIONS 8.

## 검증
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` (주석 정리 뒤 1회) → 종료 코드 0, `100% tests passed, 0 tests failed out of 639`.
  nvrstore 블록 · 복구 · 검증 관련 ctest 56건 모두 통과.
- 호출부 빌드: 오류 없음. 옛 API 사용처에 C4996(deprecated) 경고만 난다 — nvr-export main · export_test, nvr-server app/server.cpp ·
  playback_session · recorder · storage_manager, 시험 synth · recorder_test · ingest_test · fuzz nvb_reader. 전환 카드들이 없앨 경고다.
- Linux GCC 13 빌드는 이 PC 에서 돌리지 못했다(GCC · WSL 없음). 플랫폼 분기는 코드 읽기로 확인(위 진행 항목).

## 남은 일(이 카드 밖)
- 호출부를 새 API(`BlockWriter::create(path, info, DataKey)` · `BlockReader::open(path, KeyResolver)` · `recoverFile(path, KeyResolver)` · `verifyFile`)로 옮기기 — c03 · c04 · c12 · c13. 리더 먼저(결정 1).
- 옛 어댑터 · `kKdfLegacyCompat` 삭제 — 마무리 카드.
