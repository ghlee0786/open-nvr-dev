#pragma once
// 판 정보(PRD R22.14) — 설치판(installed)과 개발 판(dev)의 이름 · 경로 · 포트 기본값을 이 한 곳에서만 낸다.
// 두 판은 한 PC 에서 동시에 돌아도 서로의 데이터 · 포트 · 서비스 · 레지스트리 · 창 이름을 건드리지 않아야 한다.
// 다른 코드는 제품 폴더 이름 · 포트 숫자를 직접 쓰지 않고 여기서 꺼낸다(tests/edition 의 정적 검사).
// 판은 빌드 옵션 NVR_EDITION(installed | dev)으로 정해지고 실행 중에는 바뀌지 않는다.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace nvr {

enum class EditionKind { Installed, Dev };

// 포트 기본값. --port-base n 이면 REST = n+443 · Media = n+81 · 노드 간 = n+444 · 평문 REST = n+80.
// plain 은 평문 수신을 컴파일한 개발 빌드(NVR_INSECURE_DEV)만 연다 — 설치판은 늘 0(평문 없음).
struct EditionPorts {
  uint16_t rest;
  uint16_t media;
  uint16_t peer;
  uint16_t plain;
};

class Edition {
 public:
  static constexpr std::string_view kDefaultInstance = "default";

  // 이 빌드의 판(NVR_EDITION).
  static const Edition& current();

  // dev_root: 개발 판 데이터를 둘 저장소 루트(<dev_root>/data/dev/<인스턴스>). 비었거나 없는 폴더면
  // (빌드 폴더 밖으로 실행 파일을 옮긴 경우) 사용자 폴더의 OpenNVR-Dev 아래로 대신한다. 설치판은 쓰지 않는다.
  explicit Edition(EditionKind kind);
  Edition(EditionKind kind, std::filesystem::path dev_root);

  EditionKind kind() const { return kind_; }
  bool isDev() const { return kind_ == EditionKind::Dev; }
  std::string productName() const;
  // 서버 서비스(Windows 서비스 · systemd 유닛) 이름. 개발 판은 서비스를 만들지 않으므로 "".
  std::string serviceName() const;
  std::string registryKey() const;
  std::string singleInstanceName(std::string_view instance = kDefaultInstance) const;
  std::string appUserModelId(std::string_view instance = kDefaultInstance) const;
  std::string windowTitleSuffix() const;

  uint16_t portBase() const;
  EditionPorts defaultPorts() const { return portsFromBase(portBase()); }
  // base 가 너무 커 포트가 65535 를 넘는지는 rejectPortBase 로 먼저 본다.
  EditionPorts portsFromBase(uint16_t base) const;

  // 서버 데이터 폴더. 설치판은 instance 를 쓰지 않는다.
  std::filesystem::path defaultDataDir(std::string_view instance = kDefaultInstance) const;
  // 서버 설정 파일. 개발 판은 저장소의 apps/nvr-server/config/nvr-server.dev.json — 저장소 밖이면 ""(설정 파일 없이 기본값).
  std::filesystem::path defaultConfigPath() const;
  // 기본 데이터 폴더의 로그 폴더. logDirFor 는 실제로 쓰는 데이터 폴더 기준 — Linux 설치판만 데이터 폴더 밖(/var/log)이다.
  std::filesystem::path logDir() const { return logDirFor(defaultDataDir()); }
  std::filesystem::path logDirFor(const std::filesystem::path& data_dir) const;
  // 설치판 서버 프로그램 폴더(R22.12 표 — 설치 관리자 · 패키지의 기본 자리). 개발 판은 설치하지 않으므로 "".
  std::filesystem::path serverProgramDir() const;
  // 업데이트 확인(R22.8). 개발 판은 늘 꺼져 있다 — 원본을 부르는 코드가 이 값을 먼저 본다.
  bool updatesEnabled() const { return !isDev(); }

  // 거부 검사 — 이 판에서 쓸 수 없는 값이면 사유(사람이 읽는 한국어), 쓸 수 있으면 nullopt.
  // 설치판은 개발 판 이름 공간(포트 17000~17999 · 개발 판 데이터 경로)을, 개발 판은 설치판 경로 · 포트 · 서비스 이름을 거부한다.
  std::optional<std::string> rejectPort(int port) const;
  std::optional<std::string> rejectPortBase(int base) const;
  std::optional<std::string> rejectDataDir(const std::filesystem::path& dir) const;
  std::optional<std::string> rejectServiceName(std::string_view name) const;
  std::optional<std::string> rejectInstance(std::string_view instance) const;
  // 실행 인자 이름 하나(값 제외). 설치판은 --data-dir · --instance · --port-base(설치 때 정한 --config 만 받는다)를,
  // 개발 판은 --install-service · --uninstall-service 를 거부한다.
  std::optional<std::string> rejectOption(std::string_view option) const;

 private:
  EditionKind kind_;
  std::filesystem::path dev_root_;
};

}  // namespace nvr
