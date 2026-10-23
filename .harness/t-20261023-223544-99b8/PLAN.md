# PLAN — c3 nvrstore(.nvb 블록 파일 · 복구 스캔 · recindex.db · 키 계층)

## 목표
`libs/nvrstore`(정적 대상 `nvrstore`, namespace `nvr::store`)를 PRD R2 · R1.5 와 factory 계약 4 그대로 구현하고,
`libs/nvrstore/tests` 의 GoogleTest 로 검증한다. 기준은 `scripts/check.ps1` 통과.

명세 위치
- PRD: `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` — R1.5(키 계층, 155행~), R2.1~R2.3(171행~)
- 계약 4 전문: factory 실행 기록 `<메인 저장소>/.git/harness/factory/f-20261023-213639-5880/run.json` 의 `plan.contracts`
  (`[4. libs/nvrstore …]` 절). 작업 지시에는 잘려 있어 거기서 읽었다.

## 진행
- [x] `include/nvrstore/block.h` · `src/block.cpp` — BlockWriter · BlockReader
- [x] `include/nvrstore/recovery.h` · `src/recovery.cpp` — recoverFile
- [x] `include/nvrstore/recindex.h` · `src/recindex.cpp` — RecIndex(SQLite WAL)
- [x] `include/nvrstore/keys.h` · `src/keys.cpp` — KeyStore · KeyRing · recFilePath
- [x] `src/block_internal.h` — 쓰기와 복구가 함께 쓰는 레코드 인코딩 · 파일 도구(내부)
- [x] `CMakeLists.txt` · `tests/CMakeLists.txt` · 시험 4개 파일(23 case)
- [x] 결정 기록 `DECISIONS.md`(8개)
- [x] `scripts/check.ps1` 전체 통과 확인(아래 "검증")

## 구조 · 구현 요점(새로 보는 사람용)
- 파일 I/O 는 `std::FILE*`(Windows 는 `_wfopen` — 한글 경로). 쓰기는 CRT 버퍼를 끄고 자체 64 KiB 버퍼를 쓴다.
  `endSegment` 는 버퍼를 OS 로 내보내고(fflush) 정책이 Segment 면 `FlushFileBuffers`/`fdatasync`. Second 는 writeFrame 때
  1초가 지났으면 동기화, None 은 하지 않는다. close 는 None 이 아니면 동기화한다.
- 헤더 cipher_suite 는 `aead ? aead->suite() : 0` 으로 정한다(FileHeaderInfo.cipher_suite 는 무시).
  헤더는 생성자에서 바로 내보내 `peekHeader` 가 첫 세그먼트 전에도 key_id 를 읽는다.
- 레코드: 헤더 32B(LE, CRC32 = nvr::crc32(bytes[0..28))) + payload(ENCRYPTED 면 암호문) + tag 16B(ENCRYPTED 일 때만).
  AEAD nonce = file_id(BE 8) ‖ seq(BE 4), aad = 헤더 32B. SEG_BEGIN/SEG_END 의 codec 바이트는 세그먼트 코덱, track 은 video.
- 플래그: key → KEY, key 이면서 `nal::hasParamSets` → CONFIG, `Frame.discontinuity` → DISCONTINUITY, aead 있으면 ENCRYPTED.
- SegmentSummary.bytes 는 FRAME payload(평문) 합, end_us 는 프레임 ts 의 최댓값(프레임이 없으면 start_us).
- 리더: 헤더 CRC 가 맞으면 길이를 믿고 커서를 넘기므로 AuthFailed 뒤에도 계속 읽는다. BadHeader/Truncated/Eof 는 커서를
  옮기지 않는다. 매 읽기 전에 `clearerr` 하므로 쓰는 중인 파일을 EOF 뒤에도 이어 읽는다. payload 256 MiB 초과는 BadHeader.
- 복구: header_mac 이 맞지 않으면 예외(키 실수로 파일 전체를 자르지 않게). AuthFailed 는 건너뛰며 셈, BadHeader/Truncated 에서
  멈춤. valid_end = 마지막 Ok 레코드 끝 → 자르기 → 열린 세그먼트면 SEG_END 를 덧붙임. 덧붙이는 SEG_END 의 seq 는 본 적 있는
  (잘린 것 포함) 최대 seq + 1 — 논스 재사용 방지.
- recindex: 스키마는 R2.3 문장에 `IF NOT EXISTS` 만 더했다. 모든 메서드는 mutex 로 잠근다. addSegment 는 한 트랜잭션에서
  앞 span(start_us ≤ seg.start)이 같은 kind 이고 간격 < 2초면 늘리고, 아니면 새로 만들며, 뒤 span 과 이어지면 합친다.
  deleteFile 은 지운 세그먼트에 걸친 spans 를 지우고 그 구간의 남은 세그먼트로 다시 만든다. createFile 은 file_id 재사용을
  막으려고 `PRAGMA user_version` 에 최고 수위를 둔다(DECISIONS 2).
- 이벤트: "" 문자열 · acked_us 0 은 NULL 로 저장. acked 는 `acked_us IS NOT NULL`. tod = ((start_us/1e6 + tz*60) mod 86400).
- keys: kek.bin JSON(v, kdf, iter, salt, nonce, wrapped(ct32‖tag16), kek_id), KEK 감쌀 AAD "nvr-kek". 다시 열 때는 파일의 iter 를
  쓴다. wrap = nonce(12)‖ct‖tag(16), KEK 로 ARIA-256-GCM. KeyRing 은 (camera, day) → key_id, key_id → DataKey 캐시.
  같은 날 키가 있으면 요청 suite 와 달라도 저장된 suite 를 준다. shred 는 keys 행 삭제 + 캐시 제거(마지막 참조가 사라질 때
  AeadContext 소멸자가 키를 제로화).

## 검증(이 세션에서 돌린 명령과 결과)
- 기준(변경 전) `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → EXIT=0, 85/85 통과(2개 Disabled).
- `cmake --build build/check --config Release --target nvrstore_test` → 경고 0, 오류 0.
- `build/check/bin/Release/nvrstore_test.exe` → `[  PASSED  ] 23 tests.`(약 3.5초)
- 최종 검사: 변경 후 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → EXIT=0,
  `100% tests passed, 0 tests failed out of 108`(기존 85 + nvrstore 23), 빌드 로그에 `warning C` 0건.
- 병렬: `ctest --test-dir build/check -C Release -j 8 -R "StoreTest|RecIndexTest|RoundTrip"` → 30/30 통과.

시험 목록(`libs/nvrstore/tests`)
1. `block_test.cpp` — RoundTrip(ARIA256 · LEA256 · Plain): 세그먼트 3 × 프레임 100, 내용 · ts · 플래그 · seq · SEG JSON ·
   RecordLocation · 파일 크기. 암호문 1바이트 변조 → 그 레코드만 AuthFailed, 차례 읽기도 끝까지. keyframes 오프셋 →
   key FRAME. 헤더 변조 · 다른 키 → headerMacOk false. 쓰는 중 파일 이어 읽기. 세그먼트 밖 쓰기 거부.
2. `recovery_test.cpp` — 원본을 레코드 경계 전부 + 임의 40곳 + 경계값에서 잘라 recoverFile → 기대 valid_end · truncated ·
   세그먼트 요약 · 다시 읽기 일관성 · 두 번째 복구는 변화 없음. 가운데 손상 1개, truncate=false, 틀린 키 거부.
3. `recindex_test.cpp` — 스키마 · WAL · 다시 열기, span 늘리기/나누기(2초 경계 · kind), 세그먼트 질의 · keyframes BLOB,
   deleteFile 정리 · file_id 비재사용, keys 테이블, 이벤트 필터 · tod(tz 반영 · 자정 넘김) · 커서 페이징, 달력(tz).
4. `keys_test.cpp` — KeyStore 생성 → 다시 열기 · kek.bin 형식 · 틀린 패스프레이즈 거부, KeyRing 같은 날 같은 키 · byId ·
   새 KeyRing 에서도 같은 키 · shred 뒤 byId 없음, KeyRing DEK 로 쓴 .nvb 를 peekHeader → byId → 읽기.

## 남은 일 · 참고
- 없음(카드 범위 안). 다른 카드가 쓸 때 참고: `RecIndex::handle()` 은 객체 잠금 밖이다. recoverFile 의 예외(키 불일치)는
  호출 쪽이 파일을 damaged 로 표시해 처리한다.
