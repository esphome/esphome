#ifdef USE_ZEPHYR
#ifdef CONFIG_SETTINGS

#include <zephyr/kernel.h>
#include "preferences.h"
#include "esphome/core/log.h"
#include <zephyr/settings/settings.h>
#include <sys/types.h>
#include <cinttypes>
#include <cstring>

namespace esphome::zephyr {

ESPHOME_LOG_TAG(TAG, "preferences");

bool ZephyrPreferenceBackend::save(const uint8_t *data, size_t len) {
  this->data.resize(len);
  std::memcpy(this->data.data(), data, len);
  ESP_LOGVV(TAG, "save key: %" PRIu32 ", len: %zu", this->type_, len);
  return true;
}

int ZephyrPreferenceBackend::export_to(int (*cb)(const char *name, const void *value, size_t val_len)) {
  char name[KEY_BUFFER_SIZE];
  this->format_key(name, sizeof(name));
  int err = cb(name, this->data.data(), this->data.size());
  if (err) {
    ESP_LOGE(TAG, "Cannot save setting %s, err %d", name, err);
  } else {
    ESP_LOGV(TAG, "save in flash, name %s, len %zu", name, this->data.size());
  }
  return err;
}

// Like the global export: empty data (nothing stored, or an empty save) deletes the setting
bool ZephyrPreferenceBackend::sync() { return this->export_to(settings_save_one) == 0; }

bool ZephyrPreferenceHandle::save(const uint8_t *data, size_t len) {
  return this->is_valid() && this->backend_->save(data, len);
}
bool ZephyrPreferenceHandle::load(uint8_t *data, size_t len) {
  return this->is_valid() && this->backend_->load(data, len);
}
bool ZephyrPreferenceHandle::sync() { return this->is_valid() && this->backend_->sync(); }

bool ZephyrPreferenceBackend::load(uint8_t *data, size_t len) {
  if (len != this->data.size()) {
    char key_buf[KEY_BUFFER_SIZE];
    this->format_key(key_buf, sizeof(key_buf));
    if (this->data.empty()) {
      ESP_LOGV(TAG, "setting key %s not found", key_buf);
    } else {
      ESP_LOGE(TAG, "size of setting key %s changed, from: %zu, to: %zu", key_buf, this->data.size(), len);
    }
    return false;
  }
  std::memcpy(data, this->data.data(), len);
  ESP_LOGVV(TAG, "load key: %" PRIu32 ", len: %zu", this->type_, len);
  return true;
}

void ZephyrPreferences::open() {
  int err = settings_subsys_init();
  if (err) {
    ESP_LOGE(TAG, "Failed to initialize settings subsystem, err: %d", err);
    return;
  }

  static struct settings_handler settings_cb = {
      .name = ESPHOME_SETTINGS_KEY,
      .h_set = load_setting,
      .h_export = export_settings,
  };

  err = settings_register(&settings_cb);
  if (err) {
    ESP_LOGE(TAG, "setting_register failed, err, %d", err);
    return;
  }

  err = settings_load_subtree(ESPHOME_SETTINGS_KEY);
  if (err) {
    ESP_LOGE(TAG, "Cannot load settings, err: %d", err);
    return;
  }
  ESP_LOGD(TAG, "Loaded %zu settings.", this->backends_.size());
}

ZephyrPreferenceBackend *ZephyrPreferences::find_backend_(uint32_t type) {
  for (auto *backend : this->backends_) {
    if (backend->get_type() == type) {
      return backend;
    }
  }
  return nullptr;
}

ESPPreferenceObject ZephyrPreferences::make_preference(size_t length, uint32_t type) {
  if (auto *backend = this->find_backend_(type)) {
    return ESPPreferenceObject(ZephyrPreferenceHandle(backend));
  }
  auto *pref = new ZephyrPreferenceBackend(type);  // NOLINT(cppcoreguidelines-owning-memory)
  char key_buf[KEY_BUFFER_SIZE];
  pref->format_key(key_buf, sizeof(key_buf));
  ESP_LOGD(TAG, "Add new setting %s.", key_buf);
  this->backends_.push_back(pref);
  return ESPPreferenceObject(ZephyrPreferenceHandle(pref));
}

bool ZephyrPreferences::load_from_key(uint32_t type, uint8_t *data, size_t len) {
  // Stored settings are preloaded into backends_ at boot by settings_load_subtree(),
  // so a key with no registered backend has no stored data.
  auto *backend = this->find_backend_(type);
  return backend != nullptr && backend->load(data, len);
}

bool ZephyrPreferences::sync() {
  ESP_LOGV(TAG, "Save settings");
  int err = settings_save();
  if (err) {
    ESP_LOGE(TAG, "Cannot save settings, err: %d", err);
    return false;
  }
  return true;
}

bool ZephyrPreferences::reset() {
  ESP_LOGD(TAG, "Reset settings");
  for (auto *backend : this->backends_) {
    // save empty delete data
    backend->data.clear();
  }
  this->sync();
  return true;
}

int ZephyrPreferences::load_setting(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
  auto type = parse_hex<uint32_t>(name);
  if (!type.has_value()) {
    std::string full_name(ESPHOME_SETTINGS_KEY);
    full_name += '/';
    full_name += name;
    // Delete unusable keys. Otherwise it will stay in flash forever.
    settings_delete(full_name.c_str());
    return 1;
  }
  // Bluetooth and Zigbee call settings_load(), which loads these keys again. A second backend would write this
  // old value over newer ones on every sync.
  if (get_preferences()->find_backend_(*type) != nullptr)
    return 0;
  std::vector<uint8_t> data(len);
  ssize_t read_len = read_cb(cb_arg, data.data(), len);
  if (read_len != static_cast<ssize_t>(len)) {
    ESP_LOGE(TAG, "Cannot read setting %s, got %d of %zu", name, static_cast<int>(read_len), len);
    return 0;
  }

  ESP_LOGD(TAG, "load setting, name: %s(%" PRIu32 "), len %zu", name, *type, len);
  auto *pref = new ZephyrPreferenceBackend(*type, std::move(data));  // NOLINT(cppcoreguidelines-owning-memory)
  get_preferences()->backends_.push_back(pref);
  return 0;
}

int ZephyrPreferences::export_settings(int (*cb)(const char *name, const void *value, size_t val_len)) {
  int first_err = 0;
  for (auto *backend : get_preferences()->backends_) {
    int err = backend->export_to(cb);
    if (err && first_err == 0)
      first_err = err;
  }
  return first_err;
}

static ZephyrPreferences s_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

ZephyrPreferences *get_preferences() { return &s_preferences; }

void setup_preferences() {
  global_preferences = &s_preferences;
  s_preferences.open();
}

}  // namespace esphome::zephyr

namespace esphome {
ESPPreferences *global_preferences;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace esphome

#endif
#endif
