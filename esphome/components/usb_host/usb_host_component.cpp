// Should not be needed, but it's required to pass CI clang-tidy checks
#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "usb_host.h"
#include <cinttypes>
#include "esphome/core/log.h"
#ifdef USE_USB_HOST_FULL_SPEED_ONLY
#include "hal/usb_dwc_hal.h"
#include "hal/usb_dwc_ll.h"

// espressif/usb's usb_host_config_t.fsls_only needs USB DWC HAL support that ESP-IDF 6.1.1 lacks (it arrives in
// 6.1.2; switch to it then). A core reset clears HCFG.FSLSSupp, so the HAL calls that reset the core are wrapped
// (-Wl,--wrap) to set it again before the port is powered or reset, including during a port recovery.
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {
void __real_usb_dwc_hal_init(usb_dwc_hal_context_t *hal, int port_id);
void __real_usb_dwc_hal_core_soft_reset(usb_dwc_hal_context_t *hal);

static void set_full_speed_only(usb_dwc_hal_context_t *hal) {
  // Only the high-speed port: the full-speed one has no HS PHY
  if (hal->constant_config.hsphy_type != 0)
    usb_dwc_ll_hcfg_set_fsls_supp_only(hal->dev);
}

void __wrap_usb_dwc_hal_init(usb_dwc_hal_context_t *hal, int port_id) {
  __real_usb_dwc_hal_init(hal, port_id);
  set_full_speed_only(hal);
}

void __wrap_usb_dwc_hal_core_soft_reset(usb_dwc_hal_context_t *hal) {
  __real_usb_dwc_hal_core_soft_reset(hal);
  set_full_speed_only(hal);
}
}  // extern "C"
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
#endif

namespace esphome::usb_host {

void USBHost::setup() {
  usb_host_config_t config{};
#ifdef USE_USB_HOST_FIFO_CONFIG
  // Sized in Python from component requests
  config.fifo_settings_custom.rx_fifo_lines = USB_HOST_FIFO_RX_LINES;
  config.fifo_settings_custom.nptx_fifo_lines = USB_HOST_FIFO_NPTX_LINES;
  config.fifo_settings_custom.ptx_fifo_lines = USB_HOST_FIFO_PTX_LINES;
#endif

  if (usb_host_install(&config) != ESP_OK) {
    this->status_set_error(LOG_STR("usb_host_install failed"));
    this->mark_failed();
    return;
  }
}

#ifdef USE_USB_HOST_FULL_SPEED_ONLY
void USBHost::dump_config() { ESP_LOGCONFIG(TAG, "USB Host:\n  Full speed only: YES"); }
#endif

void USBHost::loop() {
  int err;
  uint32_t event_flags;
  err = usb_host_lib_handle_events(0, &event_flags);
  if (err != ESP_OK && err != ESP_ERR_TIMEOUT) {
    ESP_LOGD(TAG, "lib_handle_events failed failed: %s", esp_err_to_name(err));
  }
  if (event_flags != 0) {
    ESP_LOGD(TAG, "Event flags %" PRIu32 "X", event_flags);
  }
}

}  // namespace esphome::usb_host

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
