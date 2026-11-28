#include "ingest/camera_auth.h"

namespace nvr::server::ingest {

CameraAuthLock& CameraAuthLock::shared() {
  static CameraAuthLock lock;
  return lock;
}

bool CameraAuthLock::tryBegin(const std::string& camera_id) {
  if (camera_id.empty()) return true;
  std::lock_guard lk(mu_);
  auto& e = cams_[camera_id];
  const auto now = Clock::now();
  while (!e.busy.empty() && now - e.busy.front() > std::chrono::milliseconds(kAuthAttemptMaxMs)) e.busy.pop_front();
  if (now < e.until || e.failures + static_cast<int>(e.busy.size()) >= kAuthFailLimit) return false;
  e.busy.push_back(now);
  return true;
}

bool CameraAuthLock::countLocked(Entry& e, int64_t lock_ms) {
  if (++e.failures < kAuthFailLimit) return false;
  e.failures = 0;
  e.until = Clock::now() + std::chrono::milliseconds(lock_ms);
  return true;
}

bool CameraAuthLock::finish(const std::string& camera_id, bool rejected, int64_t lock_ms) {
  if (camera_id.empty()) return false;
  std::lock_guard lk(mu_);
  auto& e = cams_[camera_id];
  if (!e.busy.empty()) e.busy.pop_front();
  return rejected && countLocked(e, lock_ms);
}

bool CameraAuthLock::rejected(const std::string& camera_id, int64_t lock_ms) {
  if (camera_id.empty()) return false;
  std::lock_guard lk(mu_);
  return countLocked(cams_[camera_id], lock_ms);
}

void CameraAuthLock::reset(const std::string& camera_id) {
  std::lock_guard lk(mu_);
  cams_.erase(camera_id);
}

int64_t CameraAuthLock::remainingMs(const std::string& camera_id) {
  if (camera_id.empty()) return 0;
  std::lock_guard lk(mu_);
  auto it = cams_.find(camera_id);
  if (it == cams_.end()) return 0;
  const auto left = std::chrono::ceil<std::chrono::milliseconds>(it->second.until - Clock::now());
  return left.count() > 0 ? left.count() : 0;
}

}  // namespace nvr::server::ingest
