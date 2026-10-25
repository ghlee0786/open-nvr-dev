# PLAN — t-20261026-013442-53ce

## 목표
factory f-20261025-175149-08dd 통합 브랜치를 main 에 합치기 위한 운반 작업이다. 코드는 고치지 않는다. 그 뒤 하네스가 main 과 합치다 충돌이 나서 충돌 해결을 맡았다.

## 진행
- [x] 운반 작업: 코드 변경 없음(이유는 DECISIONS.md 1번)
- [x] main 합치기 충돌 4개 파일 해결

## 충돌 해결(두 쪽 의도 유지)
- `apps/nvr-server/src/app/server.cpp`:
  - include 는 HEAD 의 app/* 네 개에 main 의 `api/sse_hub.h` 를 더했다.
  - 감사 키는 HEAD 방식(`keystore->nodeKey(Audit)`)을 남겼다. main 의 `loadAuditKey` 는 HEAD 에서 없어진 함수다.
  - ClockMonitor 바로 뒤, `api` 보다 먼저 `api::SseHub sse` 를 만든다.
  - RouteContext 에는 `events` · `clock` · `sse` 세 필드를 모두 채운다(`route_context.h` 에 셋 다 있음을 확인).
- `apps/nvr-server/tests/integration/server_env.h`: 주석을 합쳤다. HEAD 쪽 testKeyStoreConfig 에, main 쪽 포트 목록과 `--data-dir` 설명을 더했다.
- `.dev/run-demo.ps1`:
  - 새 설정 주석은 KWK(DPAPI) 설명(HEAD)을 남겼다.
  - else 갈래에서는 옛 `kek_passphrase` 데이터 거부(HEAD)만 남기고 포트 다시 쓰기는 뺐다. main 이 그 뒤에 포트 · onvif 를 실행마다 늘 덮어쓰기 때문이다.
- `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`:
  - 설정 예시는 HEAD 줄에 main 의 `onvif` 키를 더했다.
  - 그다음 main 의 `onvif.discovery` 줄을 넣고, HEAD 의 key_store · 실행 인자 · 조립 줄을 그대로 두었다.

## 검증
- Grep `^(<<<<<<<|=======$|>>>>>>>)` 로 위 파일들에 충돌 표시가 남지 않았음을 확인했다.
- 빌드 · `scripts/check.ps1` 은 이번 세션에서 돌리지 않았다. 하네스가 합친 뒤 다시 돌린다.

## 남은 일
- 하네스가 합치기를 마치고 `scripts/check.ps1` 실행.
