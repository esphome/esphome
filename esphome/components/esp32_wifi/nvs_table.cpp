#include "nvs_table_esp32c3.h"

// Defined by CMake when the table was made from the installed Wi-Fi library
#ifdef USE_ESP32_WIFI_NVS_TABLE

#include <esp_private/wifi_os_adapter.h>

#include <cstring>
#include <iterator>

#include "esphome/core/log.h"

extern "C" {
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
// Start and end of the driver's table pointer, named by the linker fragment
extern const esphome::esp32_wifi::NvsEntry *_esphome_wifi_nvs_cfg_start;
extern const esphome::esp32_wifi::NvsEntry *_esphome_wifi_nvs_cfg_end;
int __real_wifi_nvs_init();
void __real_wifi_nvs_deinit();
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
}

namespace esphome::esp32_wifi {

ESPHOME_LOG_TAG(TAG, "esp32_wifi");

// What follows a key in RAM is unrelated: the driver copies 32 bytes whatever the length
static bool same_entry(const NvsEntry &a, const NvsEntry &b) {
  return strncmp(a.key, b.key, sizeof(a.key)) == 0 && a.id == b.id && a.type == b.type && a.len == b.len &&
         a.min == b.min && a.max == b.max && a.default_value == b.default_value && a.value == b.value;
}

/// Let the driver read its settings table from flash and free its copy in RAM.
static void use_flash_table() {
  const NvsEntry *&table = _esphome_wifi_nvs_cfg_start;
  if (table == NVS_TABLE)
    return;
  size_t entry = 0;
  // Any other size means that the fragment matched something else
  if (reinterpret_cast<uintptr_t>(&_esphome_wifi_nvs_cfg_end) - reinterpret_cast<uintptr_t>(&table) == sizeof(void *)) {
    while (entry != std::size(NVS_TABLE) && same_entry(table[entry], NVS_TABLE[entry]))
      entry++;
  }
  if (entry != std::size(NVS_TABLE)) {
    ESP_LOGW(TAG, "Wi-Fi settings table stays in RAM, entry %zu differs", entry);
    return;
  }
  const NvsEntry *ram_table = table;
  table = NVS_TABLE;
  g_wifi_osi_funcs._free(const_cast<NvsEntry *>(ram_table));
  ESP_LOGV(TAG, "Wi-Fi settings table is in flash");
}

extern "C" {
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
int __wrap_wifi_nvs_init() {
  int err = __real_wifi_nvs_init();
  if (err == 0)
    use_flash_table();
  return err;
}

void __wrap_wifi_nvs_deinit() {
  // The driver frees the table, and closes its preferences only when there is one: give it something it may free
  if (_esphome_wifi_nvs_cfg_start == NVS_TABLE)
    _esphome_wifi_nvs_cfg_start = static_cast<const NvsEntry *>(g_wifi_osi_funcs._malloc(1));
  __real_wifi_nvs_deinit();
}
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
}

}  // namespace esphome::esp32_wifi

#endif  // USE_ESP32_WIFI_NVS_TABLE
