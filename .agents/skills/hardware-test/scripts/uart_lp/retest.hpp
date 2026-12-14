#pragma once
// Short retest around the XTAL_D2 / RC boundary: full patterns + timed burst per step, with divider readback
#include "lpt.hpp"
namespace lpt {
inline bool retest(IDFUARTComponent *u) {
  static constexpr struct {
    uint32_t baud;
    bool live;
  } RT[] = {{4882, false},   {4883, false},    {4884, false},   {4800, false}, {9600, false},
            {115200, false}, {2000000, false}, {115200, false}, {4883, false}, {4884, true},
            {4883, true},    {115200, true},   {4883, true},    {9600, false}};
  static int next = 0;
  if (next >= (int) (sizeof(RT) / sizeof(RT[0]))) {
    ESP_LOGI(TAG, "RETEST DONE");
    return false;
  }
  auto s = RT[next++];
  char label[24];
  snprintf(label, sizeof(label), "rt%d-%s%" PRIu32, next, s.live ? "live" : "load", s.baud);
  if (!rebaud(u, s.baud, s.live, label))
    return true;
  ESP_LOGI(TAG, "DIV %s int=%" PRIu32 " frag=%" PRIu32, label, (uint32_t) (hw(u)->clkdiv_sync.val & 0xFFF),
           (uint32_t) ((hw(u)->clkdiv_sync.val >> 20) & 0xF));
  patterns(u, label);
  timing(u, label, s.baud < 9000 ? 512 : 1024);
  return true;
}
}  // namespace lpt
