# 결정 기록 — c11 nvr-export

## 1. CLI 인자 모양(계약에는 --data-dir 만 이름이 나온다)
- options: ① 위치 인자만 ② `--data-dir` · `--recindex` · `--kek` · `--passphrase` · `--from` · `--to` · `-o` · `--report` + 위치 인자로 입력 .nvb 여러 개
- chosen: ②
- why: 계약이 "--data-dir 이면 recindex.db · keys/kek.bin" 이라고 해 개별 경로 지정도 있는 모양이 자연스럽다. 시각은 계약 공통 규칙대로 UTC 마이크로초 정수로 받는다. 패스프레이즈는 `--passphrase` 가 없으면 PRD R1.5 의 `NVR_KEK_PASSPHRASE` 환경 변수를 쓴다(명령줄은 프로세스 목록에 보이므로).
- effect: `apps/nvr-export/src/main.cpp` 의 `parseArgs` 만 고치면 바뀐다. 서버의 내보내기 REST(R12 `POST /api/v1/exports`)가 이 실행 파일을 부르게 되면 이 인자를 쓴다.

## 2. 범위 [from, to) 의 끝 포함 여부
- options: ① 닫힌 구간 [from, to] ② 반열린 구간 [from, to)
- chosen: ②
- why: 이어 붙인 내보내기(to = 다음 from)에서 프레임이 두 번 들어가지 않는다. recindex 의 이벤트 질의(`EventQuery`)도 반열린 구간이다.
- effect: `readFile` 의 비교 한 줄.

## 3. 보고 JSON 위치와 모양
- options: ① 표준 출력 ② `--report <path>`, 기본 `<out>.report.json`
- chosen: ②
- why: 표준 출력은 사람용 메시지와 섞인다. 결과 파일 옆에 두면 함께 넘겨주기 쉽다.
- effect: 최상위 키 `ok` · `output` · `output_sha256` · `codec` · `width` · `height` · `frames` · `keyframes` · `start_us` · `end_us` · `header_mac_ok` · `auth_failed` · `truncated` · `files[]`(파일별 `path` · `camera_id` · `file_id` · `key_id` · `cipher_suite` · `header_mac_ok` · `records` · `auth_failed` · `truncated` · `truncated_at`). 실패(종료 1)면 `ok=false` · `error` 만 쓴다.

## 4. 레코드 헤더 CRC 가 틀린(BadHeader) 경우
- options: ① 별도 `corrupt` 필드 ② `truncated` 로 보고하고 그 파일 읽기를 멈춤
- chosen: ②
- why: 헤더 CRC 가 틀리면 길이를 믿을 수 없어 그 뒤를 읽지 못한다 — 결과로는 그 지점에서 잘린 것과 같다(nvrstore 복구 스캔 결정 5 와 같은 판단). 계약의 보고 항목(header_mac · 인증 실패 수 · 잘림)에 맞춘다.
- effect: `truncated_at` 에 마지막 정상 레코드의 끝 오프셋을 남긴다. 다시 동기화(magic 탐색)가 필요하면 `readFile` 에서 바꾼다.

## 5. 키를 못 찾거나 코덱이 섞인 경우
- options: ① 그 파일만 건너뛰고 종료 코드 3 ② 실패(종료 1)
- chosen: 키(DEK) 없음 · 패스프레이즈 틀림 · 헤더 못 읽음은 ②, 첫 키프레임과 다른 코덱의 프레임은 버린다.
- why: 키가 없으면 그 파일의 무결성을 전혀 말할 수 없다. 한 mp4 트랙에는 코덱 하나만 담을 수 있다.
- effect: `Keys::dek` · `run` 의 `erase_if`.

## 6. avcodec DLL 이 부르는 swresample DLL 복사
- options: ① `$<TARGET_RUNTIME_DLLS>` 만 복사(PATH 에 ffmpeg/bin 이 있어야 돈다) ② `FFmpeg::swresample` 의 DLL 도 함께 복사
- chosen: ②
- why: `avcodec-62.dll` 이 `swresample-6.dll` 을 불러오는데(dumpbin /dependents 로 확인) 가져온 대상 FFmpeg::avcodec 에 그 의존이 없어 TARGET_RUNTIME_DLLS 에 빠진다. 계약의 뜻(실행 파일 옆에 FFmpeg DLL)을 지키려면 필요하다. 링크는 계약대로 avformat · avcodec · avutil 만 한다.
- effect: `apps/nvr-export/CMakeLists.txt` 의 POST_BUILD 한 줄. cmake/NvrDeps.cmake 의 `nvr_import_ffmpeg` 가 avcodec 에 `INTERFACE_LINK_LIBRARIES FFmpeg::swresample` 를 달면 이 줄은 지워도 된다(그 파일은 이 카드의 소유가 아니다).

## 7. 결과 파일 SHA-256 계산
- options: ① 파일 전체를 메모리로 읽어 `kc_sha256` 한 번 ② 스트리밍 해시
- chosen: ①
- why: 계약이 `kc_sha256` 을 쓰라고 하고 kcrypto C API 에는 스트리밍 해시가 없다. 내보낼 프레임도 이미 메모리에 모으므로 메모리 규모가 같은 차수다.
- effect: 아주 긴 내보내기에서는 메모리가 결과 크기만큼 더 든다. kcrypto 에 증분 SHA-256 API 가 생기면 `fileSha256` 만 바꾼다.
