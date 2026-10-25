# PLAN — N3 카메라 세션 예산(factory f-20261025-175151-03a8 카드 c3)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) N3 와 PRD R20.2 · R3.1 · R3.3 · R12.2(409 session_budget).

## 진행
- [x] rtsp/rtsp_client.cpp: `classifySession` — DESCRIBE · SETUP 의 453 · 503 → `session_limit`, TCP 연결 거부 → `session_limit`. fast_start SETUP 453 은 stale_cache 로 빠지지 않는다.
- [x] live/ladder.h/.cpp: `effectiveMaxSessions`(관리자 → rtsp_cache.observed_max_sessions → 3, capabilities 무시) · `CameraLadder{fixed_sessions, records, peer_sessions}` · `kTransitionReserve` · `pickStep` used 계산 · `DbLadderSource::setPeerSessionCounts`.
- [x] ingest/camera_session_manager: `sessionCounts()` · `setPeerSessionCounts()` · onClosed session_limit 처리(실측 저장 — 값이 바뀔 때만 · 카메라당 1분 1회) · 라이브 단계 거절 → 녹화 채널 팬아웃(`Channel::fanout`, `forwardFanout`) · 녹화 채널 막힘 → 라이브 단계를 닫고 시청자를 팬아웃으로, 1초 뒤 재시도. diagnostics 채널에 `fanout: true`.
- [x] ingest/session_budget.h/.cpp: `checkSessionBudget`. ingest CMake 에 nvrsrv_live 의존 추가.
- [x] api/routes_cameras.cpp: PUT /cameras/:id/recording · PUT /cameras/:id 에서 409 session_budget{max_sessions, needed}.
- [x] onvif: `ProfileInfo::video_source_config_token` · `parseVideoEncoderInstances` · probe 5단계에서 `capabilities.encoder_instances`(참고용). 시험 자료 hikvision/tr2_GetVideoEncoderInstances.xml · dahua/trt_GetGuaranteedNumberOfVideoEncoderInstances.xml.
- [x] PRD: R3.3 session_limit 정의 · 하트비트 camera_sessions 출처 · R20.2 used · 한도 도달 · 설정 검사 줄.
- [x] 시험: tests/live/ladder_test.cpp · tests/ingest/session_budget_test.cpp(가짜 RTSP 카메라 LimitedCamera) · tests/api/api_test.cpp DualRecordBeyondSessionBudgetIs409 · tests/onvif parsers/probe.
- [ ] 빌드 · 시험 결과(아래 '검증')

## 알아 둘 것
- 결정 · 경로 밖에서 바꿔야 할 것은 DECISIONS.md. 특히 1번: tests/media/media_server_test.cpp 의 사다리 시험 두 개가 새 규칙(예비 1 · capabilities 무시)과 맞지 않아 실패한다 — 맡은 경로 밖이라 고치지 못했고, 고칠 내용을 적어 두었다.
- 서브 녹화(secondary_stream)는 dto 에 없어 0 으로 센다(DECISIONS 5).
- 피어 세션 배선(server.cpp · 하트비트)은 H1 몫(DECISIONS 9).

## 검증
(아래에 명령과 결과를 채운다)
