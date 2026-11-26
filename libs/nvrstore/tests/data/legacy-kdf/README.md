# kdf 0x80 표본 .nvb (시험 자료)

녹화기 v2(S5) 전 판의 녹화기가 쓰던 형식 — 옛 `BlockWriter(path, info, AeadContext*)` 생성자가 쓴 파일(헤더 바이트 58 = `0x80`,
PRD R2.2). 그 쓰기 생성자를 지운 뒤에도 기존 설치의 녹화를 읽는지 `legacy_kdf_test.cpp` 의
`CommittedSampleIsReadVerifiedRecoveredAndIndexed` 가 이 파일로 확인한다.

| 파일 | cipher_suite | 내용 |
|---|---|---|
| `aria256.nvb` | 1 (ARIA256-GCM) | file_id 7 · 카메라 `0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10` · key_id 42 · 2026-10-01 01:00 UTC 부터 1초 세그먼트 2개(30fps, 합성 H.264 프레임 60개) |
| `lea256.nvb` | 2 (LEA256-GCM) | 같음 |

- 키: **시험 전용, 비밀 아님.** DEK = 바이트 `i` 가 `(1 × 31 + i) mod 256`(i = 0..31) 인 32바이트(`block_test.cpp` 의
  `makeKey(suite, 1, 42)`). 운영 키와 관계없다.
- 프레임: `test_util.h` 의 `makeFrame` 에 `std::mt19937(7)` — 시험이 같은 시드로 다시 만들어 바이트를 대조한다.
  file_salt 는 쓸 때마다 새로 뽑으므로 다시 만들면 파일 바이트는 달라진다(내용 대조는 그대로 통과).
- 다시 만들기(쓰기 생성자가 남아 있는 판에서만):
  `set NVR_WRITE_LEGACY_SAMPLES=<이 폴더>` 뒤
  `build/check/bin/Release/nvrstore_test.exe --gtest_also_run_disabled_tests --gtest_filter=*DISABLED_WriteCommittedSample*`
