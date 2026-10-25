# DECISIONS — t-20261026-024747-5544

## 1. 하네스가 ".harness/ 밖 변경 없음" 을 볼 때 저장소 파일을 고칠지
- options: (a) 변경 없이 끝낸다 / (b) 무언가 고친다
- chosen: (a)
- why: 목표가 "코드는 고치지 말고 바로 끝낸다" 이고 이전 운반 작업들도 같은 선택으로 받아들여졌다 (pattern: follow-recommended, speed)
- effect: 브랜치 내용 그대로 accept 로 넘어간다. 고칠 일이 생기면 별도 작업에서 한다.

## 2. `scripts/check.ps1` 를 이 작업에서 돌릴지
- options: 돌린다 / accept 에 맡긴다
- chosen: accept 에 맡긴다
- why: 검사는 accept 때 main 과 합친 결과로 돌아야 의미가 있다 (pattern: speed). 충돌 해결 뒤에는 돌리려 했으나 권한 승인이 막혀 돌릴 수 없었다
- effect: 검사 결과는 accept 기록에 남는다.

## 3. 하네스가 다시 "아직 아무것도 안 했다" 고 알렸을 때 저장소를 고칠지
- options: (a) 변경 없이 끝낸다 / (b) 저장소 파일을 일부러 바꾼다
- chosen: (a)
- why: 이 목표의 일은 운반뿐이다. 이전 운반 작업(t-20261026-013442-53ce 등)도 같은 알림에 (a) 로 끝내 받아들여졌다 (pattern: follow-recommended)
- effect: 브랜치 내용 그대로 accept 로 간다.

## 4. main 합치기 충돌 — scripts/e2e.ps1 의 E2E 동시 실행 막기 방식(이 브랜치: 기계 전체 단일 잠금 + 빈 포트 / main: 포트 슬롯 + needs_focus 만 데스크톱 잠금)
- options: (a) main 의 포트 슬롯 방식을 쓰고 이 브랜치의 `-LockTimeoutSec` 를 데스크톱 잠금 대기 상한으로 살린다 / (b) 두 잠금을 겹쳐 쓴다 / (c) 이 브랜치 방식으로 되돌린다
- chosen: (a)
- why: 충돌 밖 본문(슬롯 · `$slotVars` · `Enter-NvrDesktopLock`)이 이미 main 방식으로 합쳐졌다. 둘 다 "헤디드 실행끼리 포트 · 포커스를 다투지 않게" 가 목적이고 main 방식이 그 목적을 덮는다. (b) 는 모든 실행을 다시 하나씩 돌게 만들어 슬롯의 뜻이 사라진다 (pattern: follow-recommended, reuse)
- effect: e2e.ps1 은 `scripts/e2e/lock.ps1` · `ports.ps1` 를 더는 dot-source 하지 않는다. 그 파일과 `lock-selftest.ps1` 은 남겨 두었고, `docs/designs/fidelity/README.md` 22–25줄은 아직 옛 방식을 적고 있다 — 별도 작업 거리. 되돌리려면 충돌 때의 HEAD 블록을 쓰면 된다.

## 5. main 합치기 충돌 — 나머지 파일
- options: 한쪽만 / 두 의도를 함께
- chosen: 두 의도를 함께
- why: 서로 다른 내용을 더한 것들이다 (pattern: broad)
- effect:
  - 시나리오 JSON 5개: 이 브랜치의 description(화면 대조에 맞춘 설명) + main 의 `"needs_focus": true`. s4 는 단계가 `S4-09-0.5` 를 누르므로 0.5× 설명. s9 는 단계가 이미 `${sim_camera_port_1}` 를 쓰므로 설명도 그 변수로 하고 이 브랜치의 자세한 설명을 붙였다(s9 에는 main 도 needs_focus 를 넣지 않았다).
  - `.dev/failure-log.md`: 두 쪽 줄을 모두 남기고 시각 순서(main 의 10-25 21:06 ~ 10-26 01:36 줄 → 이 브랜치의 10-26 02:2x 줄)로 놓았다.
  - `scripts/e2e-compare.ps1`: 같은 목적(실행마다 다른 임시 이름)이라 main 의 `$tmpTag` 이름을 썼다. 정리는 이 브랜치의 `finally` 가 하므로 main 끝의 중복 `Remove-Item` 두 줄은 뺐다.
  - `scripts/e2e.ps1` 생성기 · `--fresh` 판단: main 쪽(정규식 · `-LiteralPath` 로 더 엄격)을 썼다.
