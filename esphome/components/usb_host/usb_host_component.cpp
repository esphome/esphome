// Should not be needed, but it's required to pass CI clang-tidy checks
#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "usb_host.h"
#include <cinttypes>
#include "esphome/core/log.h"
#ifdef USE_USB_HOST_FULL_SPEED_ONLY
#include "hal/usb_dwc_ll.h"
#include "soc/usb_utmi_struct.h"

// espressif/usb's usb_host_config_t.fsls_only needs USB DWC HAL support that ESP-IDF 6.1.1 lacks (it arrives in
// 6.1.2; switch to it then). HCFG.FSLSSupp only sticks once the core is in host mode, and every core reset (install,
// port recovery) clears it, so it is set as the HCD powers the port on (-Wl,--wrap), before any port reset.
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" {
// hcd.h is private to the USB host component: the handle is a pointer, HCD_PORT_CMD_POWER_ON the first command
static constexpr int HCD_PORT_CMD_POWER_ON = 0;
esp_err_t __real_hcd_port_command(void *port_hdl, int command);

esp_err_t __wrap_hcd_port_command(void *port_hdl, int command) {
  // Root port 0 is the high-speed USB-DWC, also with dual_port; its power on also runs for port 1
  if (command == HCD_PORT_CMD_POWER_ON)
    usb_dwc_ll_hcfg_set_fsls_supp_only(USB_DWC_LL_GET_HW(0));
  return __real_hcd_port_command(port_hdl, command);
}
}  // extern "C"
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
#endif
#ifdef USE_USB_HOST_JTAG_PORT
#include "hal/usb_wrap_ll.h"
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
#ifdef USE_USB_HOST_JTAG_PORT
  // Swap the two full-speed PHYs: the full-speed controller takes GPIO24/25, and the USB JTAG unit moves to GPIO26/27
  usb_wrap_ll_phy_select(&USB_WRAP, 0);
#endif
#if defined(USE_USB_HOST_DUAL_PORT)
  // Both controllers: root port 0 is the high-speed one, root port 1 the full-speed one
  config.peripheral_map = BIT0 | BIT1;
  // Each port gets its own FIFO split, sized in Python for its FIFO; fifo_settings_custom is ignored with two ports
#ifdef USE_USB_HOST_FIFO_PORT0_CONFIG
  config.fifo_settings_custom_port[0].rx_fifo_lines = USB_HOST_FIFO_PORT0_RX_LINES;
  config.fifo_settings_custom_port[0].nptx_fifo_lines = USB_HOST_FIFO_PORT0_NPTX_LINES;
  config.fifo_settings_custom_port[0].ptx_fifo_lines = USB_HOST_FIFO_PORT0_PTX_LINES;
#endif
#ifdef USE_USB_HOST_FIFO_PORT1_CONFIG
  config.fifo_settings_custom_port[1].rx_fifo_lines = USB_HOST_FIFO_PORT1_RX_LINES;
  config.fifo_settings_custom_port[1].nptx_fifo_lines = USB_HOST_FIFO_PORT1_NPTX_LINES;
  config.fifo_settings_custom_port[1].ptx_fifo_lines = USB_HOST_FIFO_PORT1_PTX_LINES;
#endif
#elif defined(USE_USB_HOST_JTAG_PORT)
  config.peripheral_map = BIT1;
#endif

  if (usb_host_install(&config) != ESP_OK) {
#ifdef USE_USB_HOST_JTAG_PORT
    // Give the connector back to the USB JTAG unit, so the error can be logged and the board flashed through it
    usb_wrap_ll_phy_select(&USB_WRAP, 1);
#endif
    this->status_set_error(LOG_STR("usb_host_install failed"));
    this->mark_failed();
    return;
  }
#ifdef USE_USB_HOST_FULL_SPEED_ONLY
  // Lets the high-speed PHY send the preamble that a full-speed hub needs to pass a packet on to a low-speed device.
  // ESP-IDF leaves it off, so such a device fails its first transfer (espressif/esp-usb#689).
  USB_UTMI.fc_06.pre_hphy_lsie = 1;
#endif
}

#ifdef USE_USB_HOST_JTAG_PORT
void USBHost::on_powerdown() {
  // The PHY selection outlasts a restart and a system reset, so the next firmware would start with swapped pins
  usb_wrap_ll_phy_select(&USB_WRAP, 1);
}
#endif

#if defined(USE_USB_HOST_FULL_SPEED_ONLY) || defined(USE_USB_HOST_DUAL_PORT)
void USBHost::dump_config() {
  ESP_LOGCONFIG(TAG, "USB Host:"
#ifdef USE_USB_HOST_FULL_SPEED_ONLY
                     "\n  Full speed only: YES"
#endif
#ifdef USE_USB_HOST_DUAL_PORT
                     "\n  Ports: high-speed and full-speed controller"
#endif
  );
}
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
