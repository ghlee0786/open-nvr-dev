#include "nvrcore/types.h"

#include <utility>

namespace nvr {

namespace {
constexpr std::pair<Codec, const char*> kNames[] = {
    {Codec::H264, "h264"},   {Codec::H265, "h265"},   {Codec::MJPEG, "mjpeg"}, {Codec::AAC, "aac"},
    {Codec::G711U, "g711u"}, {Codec::G711A, "g711a"}, {Codec::META, "meta"},
};
}  // namespace

const char* codecName(Codec c) {
  for (const auto& [codec, name] : kNames)
    if (codec == c) return name;
  return "";
}

Codec codecFromName(std::string_view name) {
  for (const auto& [codec, n] : kNames)
    if (name == n) return codec;
  return Codec::Unknown;
}

}  // namespace nvr
