#pragma once
// 제품 이름 한 곳 — 창 제목 · Qt 앱 이름 · 조직 이름 · 로컬 데이터 폴더 이름이 여기서 나온다.
// 설치판과 개발판의 이름 · 경로 분리는 빌드 판 정보가 생기면 그쪽에서 받도록 바꾼다.
namespace nvr::client {

// 사람이 보는 이름(창 제목 · 앱 이름)
inline constexpr char kProductName[] = "Open NVR";
// 경로에 쓰는 이름(조직 이름 · %LOCALAPPDATA%\OpenNVR)
inline constexpr char kProductDirName[] = "OpenNVR";

}  // namespace nvr::client
