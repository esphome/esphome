#include "esphome/core/defines.h"
#ifdef USE_ESP32
#include "gpio_wakeup.h"
#ifdef USE_GPIO_LIGHTSLEEP_WAKEUP

#include "gpio.h"
#include "esphome/core/log.h"
#include "esp_sleep.h"
#include "hal/gpio_hal.h"
#include <esp_idf_version.h>

#ifdef GPIO_WAKE_EXT1
#include <atomic>
#include "esp_pm.h"
#endif

namespace esphome::esp32 {

ESPHOME_LOG_TAG(TAG, "esp32");

static const gpio_hal_context_t GPIO_HAL = {.dev = GPIO_HAL_GET_HW(GPIO_PORT_0)};

uint64_t gpio_wake_armed = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

#ifdef GPIO_WAKE_EXT1
// Facts of every variant that can power down peripherals in light sleep, relied on below.
static_assert(SOC_RTCIO_PIN_COUNT > 0 && SOC_RTCIO_PIN_COUNT <= 16, "ext1 pins must be RTC pins below GPIO32");
static_assert(SOC_LP_IO_CLOCK_IS_INDEPENDENT, "LP IO clock must be enabled before reading its pads");
static_assert(SOC_PM_SUPPORT_EXT1_WAKEUP_MODE_PER_PIN, "ext1 must take a wake level per pin");
#if defined(SOC_RTCIO_WAKE_SUPPORTED) != defined(SOC_RTCIO_INPUT_OUTPUT_SUPPORTED)
#error "GPIO_WAKE_LP_IO assumes RTC IO wakeup and LP IO input/output come together"
#endif

// Edge-emulated ext1 pins. want_high is written by the ISR, armed_high by the sleep callback,
// so the callback re-arms from the last level the ISR handled even if a change is still pending.
static uint32_t edge_pins = 0;              // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static std::atomic<uint32_t> want_high{0};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t armed_high = 0;             // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static esp_err_t arm_ext1(uint32_t mask, bool high) {
  if (mask == 0)
    return ESP_OK;
  return esp_sleep_enable_ext1_wakeup_io(mask, high ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ANY_LOW);
}

#ifdef GPIO_WAKE_LP_IO
// LP IO has its own pulls and output driver, which take over the pad in sleep; copy the digital ones over so
// a wake pin that is also driven as an output keeps its level.
static void copy_pad_config_to_lp_io() {
  int __DECLARE_RCC_ATOMIC_ENV __attribute__((unused));
  rtcio_ll_enable_io_clock(true);
  const uint32_t out_levels = GPIO_HAL.dev->out.val;
  for (auto mask = static_cast<uint32_t>(gpio_wake_armed); mask != 0; mask &= mask - 1) {
    const int pin = __builtin_ctz(mask);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
    gpio_io_config_t conf;
    gpio_ll_get_io_config(GPIO_HAL.dev, pin, &conf);
    const bool pu = conf.pu;
    const bool pd = conf.pd;
    const bool oe = conf.oe;
    const bool od = conf.od;
#else
    bool pu, pd, ie, oe, oe_ctrl_by_periph, oe_inv, od, slp_sel;
    uint32_t drv, fun_sel, sig_out;
    gpio_ll_get_io_config(GPIO_HAL.dev, pin, &pu, &pd, &ie, &oe, &oe_ctrl_by_periph, &oe_inv, &od, &drv, &fun_sel,
                          &sig_out, &slp_sel);
#endif
    pu ? rtcio_hal_pullup_enable(pin) : rtcio_hal_pullup_disable(pin);
    pd ? rtcio_hal_pulldown_enable(pin) : rtcio_hal_pulldown_disable(pin);
    if (oe) {
      rtcio_hal_set_level(pin, (out_levels >> pin) & 1);
      rtcio_ll_output_mode_set(pin, od ? RTCIO_LL_OUTPUT_OD : RTCIO_LL_OUTPUT_NORMAL);
      rtcio_hal_output_enable(pin);
    } else {
      rtcio_hal_output_disable(pin);
    }
  }
}
#endif

// Runs from flash: IDF calls it before esp_light_sleep_start(), with the cache still on.
static esp_err_t light_sleep_enter_cb(int64_t, void *) {
#ifdef GPIO_WAKE_LP_IO
  copy_pad_config_to_lp_io();
#endif
  const uint32_t want = want_high.load(std::memory_order_relaxed);
  const uint32_t diff = (want ^ armed_high) & edge_pins;
  esp_err_t err = arm_ext1(diff & want, true);
  if (err == ESP_OK)
    err = arm_ext1(diff & ~want, false);
  if (err == ESP_OK)
    armed_high ^= diff;
  return err;
}

// Runs with interrupts still off after the wake. Moving the pads to LP IO and back can latch the armed level of an
// idle pin, which the ISR would take as a whole pulse; a pin that really is at the armed level latches again.
static esp_err_t light_sleep_exit_cb(int64_t, void *) {
  gpio_ll_clear_intr_status(GPIO_HAL.dev, edge_pins);
  return ESP_OK;
}

esp_err_t register_gpio_wakeup_sleep_callback() {
  esp_pm_sleep_cbs_register_config_t cbs_conf = {};
  cbs_conf.enter_cb = &light_sleep_enter_cb;
  cbs_conf.enter_cb_prior = 1;
  cbs_conf.exit_cb = &light_sleep_exit_cb;
  cbs_conf.exit_cb_prior = 1;
  return esp_pm_light_sleep_register_cbs(&cbs_conf);
}

void gpio_wakeup_release_pad(gpio_num_t pin) {
  if (!gpio_wake_pad_armed(pin))
    return;
  rtc_gpio_hold_dis(pin);
#ifdef GPIO_WAKE_LP_IO
  rtc_gpio_deinit(pin);
#endif
}
#endif  // GPIO_WAKE_EXT1

static bool can_wake(gpio_num_t pin) {
#ifdef GPIO_WAKE_EXT1
#ifdef CONFIG_IDF_TARGET_ESP32H2
  // GPIO7 is an RTC pin on the H2 but cannot trigger ext1 wakeup
  if (pin == GPIO_NUM_7)
    return false;
#endif
  return esp_sleep_is_valid_wakeup_gpio(pin);
#else
  return true;
#endif
}

static void IRAM_ATTR arm_opposite(const ISRFuncArg *arg, bool level) {
  const gpio_int_type_t type = level ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL;
  gpio_hal_set_intr_type(&GPIO_HAL, arg->pin, type);
#if SOC_RTCIO_WAKE_SUPPORTED && !defined(GPIO_WAKE_EXT1)
  // gpio_wakeup_enable() also armed the RTC IO wakeup, which has its own level
  if (arg->rtc_io >= 0)
    rtcio_hal_wakeup_enable(arg->rtc_io, type);
#endif
}

// Light sleep wakeup only works with level interrupts, so edges are emulated by re-arming the
// opposite level on every change. Short pulses may be missed.
static void IRAM_ATTR gpio_intr(void *arg) {
  auto *state = static_cast<ISRFuncArg *>(arg);
  const bool level = gpio_hal_get_level(&GPIO_HAL, static_cast<gpio_num_t>(state->pin));
  arm_opposite(state, level);
  if (level == state->level) {
    // The armed level came and went before this ran: a whole pulse, so both edges happened
    state->func(state->arg);
    return;
  }
  state->level = level;
#ifdef GPIO_WAKE_EXT1
  if (level) {
    want_high.fetch_and(~(1U << state->pin), std::memory_order_relaxed);
  } else {
    want_high.fetch_or(1U << state->pin, std::memory_order_relaxed);
  }
#endif
  const auto type = static_cast<gpio_int_type_t>(state->type);
  if (type == GPIO_INTR_ANYEDGE || type == (level ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE))
    state->func(state->arg);
}

bool gpio_wakeup_attach(gpio_num_t pin, gpio_int_type_t type, void (*func)(void *), void *arg, ISRFuncArg *&state) {
  if (!can_wake(pin)) {
    ESP_LOGW(TAG, "GPIO%u cannot wake the chip; interrupts may be missed in light sleep", static_cast<unsigned>(pin));
    return false;
  }
  gpio_isr_handler_remove(pin);
  const uint64_t bit = 1ULL << pin;
#ifdef GPIO_WAKE_EXT1
  const auto ext1_bit = static_cast<uint32_t>(bit);  // can_wake() allows only pins below GPIO32
  edge_pins &= ~ext1_bit;
#endif
  gpio_int_type_t wake_type = type;
  if (type != GPIO_INTR_LOW_LEVEL && type != GPIO_INTR_HIGH_LEVEL) {
    const bool level = gpio_get_level(pin);
    if (state == nullptr)
      state = new ISRFuncArg();  // NOLINT(cppcoreguidelines-owning-memory)
    *state = {static_cast<uint8_t>(pin),
              static_cast<int8_t>(rtc_io_index(pin)),
              static_cast<uint8_t>(type),
              level,
              func,
              arg};
    wake_type = level ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL;
#ifdef GPIO_WAKE_EXT1
    if (level) {
      want_high.fetch_and(~ext1_bit, std::memory_order_relaxed);
      armed_high &= ~ext1_bit;
    } else {
      want_high.fetch_or(ext1_bit, std::memory_order_relaxed);
      armed_high |= ext1_bit;
    }
    edge_pins |= ext1_bit;
#endif
    func = gpio_intr;
    arg = state;
  }
  // gpio_set_intr_type() with a level type also tells the IDF ISR to clear the status after the handler
  gpio_set_intr_type(pin, wake_type);
#ifdef GPIO_WAKE_EXT1
  arm_ext1(ext1_bit, wake_type == GPIO_INTR_HIGH_LEVEL);
#else
#if SOC_LP_IO_CLOCK_IS_INDEPENDENT
  // Each gpio_wakeup_enable() takes an LP IO clock reference; drop the one from the last attach
  if (gpio_wake_armed & bit)
    gpio_wakeup_disable(pin);
#endif
  gpio_wakeup_enable(pin, wake_type);
  esp_sleep_enable_gpio_wakeup();
#endif
  gpio_wake_armed |= bit;
  gpio_isr_handler_add(pin, func, arg);
  return true;
}

void gpio_wakeup_detach(const ESP32InternalGPIOPin &pin) {
  const gpio_num_t num = pin.get_pin_num();
  gpio_isr_handler_remove(num);
  const uint64_t bit = 1ULL << num;
  if ((gpio_wake_armed & bit) == 0)
    return;
#ifdef GPIO_WAKE_EXT1
  edge_pins &= ~static_cast<uint32_t>(bit);
  esp_sleep_disable_ext1_wakeup_io(bit);
  gpio_wakeup_release_pad(num);
#ifdef USE_GPIO_HOLD
  pin.set_hold(true);
#endif
#else
  gpio_wakeup_disable(num);
  // gpio_wakeup_disable() turns sleep selection back on where IDF applies its sleep GPIO workaround
  gpio_sleep_sel_dis(num);
  // The per-pin disable leaves the GPIO wake source on, which keeps RTC peripherals powered in deep sleep
  if (gpio_wake_armed == bit)
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
#endif
  // Cleared last: gpio_wakeup_release_pad() checks it
  gpio_wake_armed &= ~bit;
}

void disable_gpio_wakeups() {
  if (gpio_wake_armed == 0)
    return;
  // Stop the ISRs from re-arming wakeups
  gpio_uninstall_isr_service();
#ifdef GPIO_WAKE_EXT1
  edge_pins = 0;
  esp_sleep_disable_ext1_wakeup_io(gpio_wake_armed);
#else
  for (uint64_t mask = gpio_wake_armed; mask != 0; mask &= mask - 1)
    gpio_wakeup_disable(static_cast<gpio_num_t>(__builtin_ctzll(mask)));
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
#endif
}

}  // namespace esphome::esp32

#endif  // USE_GPIO_LIGHTSLEEP_WAKEUP
#endif  // USE_ESP32
