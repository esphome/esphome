#include "nvs_table_esp32c3.h"

// Defined by CMake when the table was made from the installed Wi-Fi library
#ifdef USE_ESP32_WIFI_NVS_TABLE

#include <esp_private/wifi_os_adapter.h>

#include <cstddef>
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

// The driver copies 32 bytes per key, so what follows the name in RAM is unrelated. The rest, padding included, is
// zeroed before it is filled.
static bool same_entry(const NvsEntry &a, const NvsEntry &b) {
  static constexpr size_t REST = offsetof(NvsEntry, id);
  return strncmp(a.key, b.key, sizeof(a.key)) == 0 &&
         memcmp(reinterpret_cast<const uint8_t *>(&a) + REST, reinterpret_cast<const uint8_t *>(&b) + REST,
                sizeof(NvsEntry) - REST) == 0;
}

/// Let the driver read its settings table from flash and free its copy in RAM.
static void use_flash_table() {
  const NvsEntry *&table = _esphome_wifi_nvs_cfg_start;
  if (table == NVS_TABLE)
    return;
  // -1: the fragment did not match exactly the pointer
  int entry =
      reinterpret_cast<uintptr_t>(&_esphome_wifi_nvs_cfg_end) - reinterpret_cast<uintptr_t>(&table) == sizeof(void *)
          ? 0
          : -1;
  while (entry >= 0 && entry != std::ssize(NVS_TABLE) && same_entry(table[entry], NVS_TABLE[entry]))
    entry++;
  if (entry != std::ssize(NVS_TABLE)) {
    ESP_LOGW(TAG, "Settings table stays in RAM (entry %d)", entry);
    return;
  }
  const NvsEntry *ram_table = table;
  table = NVS_TABLE;
  g_wifi_osi_funcs._free(const_cast<NvsEntry *>(ram_table));
  ESP_LOGV(TAG, "Settings table is in flash");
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
