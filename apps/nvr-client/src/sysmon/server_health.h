#pragma once
// 서버 리소스(계약 6) — GET /api/v1/system/health 응답 → AppBar 배지 값.
#include <nlohmann/json.hpp>

#include "common/resource_types.h"

namespace nvr::client::sysmon {

// scope Server 의 CPU · GPU · RAM · 디스크 · NET 다섯 항목을 늘 돌려준다(없는 값은 percent -1).
// 읽는 키(모두 선택 — 모르는 키는 무시, 숫자가 아닌 값은 없는 것으로 본다):
//   "cpu"      : 숫자(%) 또는 {"percent"}
//   "memory"   : {"percent","used_bytes","total_bytes","free_bytes"|"available_bytes"} (또는 "ram")
//   "volumes"  : [{"path"|"id","percent"|"used_pct","total_bytes","used_bytes"|"free_bytes"|"available_bytes"}]
//                → 가장 찬 볼륨이 디스크 값, items 에 볼륨별
//   "net"      : 숫자(%) 또는 {"percent","rx_bps","tx_bps","bandwidth_bps"} (또는 "network", 비트/초)
//   "gpu"      : 숫자(%) 또는 {"percent"}
ResourceSnapshot fromHealthJson(const nlohmann::json& health);

}  // namespace nvr::client::sysmon
