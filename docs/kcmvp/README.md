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

- 모듈: `kcrypto.dll`(Windows) / `libkcrypto.so`(Linux) 하나. 같은 폴더의 `<모듈 파일>.hmac` 이 무결성 기준값이다. 시험 훅이 든
  `kcrypto_testhooks.dll` 은 상태기계 시험 전용의 다른 파일이고 출시물에 넣지 않는다(release 프리셋은 만들지 않는다).
- 형상 식별: `kc_module_info()` → `"kcrypto <버전> <빌드 식별자> approved-only <strict 또는 dev>"`. 버전은 `libs/kcrypto/CMakeLists.txt` 의
  `_kc_version`(모듈 자체 버전), 빌드 식별자는 `<제품 이름>-<제품 버전>-b<빌드 번호 4자리>-<커밋 앞 12자>`(예:
  `NVR-0.1.0-b0042-337a8743d5b9`) — 값은 `nvr_buildinfo.h`(`cmake/NvrBuildInfo.cmake`, PRD R21.1)에서 온다. `strict` = 무결성 불일치가 ERROR
  (`Release` 구성은 늘), `dev` = 경고만.
- 소스: `libs/kcrypto/`(알고리즘 · 모듈 · 시험 · 도구), 공개 헤더 `libs/kcrypto/include/kcrypto/kcrypto.h`.

## 빌드 · 시험 · 측정 방법

```
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1        # 구성 · Release 빌드 · ctest 전체
build/check/bin/Release/kcrypto_test.exe                                     # 알고리즘 KAT · C API · 제로화 · 무결성
build/check/bin/Release/kcrypto_state_test.exe                               # 상태기계 · 실패 주입(kcrypto_testhooks.dll)
build/check/bin/Release/kcrypto_cavp.exe <요청 파일> <응답 파일>               # 시험 벡터 응답
build/check/bin/Release/kcrypto_bench.exe [--quick] [--check]                # 처리량 · 프레임 지연 · 키 설정(--check: R1.4 합격선 판정)
cmake -S . -B build/strict -DKC_STRICT_INTEGRITY=ON                          # Debug 등 Release 밖 구성도 STRICT 로(Release 는 늘 STRICT)
```

## 성능(PRD R1.4)

`kcrypto_bench --quick` 을 개발 PC(i7-7700K 4.2 GHz, GHASH PCLMULQDQ, 한 코어)에서 2026-10-24 에 잰 값이다. kcrypto 시험 62개를
`ctest -j 4` 로 함께 돌리던 부하 상태라 p99 가 크게 흔들린다(같은 실행 안에서 ARIA-256-GCM 200 KB p99 2.6 ~ 5.3 ms). 합격선 판정
(`--check`)은 기준 CPU 에서 다른 일을 하지 않을 때만 한다 — ctest 의 `kcrypto_bench_quick` 은 출력만 남긴다.

| 항목 | 측정(부하 중) | R1.4 합격선 |
|---|---|---|
| ARIA-256-GCM 처리량 | 103 ~ 115 MB/s(약 9 ~ 10 µs/KB) | 100 MB/s ✓ |
| LEA-256-GCM 처리량 | 약 425 MB/s(약 2.4 µs/KB) | 200 MB/s ✓ |
| ARIA-256-GCM 16 KB 프레임 p50 | 약 0.11 ms | ≤ 0.2 ms ✓ |
| ARIA-256-GCM 200 KB 프레임 p99 | 2.6 ~ 5.3 ms(p50 약 1.6 ms) | ≤ 2.5 ms — 부하 중 미달, 무부하 재측정 필요 |
| LEA-256-GCM 16 KB 프레임 p50 | 약 0.04 ms | ≤ 0.2 ms ✓ |
| LEA-256-GCM 200 KB 프레임 p99 | 1.6 ~ 2.3 ms(p50 약 0.4 ms) | ≤ 2.5 ms ✓ |
| SHA-256 | 약 165 MB/s | — |
| ECDH P-256 키 생성(쌍 일치 시험 포함) · 공유 비밀 | 약 1.5 ms · 0.8 ms | — |
| KBKDF 32 B | 약 0.003 ms | — |

- 프레임 기준은 1080p 4 Mbps 의 평균 P-frame(16 KB)과 IDR(200 KB)이다. I-frame 도 0.2 ms(약 750 MB/s)로 하려면 SIMD 재작성이
  필요하다(PRD R1.4 "바라는 값", 후속 카드 K4).
