# PLAN — t-20261025-175732-ee15 · N6 녹음 · 청취 정책 + 카메라 보안 공용 필드

factory f-20261025-175151-03a8 카드 c1. 명세: `docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` N6, PRD R8.10 · R15(녹음 · 청취 기본 잠금) · R6 · R5.3.

## 목표
1. `dto::Camera` 에 site_type · audio_policy · audio_basis · max_sessions · allow_basic_auth · identity_state. `RecordingSettings.record_audio` 제거(입력 무시). 마이그레이션 `0301_camera_security.sql`, `audio_basis` 를 `kCameraJsonCols` 에.
2. `ingest::retireRecordAudio(db, audit)`(새 `ingest/audio_policy.cpp`) — 시작 때 한 번. `sessions.setAudit(&audit)`.
3. `checkCamera` · POST/PUT `/cameras` 검증(목록 밖 400 · public+오디오 400 `audio_forbidden_public` · non_public 근거 없음 400) · 감사 `audio.policy` · perm_epoch 증가 · `camera.basic_auth` 감사 + 경고 로그. 본문은 `ingest/audio_policy.*`.
4. `PermissionEvaluator::cameraPerms` — disabled 면 AUDIO 제거.
5. `CameraSessionManager` — `want_audio = audio_policy≠disabled`, live_only 면 녹화 채널 오디오를 녹화기에 넘기지 않음.

## 진행
- [x] DTO 필드 · to/from_json · record_audio 제거 (`libs/nvrcore/include/nvrcore/dto.h`, `libs/nvrcore/src/dto.cpp`)
- [x] 마이그레이션 `apps/nvr-server/src/db/migrations/0301_camera_security.sql`
- [x] `db/repos.cpp`: `audio_basis` JSON 열, `allow_basic_auth` 0/1 → bool 읽기(`boolCol`)
- [x] `ingest/audio_policy.h/.cpp`: `checkCameraSecurity` · `cameraSecurityAudits` · `changesPermissions` · `writeCameraSecurityAudits` · `retireRecordAudio`
- [x] `api/routes_cameras.cpp`: `checkCamera` 가 `CameraFieldError{code,message}` 를 돌려줌, `saveCamera` 가 저장 + (오디오 변경 시) 같은 트랜잭션에서 `bumpPermEpoch` → 감사 → `notifyPrincipalChanged(activeUsers())`
- [x] `auth/permissions.cpp`: `audio_policy` 가 live_only · live_and_record 가 아니면 AUDIO 를 deny(실패 시 닫힘)
- [x] `ingest/camera_session_manager.*`: `Target.audio_policy` · `Channel.want_audio/record_audio` · 정책이 바뀌면 reopen(캐시는 유지) · `addSink(sink, records)` · `setAudit`
- [x] `app/server.cpp`: `sessions.setAudit(&audit)` · `ingest::retireRecordAudio(*db, &audit)` · `addSink(&recorder, /*records=*/true)` (+ include 한 줄)
- [x] PRD: 스키마에 `identity_state`, R5.3 JSON 설명, R8.10(AUDIO 제거 · live_only 의미 · record_audio 정리), 감사 표(`audio.policy` 시스템 행위자 · `camera.basic_auth`)
- [x] 시험 작성(아래)
- [ ] 빌드 · 시험 통과 확인 → `scripts/check.ps1`

## 시험
- `libs/nvrcore/tests/dto_test.cpp`: `CameraDefaultsMissingNullAndUnknownKeys`(기본값) · 새 `CameraSecurityFieldsAndRecordAudioDropped`
- `apps/nvr-server/tests/db/migrate_test.cpp`: 새 `CameraSecurityColumnsGetDefaultsOnExistingRows`(0301 전 DB 의 행에 기본값)
- `apps/nvr-server/tests/db/repos_test.cpp`: 새 `CameraSecurityColumnsRoundTrip`
- `apps/nvr-server/tests/auth/permissions_test.cpp`: 새 `DisabledAudioPolicyDropsAudioBit`(픽스처 카메라는 non_public · live_and_record 로 바꿔 기존 단언 유지)
- `apps/nvr-server/tests/api/api_test.cpp`: 새 `AudioPolicyIsLockedForPublicAndNeedsBasis`(public live_only → 400 audio_forbidden_public, 근거 없음 400, 근거 있으면 200 · 감사 · perm_epoch 증가, basic_auth 감사, record_audio 무시). `CameraCrudSealsPasswordAndValidatesRecording` 의 effective_perms 기대값을 `ALL & ~AUDIO` 로.
- `apps/nvr-server/tests/ingest/audio_policy_test.cpp`(새 파일, 가짜 AV RTSP 서버): `DisabledCameraSetsUpVideoOnly`(SETUP 1회) · `LiveOnlyKeepsAudioAwayFromRecorder`(live_only 는 녹화기 오디오 0, live_and_record 는 받음) · `RetireRecordAudioDisablesAndAudits`

## 검증 기록
(아래에 명령과 결과를 적는다)

## 새로 온 사람을 위한 맥락
- 빌드: `scripts/check.ps1`(구성 → Release 빌드 → ctest). 부분 빌드는 `cmake --build build/check --config Release --target <대상>`. 대상: `nvrcore_test` · `nvrsrv_db_test` · `nvrsrv_auth_test` · `nvrsrv_api_test` · `nvrsrv_ingest_test`.
- 다른 카드(c2~c5)가 같은 공용 필드를 쓴다: max_sessions(c3) · allow_basic_auth(c4) · identity_state(c5). 이 카드는 필드 · 열 · 검사만 만든다.
- 클라이언트(`apps/nvr-client`)는 여전히 `recording.record_audio` 를 읽고 보낼 수 있다 — 서버가 무시하므로 깨지지 않는다(클라이언트는 고치지 않음).
- 결정은 `DECISIONS.md`.

## 남은 일
- live_and_record 의 실제 오디오 녹음 저장(`Recorder::onFrame` 은 비디오만 쓴다)은 이 카드 범위 밖.
