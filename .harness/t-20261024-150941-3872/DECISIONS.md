# 결정 기록 — c03 S4(recindex v2 · events.db · FileIdAllocator · 재구축)

## 1. `RecIndex::handle()` 를 바로 지울 수 없다 — 소유 밖 호출부가 남아 있다
- options: ① 지운다(소유 밖 `libs/nvrstore/src/keys_legacy.cpp` · `apps/nvr-server/src/record/recorder.cpp` 가 컴파일되지 않는다) ② 공개로 두되 `[[deprecated]]` 로 막고, 소유한 호출부(storage_manager · playback/routes · 시험 도우미)는 모두 메서드로 옮긴다
- chosen: ②
- why: 이 카드 경로 밖은 고칠 수 없고 빌드가 깨지면 안 된다. 남은 사용처는 옛 어댑터(KeyRing 의 recindex keys 메타 행 비추기, 녹화기의 `UPDATE rec_files SET path`)뿐이다.
- effect: 경고만 난다. **고칠 곳**: `recorder.cpp` 의 `setFilePath` 를 없애고 `FileIdAllocator::next()` 로 id 를 받아 경로와 함께 `createFile(row)`(S5 카드), `keys_legacy.cpp` 의 `mirrorLegacy · unmirrorLegacy` 를 지움(keys 표를 지우는 카드, c31). 둘이 사라지면 `recindex.h` 의 `handle()` 한 줄을 지운다.

## 2. EventIndex 를 어디서 여나(서버 조립 server.cpp 는 소유 밖)
- options: ① server.cpp 에서 연다(소유 밖) ② `RecIndex::events()` 가 recindex.db 옆 `events.db` 를 처음 부를 때 열어 내준다(임시 접근자) ③ RecIndex::open 이 늘 같이 연다
- chosen: ②(카드 지시 그대로). 이벤트 소비자는 `CameraSessionManager(db, EventIndex*, opts)` 로 바꾸고, 옛 `RecIndex*` 생성자는 `index->events()` 로 넘기는 위임 생성자로 남겼다. 재생 라우트는 `registerRoutes(api, RecIndex&, perms)` 모양을 지키고 안에서 `index.events()` 를 쓴다.
- why: server.cpp · route_context 를 건드리지 않고 이벤트를 events.db 로 옮길 수 있다. 처음 부를 때 여는 것은 nvr-export 처럼 recindex.db 만 여는 도구가 events.db 를 만들지 않게 하려는 것이다.
- effect: server.cpp 를 가진 카드(c11)가 `EventIndex::open(<data>/events.db)` 를 열어 `CameraSessionManager` 의 EventIndex 생성자와 `RouteContext::events` 에 넘기면, `RecIndex::events()` · 위임 생성자를 지울 수 있다(같은 파일을 열므로 데이터 이전은 필요 없다).

## 3. 옛 판(v1) recindex.db 를 만났을 때
- options: ① 제자리에서 ALTER 로 v2 로 올린다 ② `recindex.db.bad-<UTC>` 로 옮기고 새로 만든 뒤 `needsRebuild()` 로 재구축을 요청한다
- chosen: ② — 단, 옮기기 전에 옛 `events` 표를 `events.db` 로 복사한다(실패하면 옮기지 않고 open 이 예외).
- why: 카드 지시("버전이 다르면 옆으로 옮기고 다시 만들어도 된다") · PRD R2.3 1단계와 같다. 이벤트만은 .nvb 에서 되살릴 수 없어서 먼저 옮긴다. 옛 v1 .nvb 는 v2 리더가 읽지 않으므로 옮겨서 잃는 녹화 색인은 없다.
- effect: `rebuild(resolver)` 를 부르는 것은 시작 순서를 가진 쪽(S5 의 Recorder 시작 · A1 서버 조립)이다 — `open → ensureVolume(볼륨마다) → needsRebuild() 면 rebuild → reconcile → 녹화 시작`. 그 배선 전까지는 옮긴 뒤 새 DB 가 비어 있고, 녹화기의 기존 `recover()` 만 돈다.

## 4. `createFile` 이 id 를 받는 방법(옛 호출부 호환)
- options: ① 새 시그니처만(id 필수) — recorder.cpp(소유 밖)가 깨진다 ② `createFile(row)` 하나로: `row.id > 0` 이면 그 id, 0 이면 고수위 + 1(옛 호출부용)
- chosen: ②. 고수위는 `PRAGMA user_version` 대신 `meta.file_id_hw` 에 같은 트랜잭션으로 적고, `fileIdHighWater()` = max(meta.file_id_hw, rec_files 최대 id). `row.day` 가 비면 `start_us` 의 UTC 날짜로 채운다(옛 호출부는 day 를 모른다).
- effect: S5 가 녹화기를 `FileIdAllocator` 로 옮기면 id 0 경로는 쓰이지 않는다(지워도 된다). 같은 id 를 두 번 넣으면 PRIMARY KEY 로 예외 — 행을 덮어쓰지 않는다.

## 5. FileIdAllocator 가 recindex 에 고수위를 "늦게" 적는 방법
- options: ① 할당기가 N 개마다 meta 에 적는다 ② 할당기는 메모리만 올리고, `createFile` 이 그 id 로 meta.file_id_hw 를 올린다
- chosen: ②
- why: 파일을 만들고 행을 넣지 못한 채 꺼진 번호는 다음 시작의 볼륨 훑기가 잡는다. 따로 적는 경로가 없어 코드가 가장 적다.
- effect: 할당기 시작 때 고수위 = max(fileIdHighWater, online 볼륨 `rec/**/<16hex>.nvb` 최댓값). 볼륨 목록은 recindex volumes 표에서 읽으므로 `ensureVolume` 뒤에 만든다.

## 6. 체크포인트 정책을 누가 돌리나
- options: ① 공개 `checkpoint()` 를 두고 서버가 타이머로 부른다(배선이 소유 밖) ② RecIndex 안의 작은 스레드가 따로 연 연결로 30초마다 PASSIVE, 5분마다(마지막 쓰기 뒤 1초 넘게 한가할 때) TRUNCATE
- chosen: ② — 그리고 PRD 의 `wal_autocheckpoint=1000` 은 SQLite 자동 체크포인트 대신 **WAL 훅으로 같은 1,000쪽 문턱을 보고 유지 스레드를 깨우는 방식**으로 지킨다. `journal_size_limit=64 MiB` 는 PRAGMA 로.
- why: 부하 시험(1,000만 행)에서 자동 체크포인트는 문턱을 넘긴 커밋 안에서 DB 를 쓰고 fsync 해 파일 삭제가 최대 400 ms, 녹화 커밋 p99 가 373 ms 였다. 커밋 경로 밖으로 옮기자 삭제 최대 55.7 ms(트랜잭션 3개) · 커밋 p99 3.5 ms · 타임라인 3.5 ms.
- effect: 배선 없이 정책이 돈다. 소멸자가 스레드를 깨워 join 한다. PRD 문구("wal_autocheckpoint=1000")와 구현 수단이 다르다 — PRD 변경 필요 후보(R2.5 연결 · 체크포인트: "WAL 1,000쪽마다 커밋 경로 밖에서 PASSIVE" 로).

## 6-1. 쓰기 잠금의 공정성
- std::mutex 는 공정하지 않아 파일 삭제가 트랜잭션 사이에 곧바로 다시 잡으면 녹화 커밋이 삭제가 끝날 때까지 밀렸다(시험에서 커밋 표본이 거의 안 모임). 일반 쓰기는 기다리는 수를 세고, 파일 삭제의 트랜잭션(bulk)은 기다리는 일반 쓰기가 없을 때만 잠금을 잡는다(`RecIndex::WriteLock`).

## 7. 파일 삭제의 spans 고치기
- options: ① 걸친 span 을 통째로 다시 만든다(30일 이어진 span 이면 수십만 행을 읽어 50 ms 를 넘는다) ② 걸친 span 의 앞 · 뒤 조각은 경계 세그먼트 한 행씩만 읽고, 지운 파일의 구간 안 남은 세그먼트만 다시 잇는다
- chosen: ②. 순서는 `deleting` 표시 + spans 고침(트랜잭션 1) → 세그먼트 5,000행씩(트랜잭션마다 쓰기 잠금을 놓는다) → 파일 행 삭제. 도중에 죽어도 spans 는 남은 세그먼트와 맞고 `reconcile` 이 `deleting` 행을 마저 지운다.
- effect: 이어진 span 안의 세그먼트 끝 시각이 단조 증가한다고 본다(녹화기가 쓰는 모양). StorageManager 는 `markDeleting → 파일 삭제 → deleteFile` 순서로 바꿨다(보존 정책 자체는 S5).

## 8. 고아 · 손상 파일을 어떻게 색인하나
- options: 키가 없거나(파기) 헤더 태그가 틀린 고아를 ① 건너뛴다 ② `damaged` 행(세그먼트 없음)으로 넣는다
- chosen: ② — 헤더(인증 전 값)의 카메라 · key_id · key_day · created_us 로 행을 만든다. v2 헤더조차 아니면 행을 만들 수 없어 건너뛰고 `damaged` 로만 센다.
- why: 행이 있어야 보존 삭제가 언젠가 지운다. 행이 없으면 시작마다 다시 훑는다. R2.3 "damaged 파일은 지우지 않는다"와 맞게 파일은 건드리지 않는다.
- effect: `ScanStats` 의 `key_missing` · `damaged` 로 호출자가 로그 · 감사를 남긴다(라이브러리는 로그를 쓰지 않는다).

## 9. 재구축 뒤 세그먼트 끝 시각
- 재구축은 FILE_END 의 세그먼트 표(SEG_END 의 end_us = 마지막 프레임 시각)를 그대로 쓴다. 지금 녹화기는 세그먼트 행의 end_us 를 "다음 IDR 시각"까지 늘려 적으므로, 녹화기가 만든 색인과 재구축한 색인은 세그먼트마다 프레임 간격 하나만큼 다를 수 있다(spans 는 2초 규칙으로 똑같이 이어진다). 시험의 "같은 세그먼트 · span" 은 FILE_END 와 같은 값으로 색인한 경우를 본다. 녹화기 쪽을 맞추는 것은 S5 의 몫이다.

## 10. 시험 · 공용 도우미의 중복
- `libs/nvrstore/src/` 에 두 DB 가 함께 쓸 내부 헤더를 만들 수 없어(소유 밖 경로) `event_index.cpp` 에 작은 `Stmt` 를 따로 두었다. 같은 모양이라 나중에 `src/sqlite_stmt.h` 같은 내부 헤더로 합치면 된다.
- 부하 시험은 `nvr_glob_tests` 가 `*_load_test.cpp` 를 `NVR_LOAD_TESTS` 일 때만 빌드하고 라벨 `load` 를 붙인다. `perf` 라벨은 그 함수(`cmake/NvrGlob.cmake`, 소유 밖)를 고쳐야 붙일 수 있어 붙이지 않았다 — 기본 검사에서는 어차피 빌드되지 않는다.
