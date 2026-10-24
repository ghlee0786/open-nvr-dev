#include "common/media_types.h"

#include "common/resource_types.h"

namespace nvr::client {

void registerMetaTypes() {
  qRegisterMetaType<StreamInfo>();
  qRegisterMetaType<EncodedFrame>();
  qRegisterMetaType<ResourceSnapshot>();
}

}  // namespace nvr::client
