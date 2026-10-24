#pragma once
// LocalResourceSampler 의 플랫폼별 측정 — local_sampler_win.cpp(PDH · DXGI) 또는 local_sampler_linux.cpp(/proc · statvfs).
// 어느 쪽을 빌드할지는 CMakeLists.txt 가 고른다.
#include <memory>

#include "common/resource_types.h"

namespace nvr::client::sysmon {

class ResourceProbe {
 public:
  virtual ~ResourceProbe() = default;
  // 다섯 항목(Cpu · Gpu · Ram · Disk · Net). 비율은 직전 sample(처음에는 생성 때 잡은 기준)과의 차이다.
  virtual ResourceSnapshot sample() = 0;
};

// 표본 스레드 안에서 만들고 쓰고 지운다.
std::unique_ptr<ResourceProbe> makeResourceProbe();

// percent -1 · detail "측정 불가"
ResourceMetric unavailableMetric(ResourceKind kind);

}  // namespace nvr::client::sysmon
