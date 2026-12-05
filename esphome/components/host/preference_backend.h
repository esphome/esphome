#pragma once
#ifdef USE_HOST

#include <cstddef>
#include <cstdint>

namespace esphome::host {

class HostPreferenceBackend final {
 public:
  HostPreferenceBackend() = default;
  explicit HostPreferenceBackend(uint32_t key) : key_(key), valid_(true) {}

  bool save(const uint8_t *data, size_t len) const;
  bool load(uint8_t *data, size_t len) const;
  bool sync() const;
  bool is_valid() const { return this->valid_; }

 protected:
  uint32_t key_{};
  bool valid_{false};
};

class HostPreferences;
HostPreferences *get_preferences();

}  // namespace esphome::host

namespace esphome {
using PreferenceBackend = host::HostPreferenceBackend;
}  // namespace esphome

#endif  // USE_HOST
