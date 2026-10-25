# 결정 기록 — t-20261025-175732-ee15 (N6 녹음 · 청취 정책 + 카메라 보안 공용 필드)

## 1. live_only 오디오를 녹화기에만 막는 방법
- options: (a) `addSink(IFrameSink*, bool records=false)` 로 녹화기 sink 를 표시 (b) `ingest` 가 `record::Recorder` 를 dynamic_cast 로 알아봄 (c) `IFrameSink`(common/interfaces.h)에 가상 함수 추가
- chosen: (a). server.cpp 의 `sessions.addSink(&recorder)` 한 줄을 `addSink(&recorder, /*records=*/true)` 로 바꿨다.
- why: (b) 는 ingest 가 record 를 알게 되는 역의존, (c) 는 맡은 경로 밖(common) 공용 인터페이스 변경이다. (a) 는 기본값이 있어 다른 호출부(시험 등)를 바꾸지 않는다. pattern: follow-recommended · reuse.
- effect: 녹화기 외의 sink 는 정책 안에서 오디오를 그대로 받는다. 나중에 sink 종류가 늘면 bool 을 열거형으로 바꾸면 된다. 지금의 `Recorder::onFrame` 은 원래 비디오만 받으므로 실제 녹음 저장은 아직 없다(live_and_record 의 녹음 저장은 이 카드 범위 밖).

## 2. audio_basis 검사 수준
- options: (a) ground · doc_ref · reason 세 키가 모두 비지 않은 문자열이면 통과 (b) ground 를 열거값(consent · law · other)으로 제한
- chosen: (a)
- why: PRD 는 ground 를 "당사자 동의 · 개별 법령 · 기타" 로만 적고 문자열 값을 정하지 않았다. 값을 지어내면 클라이언트와 어긋난다. pattern: follow-recommended.
- effect: ground 값 목록이 정해지면 `ingest/audio_policy.cpp` `checkCameraSecurity` 에 한 줄 더하면 된다.

## 3. 감사 대상 범위
- options: (a) 새 카메라도 기본값과 비교해 audio.policy 를 남김 (b) PUT 만
- chosen: (a) — POST 에서 기본값(public · disabled · null)과 다르면 남긴다. Basic 은 켤 때(false→true)만 camera.basic_auth 를 남긴다(목표 문구 그대로, 끌 때는 남기지 않음).
- why: 만들 때 바로 오디오를 켜는 경로가 감사에서 빠지면 R8.10 "바꿀 때마다 감사" 의 구멍이 된다. pattern: broad.
- effect: `cameraSecurityAudits` 한 곳에서 정한다.

## 4. perm_epoch 를 올린 뒤 알릴 사용자
- options: (a) 접속 중인 사용자 전체(`activeUsers()`) (b) 그 카메라에 권한이 있는 사용자만 계산
- chosen: (a)
- why: PRD R8.8 이 "1단계 구현은 접속 중인 사용자 전체를 다시 평가해도 된다" 고 적었고, 그룹 · 지역 쓰기(routes_users.cpp permWrite)도 같은 방식이다. pattern: reuse.
- effect: 사용자가 많아지면 영향 사용자 계산으로 바꾼다.

## 5. 기존 시험의 기대값 조정
- options: (a) 기대값을 그대로 두려고 동작을 바꿈 (b) 목표가 요구한 동작 변경(disabled 카메라는 AUDIO 없음)에 맞춰 기대값 · 픽스처를 고침
- chosen: (b). `tests/api/api_test.cpp` `CameraCrudSealsPasswordAndValidatesRecording` 의 새 카메라 effective_perms 를 `ALL & ~AUDIO` 로, `tests/auth/permissions_test.cpp` 픽스처 카메라 둘을 non_public · live_and_record 로 두어 기존 단언(`perm::ALL`)은 그대로 두었다. 잠긴 카메라 경우는 새 시험 `DisabledAudioPolicyDropsAudioBit` 로 본다.
- why: 목표 4) 가 직접 요구한 결과다. 단언을 약하게 하지 않았다.
- effect: 없음.

## 6. 감사 분류(category)
- options: (a) audit_log.cpp 의 분류표에 audio.policy · camera.basic_auth 를 security 로 넣음 (b) 기본값(config) 그대로
- chosen: (b) — PRD 감사 표가 `audio.policy` 를 config 로 적었고, audit_log.cpp 는 맡은 경로 밖이다. PRD 표에 `camera.basic_auth`(config) 행을 더했다.
- effect: 보안 분류로 옮기려면 auth/audit_log.cpp 의 분류표 한 줄과 PRD 표를 함께 고친다.
