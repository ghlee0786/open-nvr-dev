# 결정 기록 — t-20261025-175732-af54 (factory f-20261025-175155-3c17 카드 c1)

## 1. `--lgpl <glob>` 을 무엇에 맞추나
- options: ① 파일 이름에만 ② '/' 구분 상대 경로 전체에만 ③ glob 에 '/' 가 있으면 경로 전체, 없으면 파일 이름(gitignore 와 비슷)
- chosen: ③ — '*' · '?' 만 아는 glob, 대소문자 무시('*' 는 '/' 도 넘는다)
- why: 기본 규칙이 파일 이름 기준이라 `--lgpl Qt6Foo*.dll` 같은 이름 규칙이 자연스럽고, 폴더 단위 지정(`share/x/*.json`)도 필요할 수 있다. pattern: follow-recommended
- effect: apps/nvr-sign/src/main.cpp `isLgpl` 한 곳. 바꾸려면 그 함수의 분기만 고친다.

## 2. 기본 lgpl 규칙에 Linux 의 `lib` 접두 FFmpeg 이름을 넣나
- options: ① 계약 글자 그대로 `avcodec*.so*` 만 ② `libavcodec*.so*` 도 넣음
- chosen: ② — FFmpeg 8 개 이름마다 `<이름>*.dll` · `<이름>*.so*` · `lib<이름>*.so*`
- why: Linux 의 실제 파일 이름은 `libavcodec.so.62` 라 ①이면 Linux 패키지에서 FFmpeg 가 모두 own 이 되어 계약의 뜻(FFmpeg = lgpl)과 어긋난다. Qt 는 계약이 `libQt6*.so*` 로 이미 lib 접두를 적었다. pattern: broad
- effect: `defaultLgplNames()`. c3 가 PRD 검사 범위 표에 적을 때 "Linux 는 lib 접두" 를 함께 적으면 된다.

## 3. 'plugins' 경로 성분 규칙을 어디에 맞추나
- options: ① 폴더 성분만 ② 파일 이름까지 포함
- chosen: ① — 상대 경로의 폴더 성분 하나가 대소문자 무시로 정확히 `plugins` 일 때
- why: Qt 플러그인은 `plugins/<종류>/<파일>` 폴더 배치다. 이름이 plugins 인 파일 자체는 대상이 아니다.
- effect: `isLgpl` 마지막 반복문.

## 4. 서명은 맞는데 항목이 잘못된 매니페스트(위험 경로 · 중복 · 모르는 scope · 모르는 format)
- options: ① 예전처럼 그 항목만 failures 에 넣고 계속 ② 매니페스트 전체를 형식 오류로 보고 signature_ok=false
- chosen: ② — 파일 검사를 하지 않고 failures 에 사유 하나
- why: 계약은 ok = signature_ok && issues.empty() 이고 FileIssue.kind 는 modified · missing · unexpected 뿐이라 ①이면 ok 가 참이 될 수 있다. 이런 매니페스트는 서명 도구가 만들지 않으므로 형식 오류로 거부하는 쪽이 안전하다.
- effect: `verifyInstall` 의 매니페스트 해석 부분. 기존 시험은 이 경우를 다루지 않아 그대로 통과.

## 5. 설치 폴더를 끝까지 훑지 못한 경우
- options: ① failures 에만 남김(ok 가 참이 될 수 있음) ② FileIssue{".", Own, "unexpected"} 로 남김
- chosen: ② — 심은 파일이 없다고 말할 수 없으니 Own 문제로 거부
- why: 계약의 ok 정의를 지키면서 실패 쪽으로 닫는다. pattern: follow-recommended
- effect: `verifyInstall` 끝. 서버(c3)가 issues 를 감사에 적을 때 path "." 가 나올 수 있다.

## 6. format 1 매니페스트 시험을 어떻게 만드나
- options: ① nvr-sign 에 `--format 1` 같은 숨은 옵션 ② 시험이 OpenSSL 로 직접 서명
- chosen: ② — 시험 대상(nvrintegrity_test)만 OpenSSL::Crypto · nlohmann_json 을 링크
- why: 목표에 없는 도구 옵션을 만들지 않는다. 라이브러리(nvrintegrity)는 여전히 kcrypto C API 만 쓴다.
- effect: libs/nvrintegrity/tests/CMakeLists.txt · 시험의 `writeDevSigned`.

## 7. 크기가 다른 파일의 kind 와 해시
- options: ① 크기만 보고 actual 해시 없이 modified ② 해시도 계산해 두 해시를 모두 남김
- chosen: ② — kind "modified", actual_sha256 채움, failures 문구는 예전대로 "크기가 다르다"
- why: 감사 `integrity.third_party_modified`(바뀐 파일 · 해시, PRD R21.8)가 실제 해시를 적을 수 있게.
- effect: 큰 파일도 어차피 해시를 위해 전부 읽던 것과 같은 비용.
