#pragma once
#ifdef USE_RP2

#include <cstddef>
#include <cstdint>

namespace esphome::rp2 {

class RP2PreferenceBackend final {
 public:
  bool save(const uint8_t *data, size_t len);
  bool load(uint8_t *data, size_t len);
  bool sync();
  bool is_valid() const { return this->offset != INVALID_OFFSET; }

  static constexpr uint16_t INVALID_OFFSET = UINT16_MAX;
  uint32_t type = 0;
  uint16_t offset = INVALID_OFFSET;
  uint16_t old_offset = 0;  // pre-2027.1.0 layout
};

class RP2Preferences;
RP2Preferences *get_preferences();

}  // namespace esphome::rp2

namespace esphome {
using PreferenceBackend = rp2::RP2PreferenceBackend;
}  // namespace esphome

#endif  // USE_RP2
