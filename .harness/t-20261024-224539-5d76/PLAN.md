# PLAN — S7 재생 경로 확인(factory f-20261024-135341-e663 카드 c13)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) S7:
- 재생 세션의 `peekHeader → keys_.byId → BlockReader(path, aead)` 를 `BlockReader::open(path, resolver)` 로. resolver 는 KeyRing 에서 DEK 를 찾는다.
- 헤더 태그 실패 파일은 열지 않고 `recording.integrity` 이벤트.
- `Downgrade` 레코드는 건너뛰고 경고.
- DEK 가 클라이언트로 나가지 않음을 회귀 시험으로 고정.
- 완료 기준: STREAM_INFO · FRAME 바이트에 DEK · 파일 키 · 감싼 키 없음 · 헤더 변조 파일 → 건너뜀 + 이벤트.

## 고칠 수 있는 파일
`apps/nvr-server/src/playback/playback_session.{h,cpp}` · `apps/nvr-server/tests/playback/**`. 그 밖(media_server.cpp 등)은 읽기만.

## 관련 코드
- `apps/nvr-server/src/playback/playback_session.cpp` `CameraReader::openSegment` — 파일을 여는 곳. `resolve` · `skipBad` · `integrity` 를 더했다.
- `libs/nvrstore/include/nvrstore/block.h` — `BlockReader::open`(HeaderAuthFailed · BadHeader · BadVersion · KeyMissing 예외), `ReadStatus::Downgrade · End`.
- `libs/nvrstore/include/nvrstore/keys.h` — `KeyRing::byId`(DEK 사본). `nvr::store::DataKey` 로 옮기는 변환은 nvr-export(`apps/nvr-export/src/main.cpp` `resolve`)와 같다.
- `RecIndex::events()` — events.db(결정 1).
- 시험: `apps/nvr-server/tests/playback/playback_integrity_test.cpp`(새), `synth.{h,cpp}`(새 쓰기 API · `wrappedKeys()`).

## 진행
- [x] openSegment → `BlockReader::open` + KeyRing resolver. DEK 사본은 열기 뒤 버린다(리더에는 파일 키만). 옛 `aead_` 멤버 삭제.
- [x] HeaderAuthFailed · BadHeader → 그 세션에서 다시 열지 않음(`bad_files_`) + `recording.integrity`. BadVersion · KeyMissing → 경고만.
- [x] 레코드 AuthFailed · Downgrade → 건너뜀 + 경고 + 이벤트(파일당 한 번). `End`(FILE_END 뒤)는 깨짐 경고를 내지 않는다.
- [x] synth 를 `BlockWriter::create` 로, `close(CloseReason::Stop)`.
- [x] 시험 3개: NoKeyMaterialOnWire · TamperedHeaderFileSkippedWithEvent · TamperedRecordSkippedWithEvent.
- [x] 빌드 · 시험 실행(아래 '검증')
- [x] scripts/check.ps1

## 검증
- `cmake --build build/check --config Release --target nvrsrv_playback_test nvrsrv_media_test` → 0
- `nvrsrv_playback_test.exe` → 23개 통과(새 3개 포함). 처음에는 헤더 변조 시험이 실패했다 — 오프셋 40 은 key_id 라 KeyMissing 이 됐다(결정 4). created_us(48)로 바꾼 뒤 통과.
- `nvrsrv_media_test.exe` → 25개 통과(synth 를 같이 쓴다).
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 723`(Disabled 4개는 원래 꺼져 있음).
- Linux GCC 13 빌드는 이 PC 에서 돌리지 못했다(표준 C++ · 기존 관용구만 썼다).

## 남은 일 · 참고
- media_server.cpp 는 고치지 않았다(생성자 그대로라 필요 없음).
