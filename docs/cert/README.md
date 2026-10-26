# 인증 형상 문서 — 보안기능 확인서(영상정보 관리 · 저장제품)

국정원 보안기능 시험(국가용 보안요구사항 V3.0, 유형 "영상정보 관리 · 저장제품")을 받기 위한 **형상 관리 규칙과 그 기록**을 둔다.
요구의 근거는 [PRD](../prds/2026-10-23-nvr-요구사항-및-아키텍처.md) 의 R21(인증 형상) · R22(운영 환경 · 공급망) · 부록 A(사전 컨설팅 질의)이고,
이 폴더는 PRD 완료 기준 "1단계 후속 — 보안 보정 · 인증 기반" 10번(문서)을 채운다. 제도 해석 중 원문을 확인하지 못한 것은
PRD 처럼 **[확인 필요]** 로 적고, 시험기관 답(Q6)이 오면 [consulting/](consulting/README.md) 에 기록한 뒤 해당 R 절과 이 문서를 고친다.

| 문서 | 내용 |
|---|---|
| [README.md](README.md) | 이 문서 — 형상 관리 규칙(R21.6) · 개발환경 보안 자체 점검목록 대응 |
| [security-paths.txt](security-paths.txt) | 보안기능 경로 목록 — 이 경로가 바뀌면 S1 후보(R21.6) |
| [evaluation-config.md](evaluation-config.md) | 평가 구성도(R21.4 구성 A · B) · 인터페이스 목록 |
| [requirements-map.md](requirements-map.md) | 54개 항목(관리 · 저장제품) ↔ PRD R 절 대응표 |
| [tta-map.md](tta-map.md) | TTA Verified 인증기준(공공기관용 NVR 보안 · NVR 성능품질 · 상호연동) ↔ PRD R 절 대조 |
| [consulting/](consulting/README.md) | 시험기관 사전 컨설팅 — 부록 A 질의서 · 답 · 반영 기록(Q6) |
| [changes/](changes/README.md) | 제품 버전별 변경 기록 · 분류(S1~S5) |
| [real-camera-smoke-2026-10-26.md](real-camera-smoke-2026-10-26.md) | 실 ONVIF 카메라 현장 시험 결과(`scripts/real-camera-smoke.ps1` — 조사 · 등록 · 라이브 · 녹화 · 재생 · 이벤트 · PTZ · 클라이언트 2×2) |
| `../kcmvp/` | 암호 모듈 `kcrypto` 의 KCMVP 준비 산출물(R17.2) — 이 폴더와 따로 관리한다 |

## 1. 형상 식별

- **신청 단위**: 1건, 유형 "영상정보 관리 · 저장제품"(R21.1). 서버 · 클라이언트 · 재생기 · 도구는 한 제품명 · 한 제품 버전으로 함께 출시한다.
- **제품 버전**: `X.Y.Z` + 빌드 번호 `bNNNN`(CI 가 매기고 되돌리지 않는다). 값은 빌드가 만드는 `nvr_buildinfo.h`
  (`NVR_PRODUCT_VERSION` · `NVR_BUILD_NUMBER` · `NVR_GIT_COMMIT` · `NVR_BUILD_TIME_UTC` · `NVR_BUILD_PRESET`)에서 오고, 모든 exe · dll 의
  VERSIONINFO · `nvr-server --version` · `GET /api/v1/system/version` · `kc_module_info()` 가 같은 값을 낸다(R21.3).
- **형상 항목**: R21.2 표의 "안" 구성요소(`nvr-server.exe` · `kcrypto.dll` · `nvr-client.exe` · `nvr-player.exe` · `nvr-export.exe` ·
  설치 · 업데이트 패키지 · 제3자 런타임)와 그 기본 설정 · 리소스. "밖"(OS · 하드웨어 · 개발 · 시험 도구)은 출시 패키지에 넣지 않는다(R21.5).
- **형상 표**: 출시 빌드가 `configuration.json` · `configuration.md`(R21.3 열)를 만든다 — 사람이 손으로 쓰지 않는다(작업 목록 O3).
  SBOM(SPDX 2.3, R22.4) · 무결성 매니페스트(`manifest.json` · `manifest.sig`, R21.8)도 같은 출시 빌드의 산출물이다.
- **출시 빌드**: `release` 프리셋만 출시물이다. `NVR_INSECURE_DEV=OFF` · `NVR_TEST_HOOKS=OFF` · `NVR_ENABLE_SCALEOUT=OFF` · `KC_STRICT_INTEGRITY=ON` 을
  CMake 가 강제한다(R21.5, `cmake/NvrReleaseGuard.cmake`). 개발 빌드(`dev` · 프리셋 없음)의 산출물은 제출하지 않는다.

## 2. 가지 · 태그

- **출시 태그**: 출시마다 `main` 의 출시 커밋에 주석 태그 `v<X.Y.Z>` 를 붙이고, 태그 메시지에 빌드 번호 `bNNNN` 을 적는다. 태그는 옮기거나 지우지 않는다.
  형상 표의 "소스" 열(커밋 해시 · 태그)이 이 태그다.
- **유지보수 가지**: 확인서를 받은 버전의 수정은 `release/X.Y` 가지에서만 한다. **S1 · S2 변경은 그 가지에 넣지 않고** 다음 신청 버전으로 모은다.
  보안 취약점 수정은 예외(R22.4 반영 기한)이며, 이때 시험기관에 통보한다(R21.6 · 기본지침 제36조).
- 변경은 리뷰를 거쳐 병합한다. 병합 전 검사(`scripts/check.ps1`)가 통과해야 한다.

## 3. 변경 분류(R21.6)

출시마다 직전 출시 태그와의 차이를 아래로 분류해 `changes/<제품 버전>.md` 에 남긴다. 어떤 절차를 밟는지는 **시험기관이 판단**하므로
이 표는 내부 기준이고, 최종은 Q6.6(부록 A 질의 23) 답으로 고친다.

| 분류 | 예 | 내부 판단 | 예상 절차 |
|---|---|---|---|
| S1 보안기능 변경 | 인증 · 세션 · 권한 · 감사 · 암호(kcrypto · TLS 설정 기본값 · OpenSSL 버전) · 무결성 · 업데이트 · 관리 IP · 비밀번호 정책 코드 경로, 54개 항목에 대응하는 동작 | 재시험 필요 | 추가시험 또는 기본 재시험 |
| S2 새 인터페이스 · 기능 | 새 REST 경로 · 새 포트 · 새 역할 · 새 구성요소 · 확장형 켜기 | 재시험 필요 | 추가시험 |
| S3 제3자 보안 패치 | FFmpeg · Qt · SQLite 의 CVE 수정(보안기능 코드 경로 밖) | [확인 필요] — 제36조 취약점 조치 의무가 우선 | Q6.6 |
| S4 보안기능 밖 수정 | 녹화 · 재생 버그, UI 문구, 성능 | 재시험 불필요 후보(형상은 바뀐다) | Q6.6 |
| S5 플랫폼 추가 | 같은 SW 버전에 어플라이언스 하드웨어 모델 추가 | 재시험 불필요 | 동일성 확인 |

**절차**

1. 초안 만들기 — 두 출시 태그 사이 diff 에서 [security-paths.txt](security-paths.txt) 에 걸리는 파일을 S1 후보로 표시한다.

   ```
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/classify-changes.ps1 -From v0.1.0 -To v0.2.0 -Version 0.2.0
   ```

   표준 출력은 파일마다 `<S1 후보 | 기타> <상태 A·M·D·R> <경로> <근거>`(탭 구분)이고, `docs/cert/changes/0.2.0.md` 초안이 생긴다.
   이미 있는 기록은 덮지 않는다(`-Force` 로만). 저장된 diff 로 돌리려면 `-DiffFile <git diff 출력>`.
2. 사람이 분류한다 — 초안의 "최종 분류" 칸에 S1~S5 를 적는다. **S1 후보가 아닌 파일도 S1 · S2 일 수 있다**(예: 새 REST 경로가 보안기능 경로 밖
   모듈에 생김, 보안 설정 기본값이 설정 파일에서 바뀜). 경로 목록은 사람의 판단을 돕는 도구이지 판단을 대신하지 않는다.
3. "판정" 칸(가장 무거운 분류 · 예상 절차 · 유지보수 가지 가능 여부 · 통보 여부 · 검토자 · 날짜)을 채워 출시 커밋에 함께 넣는다.

**보안기능 경로 목록 관리**: 보안기능 코드를 담는 파일 · 폴더를 새로 만들거나 옮기는 변경은 같은 커밋에서 `security-paths.txt` 를 고친다.
목록 자체의 변경도 S1 후보로 잡힌다(목록에 자기 자신이 들어 있다). 분류 규칙의 시험은 `tests/cert_classify/`(ctest `cert.classify`).

## 4. 문서 · PRD 와의 관계

- 이 폴더의 문서는 PRD 의 요구를 기록 · 증빙 형태로 옮긴 것이다. 둘이 다르면 PRD 가 계약이고, 이 폴더를 PRD 에 맞춘다.
  시험기관 답 때문에 요구가 바뀌면 PRD(R 절)를 먼저 고치고 이 폴더를 따라 고친다.
- 문서 점검: `tests/cert_classify/` 의 ctest `cert.docs` 가 필수 파일 · 상대 링크(PRD 링크 포함)를 확인한다.

## 5. 개발환경 보안 자체 점검목록 대응

2026.7.1 부터 신청 때 "개발환경 보안 자체 점검목록"(84개 중 1단계 48개)을 낸다(PRD 배경 — 출처는 업계 요약, **원문 [확인 필요]**).
원문 · 양식은 부록 A 질의 25 로 받는다. 받기 전까지 아래 영역별로 이 저장소가 무엇을 증빙으로 내놓을 수 있는지를 적어 두고,
원문이 오면 항목 번호 열을 채워 항목별 표로 바꾼다.

| 영역 | 이 저장소의 대응 · 증빙 | 상태 | 항목 번호 |
|---|---|---|---|
| 형상 관리 | git 이력 · 출시 태그 · `release/X.Y` 가지 · 변경 기록(`changes/`) · 보안기능 경로 목록(이 문서 2 · 3절) | 규칙 있음 | [확인 필요] |
| 빌드 재현성 · 고정 | vcpkg `builtin-baseline` · `overrides`(OpenSSL 버전 고정) · `deps/ffmpeg.lock`(SHA-256 확인, `cmake/NvrFFmpegLock.cmake`) · `CMakePresets.json` | 있음 | [확인 필요] |
| 출시 빌드 분리 | `release` 프리셋 강제 값 · 가드(`cmake/NvrReleaseGuard.cmake`) · 출시 바이너리 금지 심볼 · 문자열 시험(R21.5) | 있음 | [확인 필요] |
| 빌드 정보 · 형상 표 | `nvr_buildinfo.h` · VERSIONINFO(R21.3) · 형상 표 생성(작업 목록 O3) | 일부(O3 남음) | [확인 필요] |
| 제3자 구성요소 · SBOM | SPDX 2.3 SBOM(R22.4, 작업 목록 O9) | 작업 중 | [확인 필요] |
| 취약점 점검 · 조치 | `osv-scanner` 대조 · OpenVEX 판정 · 반영 기한 표(R22.4, 작업 목록 O10) | 작업 중 | [확인 필요] |
| 코드 서명 · 서명 키 보호 | 빌드 서명 키는 개발 PC 에 두지 않음 · 개발 키와 출시 키 분리 · 출시 바이너리는 개발 키 매니페스트 거부(R21.8, 작업 목록 O6) | 작업 중 | [확인 필요] |
| 자동 시험 | `scripts/check.ps1`(구성 · Release 빌드 · 전체 ctest) — 병합 판정 | 있음 | [확인 필요] |
| 보안 시험 · 퍼징 | 입력 상한 경계값 시험 · libFuzzer 코퍼스 재생 ctest · 결과 `docs/cert/fuzz/`(R22.7 · R23, 작업 목록 O16) | 작업 중 | [확인 필요] |
| 암호 모듈 | `kcrypto` 경계 · 자가시험 · KAT · CAVP 도구(`docs/kcmvp/`) | 있음 | [확인 필요] |
| 비밀 정보 | 저장소에 비밀(키 · 비밀번호) 없음 · 로그 마스킹 · 진단 패키지 제외 목록(R22.3, 작업 목록 O14) | 일부 | [확인 필요] |
| 개발 도구 출시물 제외 | `kcrypto_bench` · `kcrypto_cavp` · mediamtx · `tools/*` 를 패키지에 넣지 않음 · 패키지 내용 시험(R21.2 · R21.5) | 규칙 있음 | [확인 필요] |
| 개발 PC · 계정 · 저장소 접근 통제 | 저장소 밖(조직 운영) — 원문을 받은 뒤 조직 절차 문서를 이 표에 연결 | 미정 | [확인 필요] |
