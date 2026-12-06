// MCP2515 TX buffer use (esphome#23479): bursts with send_data() logged as o/B strings, get_status() lines.
#pragma once
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/canbus/canbus.h"

namespace mt {
using namespace esphome;
static const char *const TAG = "mt";
static uint32_t rx_n = 0, rx_last = 0;
static uint8_t seq = 0;
static void on_rx(uint32_t id, const std::vector<uint8_t> &x) {
  rx_n++;
  if (!x.empty())
    rx_last = x[0];
}
static void status(canbus::Canbus *bus, const char *when) {
  auto s = bus->get_status();
  bool unset = s.tx_failed_count == canbus::CAN_STATUS_UNSET && s.rx_missed_count == canbus::CAN_STATUS_UNSET &&
               s.rx_overrun_count == canbus::CAN_STATUS_UNSET && s.arb_lost_count == canbus::CAN_STATUS_UNSET &&
               s.bus_error_count == canbus::CAN_STATUS_UNSET;
  ESP_LOGI(TAG, "STATUS %s bus_off=%d tec=%u rec=%u others_unset=%d rx=%u last=%u t=%u", when, s.bus_off,
           s.tx_error_counter, s.rx_error_counter, unset, (unsigned) rx_n, (unsigned) rx_last, (unsigned) millis());
}
// n frames back to back; logs each result
static void burst(canbus::Canbus *bus, const char *name, int n) {
  char res[64] = {0};
  int ok = 0, busy = 0, other = 0;
  for (int i = 0; i < n; i++) {
    uint8_t d[2] = {seq++, (uint8_t) i};
    auto e = bus->send_data(0x100 + i, false, false, d, 2);
    res[i] = e == canbus::ERROR_OK ? 'o' : e == canbus::ERROR_ALLTXBUSY ? 'B' : 'x';
    if (e == canbus::ERROR_OK)
      ok++;
    else if (e == canbus::ERROR_ALLTXBUSY)
      busy++;
    else
      other++;
  }
  ESP_LOGI(TAG, "BURST %s n=%d ok=%d alltxbusy=%d other=%d seq=%s t=%u", name, n, ok, busy, other, res,
           (unsigned) millis());
}
}  // namespace mt
