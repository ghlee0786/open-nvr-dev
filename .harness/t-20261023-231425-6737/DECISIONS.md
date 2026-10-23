# DECISIONS — c7 (수집 · 녹화)

## 1. cameras.rtsp_cache 한 칸에 녹화 · 라이브 두 채널의 캐시를 어떻게 둘지
- options: (a) 녹화 채널 캐시만 둔다 / (b) `{"record":{…},"live":{…}}` 로 채널 이름별로 둔다
- chosen: (b)
- why: 두 채널은 URL 이 달라 SDP · control URL 이 다르다. (a)면 라이브 채널은 빠른 재연결(OPTIONS 생략 · 선제 Authorization)을 못 한다. 캐시 JSON 은 RtspClient 만 읽으므로 바깥 모양은 ingest 가 정해도 된다.
- effect: `cameras.rtsp_cache` 를 직접 읽는 곳은 `["record"]` · `["live"]` 아래를 봐야 한다. 주소 · 계정이 바뀌면 그 채널의 캐시를 버린다. 바꾸려면 `camera_session_manager.cpp` 의 `saveCache` 와 `configureLocked` 두 곳만 고치면 된다.

## 2. 인덱스의 세그먼트 end_us
- options: (a) BlockWriter 의 SegmentSummary.end_us(마지막 프레임 시각)를 그대로 / (b) IDR 에서 닫으면 그 IDR 시각(= 다음 세그먼트 start_us), 그 밖(stop · 끊김 · 파일 경계 없는 마감)은 마지막 프레임 + 프레임 간격
- chosen: (b)
- why: (a)면 세그먼트 길이가 "목표 − 1프레임"(4초 목표에서 3.967초)이 되어 PRD 의 "실제 길이는 목표 이상"과 시험의 "길이 ≥ 4초"를 지키지 못하고, 이어진 세그먼트 사이에 한 프레임만큼 틈이 생긴다. (b)면 세그먼트가 [start, end) 를 빈틈없이 덮는다.
- effect: 파일 안 SEG_END 레코드의 end_us 는 nvrstore 그대로 마지막 프레임 시각이라, 복구 스캔으로 넣은 세그먼트는 (a) 값이다. stop 으로 닫힌 마지막 세그먼트는 목표보다 짧을 수 있다 — 시험은 마지막을 뺀 세그먼트에 ≥ 4초를 요구한다. `recorder.cpp` 의 `closeSegment` 한 줄(`row.end_us = std::max(...)`)로 되돌릴 수 있다.

## 3. rec_files.path 를 정하는 법(다른 카드의 인터페이스 보강 필요)
- options: (a) createFile 뒤 RecIndex::handle() 로 `UPDATE rec_files SET path=?` / (b) 경로를 비워 두고 쓰는 쪽이 recFilePath 로 계산
- chosen: (a)
- why: 경로에 createFile 이 돌려주는 file_id 가 들어가는데 RecIndex 에는 경로를 고치는 메서드가 없다. (b)면 재생(c8) · 내보내기(c11)가 rec_files.path 를 그대로 쓸 수 없다. SQLite 는 직렬 모드라 한 연결을 여러 스레드가 써도 API 수준에서는 안전하다.
- effect: RecIndex 의 트랜잭션 도중에 이 UPDATE 가 끼면 그 트랜잭션과 함께 커밋된다(그 트랜잭션이 되돌려지면 경로를 잃는다 — 드묾). 같은 이유로 StorageManager 는 `SELECT … FROM volumes` 를 직접 한다. **바꿔야 할 곳(nvrstore, c3 소유)**: `libs/nvrstore/include/nvrstore/recindex.h` 에 `void setFilePath(int64_t id, const std::filesystem::path&)` 와 `std::vector<VolumeRow> volumes()` 를 더하면 `record/recorder.cpp` 의 `setFilePath` 와 `record/storage_manager.cpp` 의 `volumeRows` 를 그 호출로 바꾸고 sqlite3 링크를 뺄 수 있다.

## 4. 복구 스캔에서 무엇을 damaged 로 볼지
- options: (a) 꼬리 잘림도 damaged / (b) 꼬리 잘림은 closed, 가운데 레코드 인증 실패 · DEK 없음 · 헤더 불일치(recoverFile 예외)는 damaged
- chosen: (b)
- why: state=open 파일의 꼬리 잘림은 비정상 종료의 정상 결과이고 복구가 그 부분을 정리한다. 남은 데이터를 믿을 수 없는 경우만 손상이다.
- effect: damaged 파일은 인덱스에 남은 세그먼트만 재생된다. `Recorder::recover` 의 조건 한 줄로 바꾼다.

## 5. camera.online · camera.offline 이벤트를 어느 채널로 낼지
- options: (a) 두 채널 모두 / (b) 녹화 채널(stream 0)만
- chosen: (b)
- why: 라이브 채널은 시청자에 따라 열고 닫으므로 (a)면 시청 때마다 이벤트가 쌓인다. 녹화 채널은 늘 열려 있어 카메라 연결 상태를 나타낸다. 의도한 닫기(녹화 끔 · 중지)는 offline 으로 보지 않는다. auth_failed 는 두 채널 모두 낸다.
- effect: 녹화가 꺼진 카메라는 online/offline 이벤트가 없다. `on_stage`(came_online) · `onClosed`(went_offline)의 `stream == 0` 조건으로 바꾼다.

## 6. Standby(녹화 불허)일 때 Recorder 가 stream 0 을 받는 경우
- options: (a) Recorder 가 따로 녹화 허용 플래그를 갖는다(계약 밖 API) / (b) Recorder 는 받은 stream 0 을 카메라 설정(enabled · mode≠off)대로 녹화하고, 노드 역할에 따른 녹화 여부는 앱이 Recorder::start/stop 으로 정한다
- chosen: (b)
- why: 계약의 Recorder 는 start/stop 뿐이다. setRecordingAllowed(false) 여도 시청자가 acquireLive(cam,0) 로 녹화 채널을 열면 stream 0 프레임이 sink 로 간다(LiveHub 가 써야 하므로 막을 수 없다).
- effect: **c10(앱)에 필요한 것**: 역할이 standby 로 바뀌면 `Recorder::stop()` 과 `setRecordingAllowed(false)`, active 가 되면 `Recorder::start()` 와 `setRecordingAllowed(true)` 를 함께 부른다. stop 상태의 Recorder 는 받은 프레임을 버린다.

## 7. 카메라 설정이 바뀔 때 reconcile 을 누가 부를지
- options: (a) CameraSessionManager 가 Database::subscribe 로 스스로 부른다 / (b) 계약대로 밖(c10 · REST)이 부른다
- chosen: (b)
- why: 계약은 reconcile 을 공개 멤버로만 정한다. ingest 자신의 DB 쓰기(rtsp_cache)도 구독자를 깨우므로 (a)는 연결마다 reconcile 이 돈다.
- effect: c10 이 `db.subscribe` 에서 table=="cameras" 일 때 `reconcile()` 을 부르면 된다. 안전하다 — ingest 의 DB 쓰기는 RtspClient 콜백 밖(io 작업)에서 하고, 클라이언트를 멈추는 일은 잠금 밖에서 한다.

## 8. 녹화 큐가 밀릴 때
- options: (a) 끝없이 쌓는다 / (b) 카메라별 64 MiB 를 넘으면 끊김으로 알리고(세그먼트 · 파일을 닫음) 다음 IDR 까지 버린다
- chosen: (b)
- why: 디스크가 느려져도 수집 io 스레드(녹화 경로)를 막지 않고 메모리도 지킨다. 세그먼트 안에 구멍이 생기지 않는다.
- effect: 버린 구간은 span 의 틈으로 보인다. `recorder.cpp` 의 `kMaxQueueBytes`.

## 9. 파기 감사 기록을 어디에 남길지
- options: (a) auth::AuditLog(nvr.db audit, 체인 HMAC) / (b) 한 줄 JSON 로그(`"audit":"crypto.shred"` · `"rec.delete"`)
- chosen: (b)
- why: 계약의 StorageManager 생성자는 (RecIndex&, KeyRing&, Database&) 뿐이라 AuditLog 의 audit_key 를 받을 수 없다.
- effect: 파일 삭제는 info, DEK 파기는 warn 수준(곧바로 파일에 flush)으로 남는다. AuditLog 에 남기려면 생성자에 `auth::AuditLog*` 를 더하는 계약 변경이 필요하다.

## 10. 연결 · 파일 단위의 세부 정책
- options/chosen:
  - 채널 끊김(onChannelDown)마다 열린 세그먼트와 파일을 닫는다(재연결 뒤 새 파일). 끊긴 동안 state=open 으로 남지 않게.
  - 카메라는 처음 본 순서로 볼륨에 고르게(round-robin) 붙인다.
  - 인증 실패 3회 → 5분 대기 뒤 카운터를 0 으로 돌린다(다시 3회까지 시도).
  - 보존 정리는 잠긴 파일을 ①(보존 기간)에서도 지우지 않는다. 북마크 구간 제외는 이번 범위 밖(목표가 "잠긴 파일 제외"만 요구).
  - 계약 밖 `IngestOptions::backoff_scale`(기본 1.0)로 시험에서 백오프와 5분 대기를 줄인다.
- why: 목표 범위 안에서 가장 단순하고 나중에 바꾸기 쉬운 쪽.
- effect: 각 정책은 `recorder.cpp`(`process` 의 Down · `enqueue` 의 볼륨 선택), `camera_session_manager.cpp`(`onClosed`), `storage_manager.cpp`(`deletable`)의 한두 줄이다.
