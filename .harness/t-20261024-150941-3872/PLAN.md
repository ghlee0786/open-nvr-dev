# PLAN — c03 S4: recindex v2(캐시) · events.db · FileIdAllocator · 재구축

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) S4 와 PRD R2.3 · R2.5 를 따른다.
- 스키마 v2(meta · rec_files.day/last_seq · recovered/deleting · volumes.role spare/state/state_us · segments.time_flags · 인덱스 rf_cam_time · rf_key · rf_vol_time · seg_file)
- 쓰기 연결 1 + 읽기 연결 4(query_only) · 체크포인트 정책(wal_autocheckpoint 1000 · journal_size_limit 64 MiB · 30초 PASSIVE · 한가할 때 5분 TRUNCATE)
- events 표 → `EventIndex`(events.db). keys(c31) · bookmarks(c23) 표는 남김
- `createFile` 이 id 를 받음, 고수위는 `meta.file_id_hw`, `FileIdAllocator` 가 시작 때 볼륨을 훑음
- handle() 를 쓰던 storage_manager · playback/routes 의 직접 SQL → 메서드, 이벤트 소비자 camera_session_manager → EventIndex
- deleteFile 배치(5,000행) · markDeleting · rebuild · reconcile

## 진행
- [x] `libs/nvrstore/include/nvrstore/event_index.h` · `src/event_index.cpp` — 옛 RecIndex 이벤트 API 를 옮김(+ byId · cameras · calendar 이벤트 수)
- [x] `file_id_allocator.h/.cpp` — `listRecFiles(volume)` · `FileIdAllocator(RecIndex&)`
- [x] `recindex.h/.cpp` v2 — open(quick_check · 판 검사 · 옆으로 옮김 · 옛 events 이전), 연결 풀, 유지 스레드, volumes()/setVolumeState/isOnline, createFile(id), updateFile(last_seq), markDeleting, deleteFile(spans 고침 + 배치), fileIdHighWater, segmentsOfFile, calendar(녹화만), rebuild, reconcile, events() 임시 접근자
- [x] 서버: storage_manager(volumes() · markDeleting 순서), playback/routes(events() · calendar 합치기 · ack 는 byId), camera_session_manager(EventIndex* 생성자 + RecIndex* 위임 생성자)
- [x] 시험: recindex_test(전면 갱신) · event_index_test(새) · recindex_load_test(새, load) · record_env.h(sql 은 따로 연결) · synth.cpp(FileIdAllocator + createFile(id, path)) · routes_test · ingest_test(events())
- [x] 빌드 · 시험 · check.ps1 (아래 "검증" 에 결과)
- [x] 부하 시험에서 찾은 문제 고침: 자동 체크포인트를 커밋 경로 밖(WAL 훅 → 유지 스레드의 따로 연 연결)으로, 파일 삭제의 쓰기 잠금이 녹화 커밋에 양보(`WriteLock` bulk)

## 결정
`.harness/t-20261024-150941-3872/DECISIONS.md` 1~10. 요약: handle() 는 소유 밖 호출부(recorder.cpp · keys_legacy.cpp) 때문에 deprecated 로 남김, EventIndex 는 RecIndex::events() 임시 접근자, v1 DB 는 events 이전 후 옆으로 옮김, createFile(row.id=0) 은 옛 호출부 호환, 체크포인트는 내부 스레드.

## 새로 온 사람이 알아야 할 것
- 코드: `libs/nvrstore/src/recindex.cpp`(스키마 상수 kSchema, `inspect` · `moveAside` · `repairSpans` · `insertSegment` · `indexFile` · `reconcile`), `event_index.cpp`, `file_id_allocator.cpp`.
- 시작 순서(S5 · A1 이 배선): `RecIndex::open → ensureVolume(볼륨마다) → needsRebuild() 면 rebuild(resolver) → reconcile(resolver) → FileIdAllocator(index) → 녹화 시작`. resolver 는 KeyRing 의 `byId` 로 `store::DataKey` 를 만든다.
- 남은 일(다른 카드): recorder.cpp 를 FileIdAllocator + createFile(id, path) 로(S5) → handle() 삭제, server.cpp 가 EventIndex 를 따로 열어 RouteContext::events 에(c11) → RecIndex::events() 삭제, keys 표 삭제(c31), bookmarks 표 삭제(c23), locked 재계산(nvr.db 잠금 의도, H4/S5).

## 검증
- `build\check\bin\Release\nvrstore_test.exe --gtest_filter="RecIndex*:EventIndex*"` → 16건 통과(재구축 · quick_check 실패 · 옛 판 이전 · 고아/없는 파일/open/deleting reconcile · 이전 판 사본 DB 덮어쓰기 0 · 배치 삭제 6,234행 포함).
- 부하: `$TEMP\loadbuild` 에 `-DNVR_LOAD_TESTS=ON -DNVR_BUILD_CLIENT=OFF` 로 따로 구성, `--target nvrstore_load_test` 빌드 → `nvrstore_load_test.exe` 통과. 결과 "파일 삭제 최대 55.7 ms(트랜잭션 3개) · 녹화 커밋 p99 3.5 ms(1226건) · 타임라인 최대 3.5 ms"(1,000만 행). 고치기 전에는 삭제 400 ms · 커밋 p99 373 ms 였다(DECISIONS 6 · 6-1).
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, "100% tests passed, 0 tests failed out of 653".
  - 첫 실행(체크포인트 고치기 전)에서는 ClockMonitor.OffsetOverOneSecond… · Ingest.ReconnectsAfterPublisherRestart… · onvif_sim_tests 가 실패했다. 앞의 둘은 혼자 다시 돌리면 통과(부하 흔들림), onvif_sim_tests 는 고정 포트 파이썬 시뮬레이터가 "60초 안에 준비되지 않았다"(같은 PC 에서 도는 다른 작업과 겹친 것으로 보임). 셋 다 이 카드가 고친 경로와 무관하고, 두 번째 전체 실행에서는 모두 통과했다.
- Linux GCC 13 빌드는 이 PC 에서 돌리지 못했다(int64_t/long long 을 섞은 std::min/max · 중첩 구조체 `= {}` 기본 인자는 쓰지 않았다).
