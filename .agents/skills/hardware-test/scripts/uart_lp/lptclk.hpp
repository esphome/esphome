#pragma once
// Which clock feeds the LP UART, read back from the clock select register; HP UARTs report "hp"
#include "lpt.hpp"
namespace lpt {
inline const char *LPT_CLK_NAME(IDFUARTComponent *u) {
  if (!is_lp(u))
    return "hp";
#if SOC_UART_LP_NUM >= 1
  soc_module_clk_t c;
  lp_uart_ll_get_sclk(hw(u), &c);
  static char buf[40];
  uint32_t f = 0;
  esp_clk_tree_src_get_freq_hz(c, ESP_CLK_TREE_SRC_FREQ_PRECISION_EXACT, &f);
  const char *n = "other";
#ifdef SOC_CLK_TREE_SUPPORTED
#endif
  if (c == (soc_module_clk_t) LP_UART_SCLK_DEFAULT)
    n = "default(rc)";
#if defined(CONFIG_IDF_TARGET_ESP32C5) || defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32P4)
  if (c == (soc_module_clk_t) LP_UART_SCLK_XTAL_D2)
    n = "xtal_d2";
#endif
  snprintf(buf, sizeof(buf), "%s@%" PRIu32 "Hz", n, f);
  return buf;
#else
  return "none";
#endif
}
}  // namespace lpt
