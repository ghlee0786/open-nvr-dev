#include "app/service_host.h"

#include <iostream>

namespace nvr::server::app {

int runServiceCommand(const Config&, const std::string& verb, const std::vector<std::string>&) {
  std::cerr << "nvr-server " << verb << ": unsupported\n";
  return 2;
}

int servicePreflight(const Config&) { return 0; }

void serviceStarted(api::RouteContext&) {}

void serviceTick() {}

void serviceStopping() {}

}  // namespace nvr::server::app
