---
name: accept-standing-approval
description: 하네스 결과(accept · factory accept)를 main 에 합치는 것은 묻지 않고 진행해도 된다는 사용자의 상시 승인(2026-10-24)
metadata:
  node_type: memory
  type: feedback
  originSessionId: f4eaf4b8-11dc-4749-942f-917cedd43b98
  modified: 2026-10-24T03:46:07.371Z
---

이 NVR 저장소에서 하네스 작업 · factory 결과를 main 에 받아들이는 것(`node harness/cli.js accept <id> --into main`, `factory accept <id>`)은 2026-10-24 사용자가 "모든 Accept는 이제부터 무제한으로 받아들인다" 고 해서 따로 묻지 않는다.

**Why:** 사용자가 승인 대기 때문에 진행이 멈추는 것을 원하지 않는다.
**How to apply:** 작업이 끝나 검사가 통과하면 바로 accept 하고 결과만 보고한다. push(공개 저장소 스냅샷 · 원격) 와 삭제 · 외부 시스템 쓰기는 이 승인에 들어가지 않는다 — 공개 스냅샷 흐름은 [[open-nvr-publish-flow]] 참고.
