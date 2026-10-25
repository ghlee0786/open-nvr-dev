# 결정 기록 — t-20261025-153029-c0a3 (factory f-20261025-152126-deaa · c01 전체 검사 복구)

## 1. RealServer 실패의 근본 원인(서버 Media 리스너가 평문)을 서버 쪽에서 고칠까
- options: (a) 이 카드에서 `server.cpp` 가 `MediaDeps.tls` 에 공급자를 넘기게 하고 서버 통합 시험의 `MediaClient`(평문) · 클라이언트 평문 재시도를 함께 바꾼다 · (b) 앞 작업(t-20261025-115344-1be4)의 클라이언트 개발 판 평문 재시도를 그대로 두고, 서버 배선은 작업 목록 T4 후속으로 남긴다
- chosen: (b)
- why: RealServer 는 이미 앞 작업의 클라이언트 재시도로 통과한다(이번 기준 검사에서 확인). 서버 배선은 `apps/nvr-server/tests/integration/server_env.cpp` 의 `MediaClient` · e2e · 권한 통합 시험을 모두 TLS 로 바꿔야 하는 T4 범위 일이고, 이 카드("합친 뒤 깨진 것 복구")를 넘는다. pattern: follow-recommended · 범위는 카드 안.
- effect: Media 는 개발 판 서버에서 계속 평문, 서버는 `tls://` 로 알린다. 나중에 `server.cpp` 의 `media::MediaServer media(media::MediaDeps{…})` 에 `tls` 를 넣고, `MediaClient` 를 TLS 로 바꾸고, `apps/nvr-client/src/media/media_connection.cpp` 의 `plainFallback` 과 그 시험을 지우면 된다.
