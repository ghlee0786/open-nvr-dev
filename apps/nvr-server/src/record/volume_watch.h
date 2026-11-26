#pragma once
// 녹화 볼륨 연결 · 분리 감시(V4 storage.volume_attach · storage.volume_detach — TTA 저장매체 탈부착).
// poll() 을 부를 때마다 볼륨 경로가 쓸 수 있는 매체 위에 있는지(폴더가 있고 용량을 읽을 수 있는지)와 용량을 보고, 앞 상태와
// 다르면 감사를 남긴다. 처음 poll 은 붙어 있는 볼륨마다 attach 를 남긴다(시동 때 연결된 매체). 붙어 있는 채 용량이 바뀌면
// 매체를 바꾼 것으로 보고 detach(옛 용량) · attach(새 용량)를 남긴다. 서버 조립이 저장 정리 주기(60초)마다 부른다.
#include <cstdint>
#include <filesystem>
#include <vector>

namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::record {

class VolumeWatch {
 public:
  // audit 이 nullptr 이면 로그만 남긴다.
  VolumeWatch(std::vector<std::filesystem::path> volumes, auth::AuditLog* audit);
  void poll();

 private:
  struct State {
    bool present = false;
    int64_t capacity = 0, free = 0;
  };
  void report(const std::filesystem::path& path, bool attach, const State& s);

  std::vector<std::filesystem::path> volumes_;
  std::vector<State> states_;
  auth::AuditLog* audit_;
};

}  // namespace nvr::server::record
