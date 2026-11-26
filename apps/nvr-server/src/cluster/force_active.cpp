#include "cluster/force_active.h"

#include <algorithm>
#include <exception>

#include <nlohmann/json.hpp>

#include "cluster/cluster_service.h"
#include "db/database.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::cluster {

int forceActive(const std::filesystem::path& nvr_db, const std::string& node_id, const std::string& reason,
                const ForceRequester& who) {
  if (reason.empty()) {
    nvr::log::json({{"level", "error"}, {"event", "cluster.force_active_failed"}, {"error", "--reason 이 필요하다"}});
    return 2;
  }
  try {
    auto db = db::Database::open(nvr_db);
    const std::string node = node_id.empty() ? db->localGet("node.uuid") : node_id;
    int64_t epoch = 0;
    db->transaction([&](db::Database& d) {
      // 이 노드가 본 가장 큰 epoch 위로 올린다 — epoch_history 가 epoch 키보다 앞설 수 있다(복제된 이력).
      const auto hist = d.query("SELECT COALESCE(MAX(epoch), 0) AS e FROM epoch_history");
      epoch = std::max(d.epoch(), hist[0]["e"].get<int64_t>()) + 1;
      d.setEpoch(epoch);
      recordEpoch(d, epoch, node, d.lastSeq(), "force", d.localGet(kVoteHolderKey));
      d.localSet(kForceKey,
                 nlohmann::json{{"epoch", epoch},
                                {"reason", reason},
                                {"requested_us", nvr::nowUs()},
                                {"os_user", who.os_user},
                                {"local_admin", who.local_admin}}
                     .dump());
    });
    nvr::log::json({{"level", "warn"},
                    {"event", "cluster.force_active_requested"},
                    {"node", node},
                    {"epoch", epoch},
                    {"reason", reason},
                    {"os_user", who.os_user},
                    {"msg", "강제 단독 운영 — 서버가 이 epoch 로 임대 없이 Active 가 된다"}});
    return 0;
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "cluster.force_active_failed"}, {"error", e.what()}});
    return 1;
  }
}

}  // namespace nvr::server::cluster
