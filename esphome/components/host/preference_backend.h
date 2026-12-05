#pragma once
#ifdef USE_HOST

#include <cstddef>
#include <cstdint>

namespace esphome::host {

class HostPreferenceBackend final {
 public:
  HostPreferenceBackend() = default;
  explicit HostPreferenceBackend(uint32_t key) : key_(key), valid_(true) {}

  // Inline so a default (unused) preference costs no call, as the old null backend pointer did
  bool save(const uint8_t *data, size_t len) const { return this->valid_ && this->save_(data, len); }
  bool load(uint8_t *data, size_t len) const { return this->valid_ && this->load_(data, len); }
  bool sync() const { return this->valid_ && this->sync_(); }
  bool is_valid() const { return this->valid_; }

 protected:
  bool save_(const uint8_t *data, size_t len) const;
  bool load_(uint8_t *data, size_t len) const;
  bool sync_() const;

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
