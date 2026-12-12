#pragma once

#include <array>
#include <cstdint>

namespace esphome::usb_host {

// A set of USB device addresses (1 to 127), one bit per address in four 32-bit words. No IDF calls, so a host
// unit test can cover it.
using USBAddressSet = std::array<uint32_t, 4>;

static constexpr uint8_t USB_MAX_ADDRESSES = 127;  // USB addresses are 1 to 127

/// Add an address; 0 (the default address of a device being set up) and addresses above 127 are ignored.
inline void usb_address_set_add(USBAddressSet &set, uint8_t addr) {
  if (addr != 0 && addr <= USB_MAX_ADDRESSES)
    set[addr / 32] |= 1u << (addr % 32);
}

/// Keep only the addresses that are also in mask.
inline void usb_address_set_keep(USBAddressSet &set, const USBAddressSet &mask) {
  for (size_t word = 0; word < set.size(); word++)
    set[word] &= mask[word];
}

inline bool usb_address_set_empty(const USBAddressSet &set) {
  for (uint32_t bits : set) {
    if (bits != 0)
      return false;
  }
  return true;
}

/// Remove the lowest address from the set and return it, or 0 when the set is empty.
inline uint8_t usb_address_set_pop_lowest(USBAddressSet &set) {
  for (size_t word = 0; word < set.size(); word++) {
    const uint32_t bits = set[word];
    if (bits == 0)
      continue;
    const int bit = __builtin_ctz(bits);
    set[word] = bits & ~(1u << bit);
    return static_cast<uint8_t>(word * 32 + bit);
  }
  return 0;
}

}  // namespace esphome::usb_host
