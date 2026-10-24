// 시험 고정 입력 — cmake/nvr_buildinfo.h.in 과 같은 꼴의 빌드 정보 헤더(scripts/sbom.ps1 · configuration.ps1 이 읽는다).
#ifndef NVR_BUILDINFO_H
#define NVR_BUILDINFO_H

#define NVR_PRODUCT_NAME "NVR"
#define NVR_PRODUCT_VERSION "0.1.0"
#define NVR_BUILD_NUMBER 42  // 표시는 b%04d
#define NVR_GIT_COMMIT "0123456789abcdef0123456789abcdef01234567"
#define NVR_BUILD_TIME_UTC "2026-10-24T00:00:00Z"
#define NVR_BUILD_PRESET "release"
#define NVR_PROTO_VERSION 1

#endif
