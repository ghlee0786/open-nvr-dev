# DECISIONS — S7 재생 경로 확인

## 1. recording.integrity 이벤트를 어디에 남기나
- options: ① `RecIndex::events()`(recindex.db 옆 events.db — 생성자 그대로) ② `PlaybackSession` 생성자 · Options 에 `EventIndex*` 를 더하고 media_server.cpp 에서 넘김
- chosen: ①
- why: 카드가 고칠 수 있는 파일은 playback_session.{h,cpp} 뿐이고, media_server.cpp(호출부)는 다른 카드 몫이다. `CameraSessionManager` 도 서버 조립이 EventIndex 를 따로 열 때까지 같은 경로를 쓴다고 적혀 있다.
- effect: 이벤트는 events.db 에 `type=recording.integrity, severity=3, source=playback, data={file_id, reason, offset}` 으로 남는다. 서버 조립이 EventIndex 를 따로 열게 되면 `CameraReader::integrity` 의 `index_.events()` 한 곳만 바꾸면 된다(또는 Options 에 포인터를 더해 media_server.cpp 가 넘긴다).

## 2. 어떤 실패에 이벤트를 내나 · 몇 번 내나
- options: ① 헤더 태그 실패만 ② 헤더 태그 실패 · 헤더 형식 오류(BadHeader) · 레코드 인증 실패 · Downgrade, 파일마다 한 번 ③ 실패마다 매번
- chosen: ② — reason 은 `header_auth_failed` · `bad_header` · `record_auth_failed` · `downgrade`. BadVersion(v1 파일) · KeyMissing(파기된 키) · 파일 없음은 변조가 아니라 경고 로그만.
- why: PRD 재생 규칙이 "인증 실패 · Downgrade 레코드는 건너뛰고 경고 · 이벤트" 라고 한다. 세그먼트 · seek 마다 같은 파일을 다시 열므로 매번 내면 같은 이벤트가 쌓인다 — 세션(카메라 리더) 안에서 파일당 한 번.
- effect: 같은 파일을 다른 재생 세션이 열면 다시 남는다. 줄이려면 리더 밖(서버 범위)에서 중복을 거르는 곳이 필요하다.

## 4. 헤더의 key_id 만 바꾼 파일(KeyMissing)을 무결성 이벤트로 볼지
- options: ① 경고만(파기된 키와 구별하지 않음) ② recindex files.key_id 와 헤더 key_id 가 다르면 이벤트
- chosen: ①
- why: 시험 중 발견 — key_id(오프셋 40)를 바꾸면 태그 검증 전에 키 조회가 실패해 KeyMissing 이 된다. 보존 기간 만료 파기와 구별할 근거는 recindex(재구축 가능한 캐시)뿐이고, 작업 목록은 헤더 태그 실패만 요구한다. key_id 를 다른 살아 있는 DEK 로 바꾸면 태그가 틀려 이벤트가 난다.
- effect: 없는 key_id 로 바꾼 파일은 이벤트 없이 "데이터 키를 찾지 못해 건너뛴다" 경고만 남는다. ②로 바꾸려면 openSegment 의 KeyMissing 처리에서 `file->key_id` 와 비교한다.

## 3. 시험용 합성 녹화(synth)를 새 쓰기 API 로
- options: ① 옛 `BlockWriter(path, info, aead)`(호환 kdf) 그대로 ② `BlockWriter::create(path, info, DataKey)`
- chosen: ② (fsync 정책 None — 시험 속도)
- why: 파일 키 바이트 검색 시험이 파일 형식의 KBKDF(DEK, "nvr-rec-file/2", context)를 시험 쪽에서 다시 계산하려면 표준 kdf 로 쓴 파일이어야 한다(호환 kdf 의 KDK 는 nvrstore 내부). 옛 생성자는 deprecated 이고 녹화기도 새 API 로 옮겨 간다.
- effect: 재생 · Media 시험이 모두 표준 kdf 파일을 읽는다. 호환 kdf 읽기는 nvrstore block_test 가 덮는다.
