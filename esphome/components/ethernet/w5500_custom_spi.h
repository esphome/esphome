#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_ETHERNET_W5500)

#include <driver/spi_master.h>
#include <esp_idf_version.h>
// IDF 6.0 moved the per-chip SPI MAC drivers to the Espressif Component Registry; eth_w5500_config_t
// is no longer reachable through esp_eth.h and needs the explicit header.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include <esp_eth_mac_w5500.h>
#else
#include <esp_eth.h>
#endif

namespace esphome::ethernet {

// espressif/w5500 2.x nests the SPI and interrupt fields in a `base` member; 1.x (which
// arduino-esp32 requires) and the driver built into IDF 5.x keep them at the top level.
template<typename T> auto &w5500_config_base(T &config) {
  if constexpr (requires { config.base; }) {
    return config.base;
  } else {
    return config;
  }
}

// Installs a custom W5500 SPI driver that offloads the bulk frame transfers off the busy-wait path.
//
// The stock W5500 driver runs every SPI transfer through spi_device_polling_transmit(), which
// busy-waits the CPU for the whole transfer. The frame payload (one large read per received frame,
// one large write per transmitted frame) is by far the biggest transfer, so the RX task and the TX
// caller each spin for hundreds of microseconds per frame. This driver sends payload transfers
// through the blocking, interrupt-driven spi_device_transmit() instead, so the calling task sleeps
// while DMA moves the bytes. Small register accesses stay on the polling path, where the busy-wait
// is cheaper than an interrupt round-trip.
//
// Must be called before esp_eth_mac_new_w5500(). The driver reads spi_host_id and spi_devcfg back
// out of `config` in its init() callback, so `config` (and the spi_devcfg it points at) must stay
// alive until esp_eth_mac_new_w5500() returns.
void install_w5500_async_spi(eth_w5500_config_t &config);

#ifdef USE_ETHERNET_LINK_DETECT_TRIGGER
// Link probe for a W5500 whose driver is not installed: reads the PHY link bit through an SPI
// device of its own, so a cable can be detected without paying for the driver, netif and RX task.
// The probe must be stopped before the driver is installed, as both use the same CS pin.
bool w5500_link_probe_start(spi_host_device_t host, int cs_pin, int clock_speed_hz, uint8_t spi_mode);
void w5500_link_probe_stop();
// Returns false when the read fails; `link_up` is only written on success.
bool w5500_link_probe_read(bool &link_up);
#endif

}  // namespace esphome::ethernet

#endif  // USE_ESP32 && USE_ETHERNET_W5500
