#include "cluster/versions.h"

#ifndef NVR_SW_VERSION
#define NVR_SW_VERSION "0.0.0"
#endif

namespace nvr::server::cluster {

namespace {
// 노드 간 API(하트비트 · 임대 · oplog) 판. 주 번호가 다르면 임대 · 복제에 참여하지 않는다(R7.8).
constexpr const char* kProto = "1.0";
}  // namespace

nlohmann::json versions(db::Database& db) {
  auto r = db.query("SELECT COALESCE(MAX(id), 0) AS v FROM schema_migrations");
  return {{"sw", NVR_SW_VERSION}, {"schema", r.empty() ? 0 : r[0]["v"].get<int64_t>()}, {"proto", kProto}};
}

}  // namespace nvr::server::cluster
