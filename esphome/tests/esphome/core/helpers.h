// Host-test stand-in for ESPHome's esphome/core/helpers.h: only what the vendored
// math headers use.
#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome {

/// CRC-32 (reflected, polynomial 0xEDB88320), continuing from `crc`.
inline uint32_t crc32(uint32_t crc, const uint8_t *data, size_t len) {
  crc = ~crc;
  while (len--) {
    crc ^= *data++;
    for (int bit = 0; bit < 8; bit++)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

}  // namespace esphome
