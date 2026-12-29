#ifdef USE_ESP32

#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "preferences.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_task.h>
#include <sdkconfig.h>

// The chips on which ESP-IDF switches the clock of UART0 off at power-on when it is not the console
#if CONFIG_ESP_CONSOLE_UART_NUM >= 0 && \
    (defined(USE_ESP32_VARIANT_ESP32C5) || defined(USE_ESP32_VARIANT_ESP32C6) || defined(USE_ESP32_VARIANT_ESP32H2) || \
     defined(USE_ESP32_VARIANT_ESP32H4) || defined(USE_ESP32_VARIANT_ESP32H21) || \
     defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S31))
#define ESPHOME_ENABLE_CONSOLE_UART_CLOCK
#include <esp_private/periph_ctrl.h>
#include <hal/uart_ll.h>
#endif

// esp32/__init__.py takes IDF's 512 B newlib printf allowance back off the task stacks on picolibc;
// fail if this build uses newlib or IDF no longer adds it, so the trim is removed
#if defined(USE_ESP32_PICOLIBC_STACK_TRIM) && (!defined(CONFIG_LIBC_PICOLIBC) || TASK_EXTRA_STACK_SIZE != 512)
#error "Task stacks were lowered by IDF's 512 B newlib allowance, which this build does not add"
#endif

void setup();  // NOLINT(readability-redundant-declaration)

// Weak stub for initArduino - overridden when the Arduino component is present.
// Name must match the Arduino framework's entry point, so the naming check is suppressed.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" __attribute__((weak)) void initArduino() {}

namespace esphome {

// HAL functions live in hal.cpp. This file keeps only the loop task setup.
static StaticTask_t loop_task_tcb;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static StackType_t
    loop_task_stack[ESPHOME_LOOP_TASK_STACK_SIZE];  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef ESPHOME_ENABLE_CONSOLE_UART_CLOCK
/// Switch the clock of the console UART on, which the UART driver takes for granted.
///
/// After an update from a build with another console the clock is still off, because a restart resets only the
/// CPUs. uart_param_config() then waits forever for the UART, until the interrupt watchdog resets the chip.
static void enable_console_uart_clock() {
  PERIPH_RCC_ATOMIC() {
    uart_ll_enable_bus_clock(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM), true);
    uart_ll_sclk_enable(UART_LL_GET_HW(CONFIG_ESP_CONSOLE_UART_NUM));
  }
}
#endif

void loop_task(void *pv_params) {
  setup();
  while (true) {
    App.loop();
  }
}

extern "C" void app_main() {
#ifdef ESPHOME_ENABLE_CONSOLE_UART_CLOCK
  enable_console_uart_clock();
#endif
  // Apply the custom eFuse MAC (if burned and valid) as the base MAC before any
  // interface (Wi-Fi, Ethernet, Bluetooth, 802.15.4) derives its address from it.
  // The logger does not exist yet, so only log-free helpers may be used here.
  uint8_t mac[MAC_ADDRESS_SIZE];
  if (get_custom_mac_address(mac)) {
    set_mac_address(mac);
  }
  initArduino();
  esp32::setup_preferences();
#if CONFIG_FREERTOS_UNICORE
  xTaskCreateStatic(loop_task, "loopTask", ESPHOME_LOOP_TASK_STACK_SIZE, nullptr, 1, loop_task_stack, &loop_task_tcb);
#else
  xTaskCreateStaticPinnedToCore(loop_task, "loopTask", ESPHOME_LOOP_TASK_STACK_SIZE, nullptr, 1, loop_task_stack,
                                &loop_task_tcb, 1);
#endif
}

}  // namespace esphome

#endif  // USE_ESP32
