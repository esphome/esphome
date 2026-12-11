#pragma once
// Baud sweep near the XTAL_D2 / RC boundary of the LP UART: one baud per call, 64-byte frames plus a timed burst
#include "lpt.hpp"
namespace lpt {
inline bool sweep(IDFUARTComponent *u) {
  static constexpr uint32_t SWEEP[] = {4882, 4883, 4884, 4885, 4886, 4888, 4890, 4895, 4900, 4910, 4925, 4950, 4975,
                                       5000, 5050, 5100, 5200, 5400, 5600, 6000, 6500, 7000, 8000, 9000, 9600, 4800};
  static int next = 0;
  if (next >= (int) (sizeof(SWEEP) / sizeof(SWEEP[0]))) {
    ESP_LOGI(TAG, "SWEEP DONE");
    return false;
  }
  uint32_t b = SWEEP[next++];
  char label[16];
  snprintf(label, sizeof(label), "sw%" PRIu32, b);
  if (!rebaud(u, b, false, label))
    return true;
  // raw register bits: the integer field is clkdiv_int on the C6 and clkdiv on the P4
  uint32_t ci = hw(u)->clkdiv_sync.val & 0xFFF;
  uint32_t cf = (hw(u)->clkdiv_sync.val >> 20) & 0xF;
  ESP_LOGI(TAG, "DIV %s int=%" PRIu32 " frag=%" PRIu32, label, ci, cf);
  Tot t;
  for (int r = 0; r < 5; r++)
    frame(u, b, 64, static_cast<uint8_t>(r), t);
  ESP_LOGI(TAG, "SW %s frames=%" PRIu32 " ok=%" PRIu32 " lost=%" PRIu32 " bad=%" PRIu32 " %s", label, t.frames, t.ok,
           t.lost, t.bad, t.ok == t.frames ? "PASS" : "FAIL");
  timing(u, label, 256);
  return true;
}
}  // namespace lpt
