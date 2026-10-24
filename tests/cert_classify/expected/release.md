# 변경 기록 — 9.9.9

- 비교 범위: diff 파일 `release.diff`
- 초안 생성: <날짜> `scripts/classify-changes.ps1`(보안기능 경로 목록 [security-paths.txt](../security-paths.txt))
- 분류 기준: [README.md](../README.md) 의 "변경 분류" · [PRD](../../prds/2026-10-23-nvr-요구사항-및-아키텍처.md) R21.6
- 상태: **초안** — "최종 분류" 칸(S1~S5)과 아래 "판정" 을 사람이 채운 뒤 확정한다. S1 후보가 아닌 파일도 S2(새 인터페이스 · 기능)일 수 있다.

| 항목 | 수 |
|---|---|
| 바뀐 파일 | 11 |
| S1 후보(보안기능 경로) | 7 |
| 기타 | 4 |

## S1 후보(보안기능 경로)

| 파일 | 상태 | 근거 | 최종 분류 | 메모 |
|---|---|---|---|---|
| `apps/nvr-server/src/api/core_routes.cpp` | M | 인증 · 세션 · 권한 · 감사(`apps/nvr-server/src/api/**`) | | |
| `apps/nvr-server/src/auth/old_policy.cpp → apps/nvr-server/src/common/policy.cpp` | R | 인증 · 세션 · 권한 · 감사(`apps/nvr-server/src/auth/**`) | | |
| `libs/kcrypto/bench/old_bench.cpp` | D | 암호 모듈 kcrypto(`libs/kcrypto/**`) | | |
| `libs/kcrypto/src/aria.cpp` | M | 암호 모듈 kcrypto(`libs/kcrypto/**`) | | |
| `libs/nvrstore/src/keys.cpp` | M | 키 계층 · 저장 암호(`libs/nvrstore/src/keys*`) | | |
| `libs/nvrtls/src/openssl_provider.cpp` | M | TLS · OpenSSL(`libs/nvrtls/**`) | | |
| `vcpkg.json` | M | TLS · OpenSSL(`vcpkg.json` 의 `openssl` 줄) | | |

## 그 밖의 변경

| 파일 | 상태 | 최종 분류 | 메모 |
|---|---|---|---|
| `apps/nvr-server/src/record/segment_writer.cpp` | A | | |
| `assets/icons/app.png` | M | | |
| `docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md` | M | | |
| `libs/nvrstore/src/recindex.cpp` | M | | |

## 판정

- 이 버전의 분류(가장 무거운 것):
- 예상 절차(추가시험 · 기본 재시험 · 동일성 확인 · 자체 관리 — 시험기관 판단, Q6.6):
- 유지보수 가지(`release/X.Y`)에 넣을 수 있는가(S1 · S2 는 불가, 취약점 수정 예외):
- 시험기관 통보 필요 여부 · 통보일:
- 검토자 · 날짜:
