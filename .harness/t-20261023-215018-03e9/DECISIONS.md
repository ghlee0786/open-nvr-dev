# 결정 기록 — c2 (nvrcore · nvr-server 골격 · 시험 카메라)

## 1. LoginResponse.user 의 형식(문자열 vs User 객체)
- options: `std::string`(사용자 이름) · `dto::User`(id · username · display_name · roles …)
- chosen: `dto::User`
- why: 클라이언트가 로그인 직후 표시 이름 · id · 역할을 바로 써야 하고, PRD R12 의 `user` 에 형식이 없다. c4 는 c2 뒤에 시작하므로 이 헤더를 보고 맞춘다.
- effect: JSON 은 `"user":{"id","username",…}`. 문자열로 바꾸려면 `libs/nvrcore/include/nvrcore/dto.h` 의 `LoginResponse::user` 형식과 `dto.cpp` 한 줄을 고치면 된다.

## 2. Camera 의 위치 필드 형식
- options: `map_id` 만 문자열("" = NULL) · 다섯 개 모두 `std::optional`
- chosen: 계약 문구 "geo_lat,geo_lng,map_id,map_x,map_y(std::optional)" 그대로 — `geo_lat/geo_lng/map_x/map_y` 는 `std::optional<double>`, `map_id` 는 `std::optional<std::string>`
- why: 계약을 글자 그대로 따른다. 좌표는 0 이 유효한 값이라 NULL 과 구분해야 한다.
- effect: JSON 에서는 비면 `null`. `map_id` 를 문자열로 바꾸려면 dto.h 한 줄만 고치면 된다(dto.cpp 는 형식에 무관).

## 3. 입력 전용 password 필드의 직렬화
- options: to_json 이 늘 뺀다 · 늘 넣는다 · 비어 있지 않을 때만 넣는다
- chosen: Camera · User 모두 비어 있지 않을 때만 `"password"` 를 쓴다. from_json 은 늘 읽는다.
- why: 클라이언트는 같은 to_json 으로 등록 요청을 보내야 하고(비밀번호 포함), 서버는 저장 뒤 비운 구조체로 응답하면 키가 나가지 않는다.
- effect: "출력 때 비움" 은 응답을 만드는 쪽(c4 라우트)이 `password.clear()` 로 지킨다.

## 4. Uuid::generate 의 난수원
- options: kcrypto `kc_random` · `std::random_device` 로 씨앗을 준 `mt19937_64`
- chosen: `std::random_device` 씨앗 + 스레드별 `mt19937_64`(UUID v4)
- why: UUID 는 비밀이 아닌 식별자라 "암호 연산" 이 아니고, nvrcore 가 kcrypto(c1, 병렬 작업)에 의존하지 않아야 c2 가 혼자 빌드 · 시험된다.
- effect: 비밀 값(토큰 · 키 · 논스)은 계속 kc_random 으로 만든다. 바꾸려면 `libs/nvrcore/src/uuid.cpp` 만 고친다.

## 5. 시험 카메라 인코더 선택 방법
- options: `ffmpeg -encoders` 목록만 보고 순서대로 · 목록 + 1프레임 시험 인코딩
- chosen: 목록에 있고 1프레임 시험 인코딩(`-f null`)이 성공하는 첫 인코더(계약 순서 그대로)
- why: 이 PC 의 ffmpeg(LGPL, n8.1) 에는 `hevc_mf` 가 목록에 있지만 "could not find any MFT" 로 열리지 않는다. 목록만 보면 H.265 시험이 모두 실패한다.
- effect: 이 PC 에서는 H.264=libopenh264, H.265=libkvazaar. 결과는 프로세스 안에서 캐시한다(`pickEncoder`).

## 6. 인증을 켠 시험 카메라의 권한 구성
- options: 게시 · 읽기 모두 계정 요구 · 게시는 익명, 읽기만 계정 요구
- chosen: 게시(ffmpeg)는 익명, 읽기는 `user/password` 계정만. `rtspAuthMethods: [basic, digest]`. 준비 대기는 Basic 을 미리 실은 DESCRIBE 로 200 을 보고, 계약대로 401 도 살아 있음으로 본다.
- why: 시험 대상은 수집 쪽 인증이다. ffmpeg URL 에 자격 증명을 넣지 않으면 특수 문자 이스케이프 문제가 없다. Digest 도 켜야 c5 의 Digest(MD5) 경로를 시험할 수 있다.
- effect: mediamtx v1.21 은 자격 증명 문자를 제한한다(`A-Z,0-9,!,$,(,),*,+,.,;,<,=,>,[,],^,_,-,",",@,#,&`). 그 밖의 문자면 TestCamera 가 mediamtx 의 오류 문구를 담아 예외를 던진다. 틀린 자격 증명에는 mediamtx 가 약 2초 쉬고 401 을 준다(시험 시간 제한에 반영할 것).

## 7. test_support.h 의 계약 밖 공개 함수
- options: 계약에 적힌 것만 공개 · 내부에서 어차피 쓰는 도우미를 함께 공개
- chosen: `findNvrDepsFrom`(실패 메시지 시험용) · `mediamtxExe` · `ffmpegExe` · `currentExecutable` · `utf8Path` · `rtspDescribe` · `pickEncoder` · `encoderArgs` · `Process::pid` · Process 이동을 더 공개했다(계약 이름은 그대로).
- why: c11 이 "TestCamera 와 같은 인코더 우선순위" 로 원시 파일을 만들어야 하고, Windows 에서 `path::string()` 이 ANSI 코드 페이지라 한글 경로가 Process 인자에서 깨지는 것을 이 카드에서 실제로 겪었다(`utf8Path`).
- effect: 더하기만 했으므로 계약 사용처는 영향이 없다.

## 8. nvr_server_module 에 SOURCES 가 없을 때
- options: 늘 STATIC · SOURCES 가 없으면 INTERFACE
- chosen: SOURCES 가 없으면 INTERFACE 대상(계약의 "INTERFACE 대상 nvrsrv_common")
- why: 헤더 전용 영역(common)이 같은 함수를 쓰게 한다.
- effect: 다른 영역은 SOURCES 를 주면 STATIC 이다.

## 9. log::json 의 수준
- options: 늘 info · 줄의 "level" 키를 따른다
- chosen: 줄에 `"level"`(trace|debug|info|warn|error|critical) 이 있으면 그 수준, 없으면 info. 키는 그대로 남긴다.
- why: `init(dir, level)` 의 level 이 의미가 있으려면 줄마다 수준이 있어야 한다. 단계 로그(계약 7)는 키를 안 넣으므로 info 로 그대로 나간다.
- effect: 경고 이상은 곧바로 flush 한다.
