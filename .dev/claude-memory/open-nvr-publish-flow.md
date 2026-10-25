---
name: open-nvr-publish-flow
description: "GitHub(ghlee0786/open-nvr, 비공개)에는 허용 목록 스냅샷만 올리고 개발 문서 · 하네스 기록 · 개발 이력은 올리지 않는다"
metadata:
  node_type: memory
  type: project
  originSessionId: f4eaf4b8-11dc-4749-942f-917cedd43b98
  modified: 2026-10-24T03:46:14.018Z
---

2026-10-24 사용자 결정: GitHub 저장소 `ghlee0786/open-nvr`(비공개로 시작, Apache-2.0)에는 개발 중 요구사항 · 설계 · 리뷰 · 하네스 산출물을 올리지 않는다.

- 개발 저장소 `D:\workspace_cpp\nvr` 는 원격 없이 모든 것을 둔다(하네스가 docs/prds · docs/designs 를 명세로 읽기 때문).
- 공개 저장소 `D:\workspace_cpp\open-nvr-publish` 에 `.dev/publish/publish.ps1` 이 허용 목록(`.dev/publish/publish-paths.txt`)의 파일만 새 스냅샷 커밋으로 만든다(작성자 ghlee0786 noreply). push 는 `node harness/cli.js push origin main --root D:\workspace_cpp\open-nvr-publish`.
- 이 PC 의 ghlee0786 gh 토큰은 공개 저장소의 로컬 credential helper 에서만 쓴다(전역 git 은 lsirikh 그대로).

**Why:** 사용자가 개발 과정에서 요청해 만들어진 산출물이 공개되지 않기를 원했다.
**How to apply:** 공개 대상 파일(README · installer/README · 코드 주석 · CI 설정)에 PRD · R 번호 · 하네스 같은 내부 참조를 쓰지 않는다. 새 공개 경로는 허용 목록에 더한다. CI 결과는 이 스냅샷 push 로 돈다. [[accept-standing-approval]]
