# DECISIONS — c10 nvr-server 조립 + 종단 통합 시험

## 1. dual_record 를 카메라별로 녹화 허용할 수 없다(setRecordingAllowed 가 전역 bool)
- options: ① `isActive || (dual_record 카메라가 하나라도 있음)` 으로 전역 허용 ② `isActive` 만 보고 dual_record 는 무시 ③ ingest 에 카메라별 허용을 더한다(c7 소유 경로라 이번 카드에서 못 고침)
- chosen: ① — 카드 문구("setRecordingAllowed(isActive 또는 카메라 dual_record)")를 그대로 따른다.
- why: 지금 `CameraSessionManager` 인터페이스로 문구를 지키는 유일한 방법이다.
- effect: Standby 에서 dual_record 카메라가 하나라도 있으면 dual_record 가 아닌 카메라도 녹화 채널을 연다. 정확히 하려면 `apps/nvr-server/src/ingest` 의 `reconcile`(Target 계산, `camera_session_manager.cpp` 189·409행 근처)이 `recording_allowed_ || camera.recording.dual_record` 로 판정하게 바꾸고, `apps/nvr-server/src/app/server.cpp` 의 `recordingAllowed` 를 `cluster.isActive()` 만 돌려주게 바꾸면 된다.

## 2. audit_key 보관 위치
- options: settings 테이블(복제됨) · cluster_state(노드 로컬 DB) · `<data_dir>/keys/audit.key` 파일
- chosen: `<data_dir>/keys/audit.key` 에 KEK 로 감싼 값(nonce‖ct‖tag, AAD "nvr-audit-key")
- why: 감사 로그는 노드 로컬(PRD R7.2)이라 키를 settings 로 복제하면 Standby 가 쓰기 없이 키를 만들 수 없고, 카드가 data_dir 을 허용한다.
- effect: 노드마다 감사 키가 다르다. 다른 곳으로 옮기려면 `server.cpp` 의 `loadAuditKey` 만 바꾸면 된다.

## 3. bootstrapAdmin · ONVIF 조사는 active 일 때만
- options: 역할과 관계없이 부른다 · active 일 때만(승격하면 그때 부른다)
- chosen: active 일 때만. Standby 는 승격 통지(on_role_change)에서 부른다.
- why: Standby 가 admin 을 따로 만들면 복제되는 A 의 admin 과 username 이 부딪치고, 조사 결과는 복제 테이블(cameras)에 쓰기 때문이다.
- effect: Standby 는 A 에서 복제된 admin 으로만 로그인된다(시험이 이것을 본다).

## 4. 설정에 "bind" 를 더함(계약 밖)
- options: 늘 0.0.0.0 에 연다 · 설정 "bind"(기본 0.0.0.0)
- chosen: "bind" 를 더하고 기본은 0.0.0.0. 시험은 127.0.0.1 로 연다.
- why: 시험에서 모든 주소에 열면 방화벽 창이 뜰 수 있고, 운영에서도 열 주소를 고를 수 있어야 한다. self_url · media_url 을 비우면 bind(0.0.0.0 이면 127.0.0.1)와 포트로 만든다.
- effect: 설정 키 하나. 없애려면 `config.cpp` · `server.cpp` 의 bind 를 0.0.0.0 고정으로 바꾼다.

## 5. 계약 밖으로 c8 이 만든 확장(미디어 티켓 · 스트림 사다리 · media-endpoint)도 조립
- options: 계약 10 에 적힌 것만 조립 · 이미 있는 확장도 잇는다
- chosen: `DbTicketKeys` · `DbLadderSource` 를 MediaServer 에 넘기고 `registerEndpointRoutes` 를 등록한다.
- why: 서버 영역에 이미 있고 조립하지 않으면 쓰이지 않는 코드가 된다. 몇 줄이고 기존 동작(HELLO 토큰 · OPEN_LIVE)을 바꾸지 않는다.
- effect: `GET /api/v1/cameras/:id/media-endpoint` 가 열린다. 빼려면 `server.cpp` 의 해당 세 줄을 지운다.

## 6. 상대 경로 해석 기준
- options: 작업 폴더 기준 · 설정 파일 폴더 기준
- chosen: 설정 파일 폴더 기준(data_dir · volumes · log.dir)
- why: 서비스로 띄우면 작업 폴더가 일정하지 않다.
- effect: 절대 경로는 그대로다. 바꾸려면 `config.cpp` 의 `path` 람다만 고친다.

## 7. Ctrl+C 무시 속성 되돌리기(Windows)
- options: std::signal 만 건다 · SetConsoleCtrlHandler(nullptr, FALSE) 로 무시 속성을 먼저 끈다
- chosen: 끈 뒤 std::signal(SIGINT/SIGTERM)
- why: 새 프로세스 그룹이나 백그라운드로 띄운 프로세스는 Ctrl+C 무시를 물려받아 SIGINT 가 오지 않았다(직접 확인).
- effect: 콘솔의 Ctrl+C 로 언제나 정상 종료한다.
