#pragma once

#include "esphome/components/xiaomi_miscale/xiaomi_miscale.h"

#include <vector>

namespace esphome::xiaomi_miscale::testing {

// Least significant byte first, as from_scan_result() takes them
inline constexpr uint8_t MAC[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
inline constexpr uint64_t ADDRESS = 0x665544332211ULL;

// Service data 0x181D of the version 1 scale: status, raw weight (low byte first), date and time
inline ble_device_base::ESPBTDevice advert(uint8_t status, uint16_t raw) {
  std::vector<uint8_t> adv = {0x0D, 0x16, 0x1D, 0x18, status, 0x00, 0x00, 0xEA, 0x07, 0x01, 0x01, 0x0C, 0x00, 0x00};
  adv[5] = static_cast<uint8_t>(raw & 0xFF);
  adv[6] = static_cast<uint8_t>(raw >> 8);
  ble_device_base::ESPBTDevice device;
  device.from_scan_result(MAC, -60, 0, adv.data(), static_cast<uint16_t>(adv.size()));
  return device;
}

}  // namespace esphome::xiaomi_miscale::testing
