# KCMVP 검증 신청 준비 산출물 — kcrypto

PRD R17(KCMVP 검증 준비 · 암호 모듈 기반 저장/스트리밍 모듈화)에 따라 `libs/kcrypto` 를 나중에 KCMVP(암호모듈 검증제도)에
신청할 수 있게 정리한 초안이다. 지금 인증을 받은 모듈이 아니다. 검증 기관(국가정보원 · NCSC)의 최신 세부 요구와
다르거나 이 저장소에서 확인하지 못한 항목은 문서마다 **"확인 필요"** 로 표시했다.

| 문서 | 내용 |
|---|---|
| [security-policy.md](security-policy.md) | 보안정책 초안 — 모듈 경계 · 검증대상 알고리즘 · 동작 모드 · 보안 수준 · 운영 환경 · 동작 상태 |
| [interface-spec.md](interface-spec.md) | 인터페이스 명세 — 함수 · 인자별 데이터 입력 / 데이터 출력 / 제어 입력 / 상태 출력 분류 |
| [roles-services.md](roles-services.md) | 역할 · 서비스 표 |
| [csp.md](csp.md) | 핵심보안매개변수(CSP) · 공개 보안 매개변수 표 — 생성 · 저장 · 사용 · 입출력 · 제로화 |
| [self-tests.md](self-tests.md) | 자가시험 목록 — 시동 · 조건부 · 수동, 실패 시 상태 |
| [design-source-map.md](design-source-map.md) | 설계 – 소스 대응표 |
| [cavp-format.md](cavp-format.md) | 시험 벡터 응답 도구 `kcrypto_cavp` 의 요청 · 응답 형식과 NCSC / NIST 형식과의 차이 |

## 형상

- 모듈: `kcrypto.dll`(Windows) / `libkcrypto.so`(Linux) 하나. 같은 폴더의 `<모듈 파일>.hmac` 이 무결성 기준값이다.
- 형상 식별: `kc_module_info()` → `"kcrypto <버전> <빌드 식별자> approved-only"`. 버전은 `libs/kcrypto/CMakeLists.txt` 의
  `_kc_version`, 빌드 식별자는 CMake 구성 때의 git 커밋 해시 12자리(git 이 없으면 UTC 날짜).
- 소스: `libs/kcrypto/`(알고리즘 · 모듈 · 시험 · 도구), 공개 헤더 `libs/kcrypto/include/kcrypto/kcrypto.h`.

## 빌드 · 시험 · 측정 방법

```
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1        # 구성 · Release 빌드 · ctest 전체
build/check/bin/Release/kcrypto_test.exe                                     # 알고리즘 KAT · C API · 제로화 · 무결성
build/check/bin/Release/kcrypto_state_test.exe                               # 상태기계 · 실패 주입
build/check/bin/Release/kcrypto_cavp.exe <요청 파일> <응답 파일>               # 시험 벡터 응답
build/check/bin/Release/kcrypto_bench.exe [--quick]                          # 처리량 · 세션 수립 · 프레임 지연
cmake -S . -B build/strict -DKC_STRICT_INTEGRITY=ON                          # 검증 제출용(무결성 불일치 = ERROR)
```

## 성능(PRD R1.4 · R17.3)

`kcrypto_bench --quick` 을 다른 작업의 병렬 빌드로 부하가 걸린 개발 PC(i7-7700K, 한 코어)에서 2026-10-24 에 잰 값이다. 같은 PC 의 무부하 측정은
이보다 약 2배 빠르다(이전 작업 기록: LEA-256-GCM 약 500 MB/s, ARIA-256-GCM 약 130 MB/s). 목표 미달은 시험 실패로 보지 않는다.

| 항목 | 측정 | 목표 |
|---|---|---|
| ECDH P-256 키 생성(쌍 일치 시험 포함) | 약 3.1 ms | — (세션마다 1회) |
| ECDH P-256 공유 비밀 | 약 1.7 ms | — (세션마다 1회) |
| KBKDF 32 B | 약 0.004 ms | — |
| LEA-128-GCM 16 KB 프레임 | 약 0.044 ms | < 0.2 ms ✓ |
| LEA-128-GCM 150 KB I-frame | 약 0.53 ms | < 0.2 ms ✗ |
| ARIA-128-GCM 16 KB 프레임 | 약 0.21 ms | < 0.2 ms ✗(경계) |
| ARIA-128-GCM 150 KB I-frame | 약 1.8 ms | < 0.2 ms ✗ |

- PRD R17.3 의 기준 스트림은 1080p 30fps 약 4 Mbps 다 — 평균 프레임 약 16 KB 이고, 여기서는 LEA-128-GCM 이 목표 안이다.
  150 KB I-frame 을 0.2 ms 에 처리하려면 약 750 MB/s 가 필요해 지금의 소프트웨어 구현(테이블 ARIA · SSE2 LEA)으로는 닿지 않는다.
  I-frame 은 보통 GOP(약 1초)마다 1장이라 평균 지연에 주는 영향은 작지만, 목표를 "모든 프레임"으로 읽으면 미달이다 —
  **확인 필요**(목표가 평균인지 최댓값인지).
- 더 빠르게 하려면 LEA 를 AVX2 8블록으로, ARIA 를 SSSE3 바이트 슬라이스로 바꾸는 방법이 있다(이번 범위 밖).
