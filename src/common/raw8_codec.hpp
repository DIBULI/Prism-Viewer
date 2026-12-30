#pragma once
#include "prism/usb/raw8_header.hpp"
#include <string_view>

namespace prism_viewer::common {
// Keep the declared wire format, envelope and dataset codec in agreement.
// Mixed 21312 recordings use a separate JPEG + cropped Rice manifest.
inline constexpr bool isRaw8Format(uint8_t format) {
  return format == prism::capture::kRaw8B8G2 || format == prism::capture::kRaw8Rice;
}
inline constexpr std::string_view kB8G2Codec = "raw8-b8g2-lossless";
inline constexpr std::string_view kRiceCodec = "raw8-rice-lossless";
inline constexpr uint8_t raw8Format(std::string_view name) {
  return name == kB8G2Codec ? prism::capture::kRaw8B8G2 :
         name == kRiceCodec ? prism::capture::kRaw8Rice : 0;
}
}
