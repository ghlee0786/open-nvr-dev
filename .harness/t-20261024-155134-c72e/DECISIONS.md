# 결정 기록 — E4 nvr-export CLI

## 1. "설정의 KWK 공급자"를 어디서 얻나
- options: ① 서버 설정 파일(config.json)을 읽는다 — 지금 설정에 KWK 공급자 항목이 없다 ② 플랫폼 기본(Windows dpapi-machine · Linux systemd-creds)으로 고정 ③ keys.db 의 활성 KEK 행 `kwk_provider`(서버가 그 KEK 를 감쌀 때 쓴 공급자)를 읽어 고른다
- chosen: ③. node_id 도 같은 keys.db 의 `meta.node_id` 에서 읽어 `KeyStore::open(data_dir, provider, node_id)` 에 준다(읽기 전용 SQLite 로 먼저 열어 본다).
- why: 서버가 실제로 쓰는 공급자와 항상 같고, 설정 형식(아직 없음)에 묶이지 않는다. keys.db 가 없으면 `KeyStore::open` 이 새 KEK 를 만들어 버리므로 먼저 있는지 확인해야 하는데, 그 확인과 함께 한다.
- effect: `--data-dir` 가 필수다. test-passphrase 공급자는 NVR_INSECURE_DEV 빌드에서 `--test-passphrase-stdin` 이 있을 때만 받는다. 설정에 KWK 공급자 항목이 생기면 `Keys` 생성자에서 그 값을 우선하도록 바꾸면 된다.

## 2. 앵커(`--audit-db`)의 형식
- options: ① 감사 HMAC 체인까지 검증하고 rec.file_close 를 쓴다 ② 감사 DB 의 `audit` 표에서 `action='rec.file_close'` 행의 detail JSON 만 읽는다
- chosen: ②. detail = `{file_id, camera, key_id, last_seq, file_end_tag}`, `file_end_tag` 는 16진 32자. (camera, file_id) 로 파일과 맞추고 같은 파일이 여러 번이면 마지막 행. `rec.recover` 행은 복구 파일 보고(`files[].audit`)에 붙인다.
- why: 체인 검증은 노드 키(audit)와 감사 서비스(U6) 몫이고 이 카드 범위 밖이다. rec.file_close 를 쓰는 쪽(S5 Recorder)이 아직 없어 detail 형식은 PRD 의 필드 이름을 그대로 따랐다.
- effect: S5 가 file_end_tag 를 다른 인코딩(base64 등)으로 쓰면 `AuditRows::load` 의 `hexDecode` 한 줄을 맞춘다. 감사 표 이름이 `audit` 이 아니게 되면 그 SQL 을 고친다.

## 3. B 프레임 감지 방법
- options: ① 슬라이스 종류(B 슬라이스)로 본다 ② 그림 순서 번호(POC)가 디코딩 순서에서 거꾸로 가는지(재정렬) 본다
- chosen: ②, FFmpeg 파서(`av_parser_parse2` · `output_picture_number`, 디코딩 없음)로.
- why: H.265 인코더(hevc_mf · kvazaar gop=0)는 재정렬 없는 P 그림도 B 슬라이스로 내서 ①이면 정상 녹화를 거부한다(실제로 시험에서 확인). pts = dts 리먹스를 깨는 것은 재정렬이다.
- effect: 재정렬이 있으면 종료 코드 1 · 보고 error "B 프레임이 있다 …". 나중에 pts 를 따로 저장하게 되면 거부 대신 pts 를 쓰도록 바꿀 수 있다.

## 4. 보고 JSON 의 `integrity` 모양과 key_missing 처리
- options: (모양) 판정 문자열 하나 / 객체. (key_missing) 그 파일만 빼고 내보냄 / 전체 실패
- chosen: `integrity: {verdict: 가장 나쁜 파일 판정, warnings: [...]}`, `ok` = 종료 코드 0 여부. 옛 최상위 `header_mac_ok` · `auth_failed` · `truncated` 는 `files[]` 의 `verdict` · `issues` · 카운터로 옮겼다. key_missing 이 하나라도 있으면 mp4 를 만들지 않고 1(PRD 표 "실패(1)").
- why: PRD 는 반출 보고 `integrity:{…}` 의 내용을 정하지 않았다. 판정 표가 key_missing 을 "실패"로 적었다.
- effect: E3(ExportRunner)가 이 보고를 읽을 때 `integrity.verdict` · `files[].verdict` 를 쓴다. 필드를 더하는 것은 `reportIntegrity` 한 곳이다.

## 5. 파일 순서의 "파일 시작 시각"
- options: ① 헤더 `created_us` ② 첫 레코드 ts_us
- chosen: ① (그다음 file_id, 파일 안은 seq).
- why: 헤더 값은 인증되고(헤더 태그), 레코드를 읽기 전에 정할 수 있다. 서버 기준 녹화 시각이라 카메라 시계 점프의 영향을 받지 않는다.
- effect: `orderInputs` 의 정렬 키만 바꾸면 된다.

## 6. 되돌려진 앞선 시도(4f35612)를 다시 쓸지 새로 짤지
- options: ① 앞선 시도의 main.cpp · export_test.cpp 를 그대로 다시 적용 ② 처음부터 다시 구현
- chosen: ①
- why: 통합 검사 실패 2건은 `Ingest.AuthFailuresBackOffWithEventThenFixedPasswordReconnects`(211초 걸려 시간 초과) · `onvif_sim_tests` 로 nvr-export 와 무관한 영역이다(통합 작업 트리 `build/check/Testing/Temporary/LastTestsFailed.log`). ctest 는 직렬로 돌고 ExportTest 는 15:39 에 끝났고 Ingest 시험은 15:40 ~ 15:44 에 돌았으므로 export 시험 부하와 겹치지도 않았다. 다른 작업이 함께 도는 PC 의 부하로 흔들린 것으로 본다.
- effect: 그 두 시험은 이 카드 쓰기 범위 밖이라 고치지 않는다. 다시 흔들리면 시험 안정화 작업에서 다룰 일이다.
