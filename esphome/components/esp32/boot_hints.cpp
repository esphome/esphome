#ifdef USE_ESP32

#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <esp_chip_info.h>
#include <esp_ota_ops.h>
#include <esp_bootloader_desc.h>
#include <esp_flash.h>
#if __has_include(<esp_flash_chips/spi_flash_chip_generic.h>)
#include <esp_flash_chips/spi_flash_chip_generic.h>  // ESP-IDF 6
#include <esp_flash_chips/spi_flash_chip_mxic.h>
#else
#include <spi_flash_chip_generic.h>
#include <spi_flash_chip_mxic.h>
#endif
// Vendor flash drivers linked next to the generic one; sdkconfig defines each as 1 or not at all
#define ESPHOME_FLASH_VENDOR_DRIVERS \
  (CONFIG_SPI_FLASH_SUPPORT_ISSI_CHIP + CONFIG_SPI_FLASH_SUPPORT_MXIC_CHIP + CONFIG_SPI_FLASH_SUPPORT_GD_CHIP + \
   CONFIG_SPI_FLASH_SUPPORT_WINBOND_CHIP + CONFIG_SPI_FLASH_SUPPORT_BOYA_CHIP + CONFIG_SPI_FLASH_SUPPORT_TH_CHIP + \
   CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP)

namespace esphome::esp32 {

// Same tag as Application so the boot lines read as before
ESPHOME_LOG_TAG(TAG, "app");

void log_boot_hints() {
  esp_chip_info_t chip_info;
  esp_chip_info(&chip_info);
  ESP_LOGI(TAG, "ESP32 Chip: %s rev%d.%d, %d core(s)", ESPHOME_VARIANT, chip_info.revision / 100,
           chip_info.revision % 100, chip_info.cores);
  [[maybe_unused]] static constexpr const char *ESP32_ADVANCED_PATH = "under esp32 > framework > advanced";
#if ESPHOME_FLASH_VENDOR_DRIVERS > 0
  {
    // Only the driver in use earns its IRAM; with several linked at least one is idle
    const spi_flash_chip_t *flash_driver = esp_flash_default_chip->chip_drv;
#if ESPHOME_FLASH_VENDOR_DRIVERS > 1
    constexpr bool idle_driver = true;
#else
    const bool idle_driver = flash_driver == &esp_flash_chip_generic;
#endif
    if (idle_driver) {
      const char *value = flash_driver->name;
#ifdef CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP
      if (flash_driver == &esp_flash_chip_mxic_opi)
        value = "mxic_opi";
#endif
      ESP_LOGW(TAG, "Set flash_chip: %s %s to save IRAM", value, ESP32_ADVANCED_PATH);
    }
  }
#endif
#if defined(USE_ESP32_VARIANT_ESP32) && !defined(USE_ESP32_MIN_CHIP_REVISION_SET)
  {
    // Suggest optimization for chips that don't need the PSRAM cache workaround
    if (chip_info.revision >= 300) {
#ifdef USE_PSRAM
      ESP_LOGW(TAG, "Chip rev >= 3.0 detected. Set minimum_chip_revision: \"%d.%d\" %s to save ~10KB IRAM",
               chip_info.revision / 100, chip_info.revision % 100, ESP32_ADVANCED_PATH);
#else
      ESP_LOGW(TAG, "Chip rev >= 3.0 detected. Set minimum_chip_revision: \"%d.%d\" %s to reduce binary size",
               chip_info.revision / 100, chip_info.revision % 100, ESP32_ADVANCED_PATH);
#endif
    }
  }
#endif
  {
    // esp_bootloader_desc_t is available in ESP-IDF >= 5.2; if readable the bootloader is modern.
    //
    // Design decision: We intentionally do NOT mention sram1_as_iram when the bootloader is too old.
    // Enabling sram1_as_iram with an old bootloader causes a hard brick (device fails to boot,
    // requires USB reflash to recover). Users don't always read warnings carefully, so we only
    // suggest the option once we've confirmed the bootloader can handle it. In practice this
    // means a user with an old bootloader may need to flash twice: once via USB to update the
    // bootloader (they'll see the suggestion on next boot), then OTA with sram1_as_iram: true.
    // Two flashes is a better outcome than a bricked device.
    esp_bootloader_desc_t boot_desc;
    if (esp_ota_get_bootloader_description(nullptr, &boot_desc) != ESP_OK) {
#ifdef USE_ESP32_VARIANT_ESP32
      ESP_LOGW(TAG, "Bootloader too old for OTA rollback and SRAM1 as IRAM (+40KB). "
                    "Flash via USB once to update the bootloader");
#else
      ESP_LOGW(TAG, "Bootloader too old for OTA rollback. Flash via USB once to update the bootloader");
#endif
    }
#if defined(USE_ESP32_VARIANT_ESP32) && !defined(USE_ESP32_SRAM1_AS_IRAM)
    else {
      ESP_LOGW(TAG, "Bootloader supports SRAM1 as IRAM (+40KB). Set sram1_as_iram: true %s", ESP32_ADVANCED_PATH);
    }
#endif
  }
}

}  // namespace esphome::esp32

#endif  // USE_ESP32
