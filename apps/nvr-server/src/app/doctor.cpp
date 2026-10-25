#include "app/doctor.h"

#include <iostream>

namespace nvr::server::app {

int runDoctorCommand(const Config&, const std::vector<std::string>&) {
  std::cerr << "nvr-server --doctor: unsupported\n";
  return 2;
}

void registerDoctorRoutes(api::ApiServer&, api::RouteContext&) {}

void doctorStartup(api::RouteContext&) {}

nlohmann::json doctorSnapshot(api::RouteContext&) { return nullptr; }

}  // namespace nvr::server::app
