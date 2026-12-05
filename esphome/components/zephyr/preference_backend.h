#pragma once
#ifdef USE_ZEPHYR
#ifdef CONFIG_SETTINGS

#include <cstddef>
#include <cstdint>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <vector>

namespace esphome::zephyr {

static constexpr const char *ESPHOME_SETTINGS_KEY = "esphome";

// Buffer size for key: "esphome/" (8) + max hex uint32 (8) + null terminator (1) = 17; use 20 for safety margin
static constexpr size_t KEY_BUFFER_SIZE = 20;

class ZephyrPreferenceBackend final {
 public:
  explicit ZephyrPreferenceBackend(uint32_t type) : type_(type) {}
  ZephyrPreferenceBackend(uint32_t type, std::vector<uint8_t> &&data) : data(std::move(data)), type_(type) {}

  bool save(const uint8_t *data, size_t len);
  bool load(uint8_t *data, size_t len);
  bool sync();
  /// Hands the setting to cb (settings_save_one or a settings export callback); logs a failure
  int export_to(int (*cb)(const char *name, const void *value, size_t val_len));

  uint32_t get_type() const { return this->type_; }
  void format_key(char *buf, size_t size) const {
    snprintf(buf, size, "%s/%" PRIx32, ESPHOME_SETTINGS_KEY, this->type_);
  }

  std::vector<uint8_t> data;

 protected:
  uint32_t type_ = 0;
};

// ZephyrPreferences owns each backend (its data is exported on sync), so preference objects hold this handle.
class ZephyrPreferenceHandle final {
 public:
  ZephyrPreferenceHandle() = default;
  explicit ZephyrPreferenceHandle(ZephyrPreferenceBackend *backend) : backend_(backend) {}

  bool save(const uint8_t *data, size_t len) { return this->backend_->save(data, len); }
  bool load(uint8_t *data, size_t len) { return this->backend_->load(data, len); }
  bool sync() { return this->backend_->sync(); }
  bool is_valid() const { return this->backend_ != nullptr; }

 protected:
  ZephyrPreferenceBackend *backend_{nullptr};
};

class ZephyrPreferences;
ZephyrPreferences *get_preferences();

}  // namespace esphome::zephyr

namespace esphome {
using PreferenceBackend = zephyr::ZephyrPreferenceHandle;
}  // namespace esphome

#endif  // CONFIG_SETTINGS
#endif  // USE_ZEPHYR
