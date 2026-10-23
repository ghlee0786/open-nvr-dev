# 결정 기록 — c3 nvrstore

## 1. recindex.db "1초마다 묶음 커밋"을 어떻게 할까
- options: ① 쓰기마다 트랜잭션 + WAL `synchronous=NORMAL` ② 열린 트랜잭션을 1초마다 커밋하는 타이머 스레드
- chosen: ①
- why: 목표가 "묶음 커밋은 내부 구현으로 해도 되지만 addSegment 가 돌아온 뒤 조회되어야 한다"이다. ②는 `handle()` 로 같은 연결을 쓰는 다른 카드가 `BEGIN` 을 부르면 깨지고 스레드가 더 든다. WAL+NORMAL 은 커밋마다 fsync 하지 않고 체크포인트 때 모아 동기화하므로 비용은 묶음 커밋과 비슷하다.
- effect: 전원이 나가면 마지막 커밋 몇 개를 잃을 수 있다(복구 스캔이 다시 넣는다). 바꾸려면 `RecIndex::open` 의 PRAGMA 와 쓰기 메서드만 고치면 된다.

## 2. file_id 가 지운 뒤 다시 쓰이지 않게 하기
- options: ① 스키마 그대로(INTEGER PRIMARY KEY rowid) ② 테이블을 더하거나 AUTOINCREMENT 로 바꾸기 ③ 스키마는 그대로 두고 준 최댓값을 `PRAGMA user_version` 에 남기기
- chosen: ③
- why: file_id 는 AEAD 논스의 앞 8바이트다. ①은 가장 큰 행을 지우면 rowid 가 재사용되어, 같은 카메라·같은 날짜(같은 DEK)에서 (file_id, seq) 논스가 겹칠 수 있다(GCM 에 치명적). ②는 "R2.3 스키마를 그대로" 를 어긴다.
- effect: recindex.db 의 user_version 은 스키마 버전이 아니라 file_id 최고 수위이다. 나중에 마이그레이션 버전이 필요하면 다른 저장 위치로 옮긴다(`RecIndex::createFile`).

## 3. recoverFile(truncate=false) 의 뜻
- options: ① 파일을 전혀 고치지 않는 점검 ② 자르지만 않고 SEG_END 는 덧붙이기
- chosen: ①
- why: 깨진 꼬리를 남긴 채 SEG_END 를 그 뒤에 붙이면 차례 읽기로는 닿지 못한다. 자르지 않을 거면 고치지 않는 쪽이 일관된다.
- effect: truncate=false 면 결과(valid_end · segments · truncated)만 돌려준다. 열린 세그먼트의 length 는 마지막 정상 레코드 끝까지로 센다.

## 4. 복구가 잘못된 키로 불리면
- options: ① 모든 레코드가 AuthFailed 이니 헤더 뒤를 다 잘라 냄 ② header_mac 이 맞지 않으면(또는 암호 파일인데 aead 가 없으면) 예외
- chosen: ②
- why: ①은 키 설정 실수 하나로 녹화 파일 전체를 지운다.
- effect: 헤더가 손상된 파일도 복구하지 않고 runtime_error 를 던진다 — 호출 쪽(Recorder)이 그 파일을 damaged 로 표시하면 된다.

## 5. 복구 스캔 중 가운데의 BadHeader
- options: ① 거기서 멈추고 뒤를 꼬리로 보고 잘라 냄 ② magic 을 찾아 다시 동기화
- chosen: ①
- why: 복구는 비정상 종료 뒤 'open' 파일의 꼬리를 위한 것이고(PRD), 길이를 믿을 근거는 헤더 CRC 뿐이다. 레코드 하나의 인증 실패(AuthFailed)는 길이를 믿고 건너뛴다.
- effect: 가운데 헤더가 깨진 파일은 그 앞까지만 남는다. 필요하면 `recoverFile` 루프에 재동기화를 더한다.

## 6. 이벤트 검색 정렬 · 커서 · 시각대 경계
- options: 오름차순/내림차순, 커서 형식, tod 끝 포함 여부
- chosen: start_us 내림차순(같으면 id 내림차순), 커서 = "<start_us>:<id>", tod 는 [from, to) 이고 from > to 면 자정을 넘는 구간
- why: 이벤트 목록은 최신부터 보는 게 보통이고, (start_us, id) 키셋 커서는 같은 시각 이벤트가 섞여도 빠짐·겹침이 없다.
- effect: REST(c8)가 그대로 넘기면 된다. 잘못된 커서는 std::invalid_argument(→ bad_request).

## 7. calendar 가 돌려주는 날
- options: 녹화·이벤트가 있는 날만 / 그 달의 모든 날
- chosen: 그 달의 모든 날(없으면 {false, 0})
- why: 클라이언트 달력이 날마다 찾기 쉽고, 크기가 고정(28~31)이다.
- effect: 빈 날을 빼고 싶으면 REST 쪽에서 거르면 된다.

## 8. 시험의 TempDir
- options: 시험 안에 임시 폴더 도우미를 새로 씀 / 계약 3 의 `nvr::test::TempDir`(nvr_test_support) 링크
- chosen: nvr_test_support 링크
- why: 계약 공통 항목이 "파일은 TempDir 아래에 만든다"이고, 같은 도우미를 다시 쓰지 않는다. 대상 이름은 CMake 생성 단계에서 풀리므로 apps 가 libs 뒤에 추가돼도 된다.
- effect: nvrstore_test 는 apps/nvr-server/tests/support 에 기댄다.
