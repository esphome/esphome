#include "esphome/core/defines.h"
// Always built: InternalGPIOPin is this class, so components that merely hold a
// pointer to it reference these methods even in configs without a pin.
#ifdef USE_ESP32

#include "gpio.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "esp_pm.h"
#include "driver/rtc_io.h"
#include "hal/gpio_hal.h"
#include "soc/soc_caps.h"
#include "soc/gpio_periph.h"
#include "freertos/FreeRTOS.h"
#include <esp_idf_version.h>
#include <cinttypes>

#if (SOC_RTCIO_PIN_COUNT > 0)
#include "hal/rtc_io_hal.h"
#endif

// some variants don't map rtcio to gpio 1:1
#if defined(USE_ESP32_VARIANT_ESP32) || defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32H21)
#define RTCIO_NEED_MAPPING 1  // NOLINT
#endif

// Need use_rtc variable for: esp32, rtc capable + hold enabled, or gpio wakeup + peripheral powerdown
#if defined(USE_ESP32_VARIANT_ESP32) || \
    (SOC_RTCIO_PIN_COUNT > 0 && (defined(USE_GPIO_HOLD) || (defined(USE_GPIO_LIGHTSLEEP_WAKEUP) && \
                                                            defined(CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP))))
#define ISR_PIN_USE_RTC 1  // NOLINT
static_assert(SOC_RTCIO_PIN_COUNT < 31, "RTC IO number + 1 must fit in PinFlags::rtc_io");
#endif

namespace esphome {
namespace esp32 {

ESPHOME_LOG_TAG(TAG, "esp32");

static const gpio_hal_context_t GPIO_HAL = {.dev = GPIO_HAL_GET_HW(GPIO_PORT_0)};

bool ESP32InternalGPIOPin::isr_service_installed = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static gpio_mode_t flags_to_mode(gpio::Flags flags) {
  flags = flags & (gpio::FLAG_INPUT | gpio::FLAG_OUTPUT | gpio::FLAG_OPEN_DRAIN);
  if (flags == gpio::FLAG_INPUT)
    return GPIO_MODE_INPUT;
  if (flags == gpio::FLAG_OUTPUT)
    return GPIO_MODE_OUTPUT;
  if (flags == (gpio::FLAG_OUTPUT | gpio::FLAG_OPEN_DRAIN))
    return GPIO_MODE_OUTPUT_OD;
  if (flags == (gpio::FLAG_INPUT | gpio::FLAG_OUTPUT | gpio::FLAG_OPEN_DRAIN))
    return GPIO_MODE_INPUT_OUTPUT_OD;
  if (flags == (gpio::FLAG_INPUT | gpio::FLAG_OUTPUT))
    return GPIO_MODE_INPUT_OUTPUT;
  // unsupported or gpio::FLAG_NONE
  return GPIO_MODE_DISABLE;
}

#ifdef USE_GPIO_LIGHTSLEEP_WAKEUP
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
static ISRFuncArg *wakeup_args = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static portMUX_TYPE wakeup_args_mux =
    portMUX_INITIALIZER_UNLOCKED;               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool sleep_callback_registered = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static uint32_t ext1_armed_mask[2] = {};        // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static esp_err_t apply_ext1(gpio_num_t pin, bool level) {
  if (level) {
    return esp_sleep_enable_ext1_wakeup_io(1ULL << pin, ESP_EXT1_WAKEUP_ANY_LOW);
  }
  return esp_sleep_enable_ext1_wakeup_io(1ULL << pin, ESP_EXT1_WAKEUP_ANY_HIGH);
}

#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
// ext1 hands the pad to LP IO, which has its own pull resistors and loses their setting in sleep.
// Runs from flash: the cache is still on when the sleep callbacks are called.
static void __attribute__((noinline)) copy_pulls_to_lp_io() {
#if SOC_LP_IO_CLOCK_IS_INDEPENDENT
  int __DECLARE_RCC_ATOMIC_ENV __attribute__((unused));
  rtcio_ll_enable_io_clock(true);
#endif
  for (uint32_t mask = ext1_armed_mask[0]; mask != 0; mask &= mask - 1) {
    const int pin = __builtin_ctz(mask);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
    gpio_io_config_t conf;
    gpio_ll_get_io_config(GPIO_HAL.dev, pin, &conf);
    const bool pu = conf.pu;
    const bool pd = conf.pd;
#else
    bool pu, pd, ie, oe, oe_ctrl_by_periph, oe_inv, od, slp_sel;
    uint32_t drv, fun_sel, sig_out;
    gpio_ll_get_io_config(GPIO_HAL.dev, pin, &pu, &pd, &ie, &oe, &oe_ctrl_by_periph, &oe_inv, &od, &drv, &fun_sel,
                          &sig_out, &slp_sel);
#endif
    if (pu) {
      rtcio_hal_pullup_enable(pin);
    } else {
      rtcio_hal_pullup_disable(pin);
    }
    if (pd) {
      rtcio_hal_pulldown_enable(pin);
    } else {
      rtcio_hal_pulldown_disable(pin);
    }
  }
}
#endif

static IRAM_ATTR esp_err_t light_sleep_enter_cb(int64_t, void *) {
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
  copy_pulls_to_lp_io();
#endif
  portENTER_CRITICAL(&wakeup_args_mux);
  for (ISRFuncArg *func_arg = wakeup_args; func_arg != nullptr; func_arg = func_arg->next) {
    if (func_arg->wake_level == func_arg->level)
      continue;
    esp_err_t ret = apply_ext1(static_cast<gpio_num_t>(func_arg->pin), func_arg->level);
    if (ret != ESP_OK) {
      portEXIT_CRITICAL(&wakeup_args_mux);
      return ret;
    }
    func_arg->wake_level = func_arg->level;
  }
  portEXIT_CRITICAL(&wakeup_args_mux);
  return ESP_OK;
}

static void register_sleep_callback() {
  if (sleep_callback_registered)
    return;
  static esp_pm_sleep_cbs_register_config_t cbs_conf = {
      .enter_cb = &light_sleep_enter_cb,
      .exit_cb = nullptr,
      .enter_cb_user_arg = nullptr,
      .exit_cb_user_arg = nullptr,
      .enter_cb_prior = 1,
      .exit_cb_prior = 0,
  };
  if (esp_pm_light_sleep_register_cbs(&cbs_conf) == ESP_OK)
    sleep_callback_registered = true;
}

static void link_wakeup_arg(ISRFuncArg *func_arg) {
  portENTER_CRITICAL(&wakeup_args_mux);
  ISRFuncArg **current = &wakeup_args;
  while (*current != nullptr && *current != func_arg)
    current = &(*current)->next;
  if (*current == nullptr) {
    func_arg->next = wakeup_args;
    wakeup_args = func_arg;
  }
  portEXIT_CRITICAL(&wakeup_args_mux);
  register_sleep_callback();
}

static void unlink_wakeup_arg(ISRFuncArg *func_arg) {
  portENTER_CRITICAL(&wakeup_args_mux);
  ISRFuncArg **current = &wakeup_args;
  while (*current != nullptr && *current != func_arg)
    current = &(*current)->next;
  if (*current == func_arg) {
    *current = func_arg->next;
    func_arg->next = nullptr;
  }
  portEXIT_CRITICAL(&wakeup_args_mux);
}

void ESP32InternalGPIOPin::enable_wakeup_(gpio_int_type_t type) const {
  gpio_num_t pin = this->get_pin_num();
  register_sleep_callback();
  ext1_armed_mask[pin >> 5] |= (1U << (pin & 0x1F));
  this->wake_enabled_ = true;
  esp_sleep_enable_ext1_wakeup_io(1ULL << pin,
                                  type == GPIO_INTR_HIGH_LEVEL ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ANY_LOW);
}

void ESP32InternalGPIOPin::disable_wakeup_() const {
  esp_sleep_disable_ext1_wakeup_io(1ULL << this->get_pin_num());
  ext1_armed_mask[this->get_pin_num() >> 5] &= ~(1U << (this->get_pin_num() & 0x1F));
  this->wake_enabled_ = false;
}

static bool can_wake(gpio_num_t pin) {
#ifdef CONFIG_IDF_TARGET_ESP32H2
  // GPIO7 is an RTC pin on the H2 but cannot trigger ext1 wakeup
  if (pin == GPIO_NUM_7)
    return false;
#endif
  return esp_sleep_is_valid_wakeup_gpio(pin);
}
#else
static bool gpio_wakeup_armed = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void ESP32InternalGPIOPin::enable_wakeup_(gpio_int_type_t type) const {
  gpio_wakeup_enable(this->get_pin_num(), type);
  esp_sleep_enable_gpio_wakeup();
  gpio_wakeup_armed = true;
}

static bool can_wake(gpio_num_t pin) { return true; }
#endif

void disable_gpio_wakeups() {
  // disable all existing wakeup pins and prevent re-enable from ISR
  gpio_uninstall_isr_service();
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
  // unregister wakeup args and disable ext1 wakeup for all pins
  portENTER_CRITICAL(&wakeup_args_mux);
  wakeup_args = nullptr;
  portEXIT_CRITICAL(&wakeup_args_mux);
  const uint64_t armed_mask = ext1_armed_mask[0] | (static_cast<uint64_t>(ext1_armed_mask[1]) << 32);
  if (armed_mask > 0)  // calling with 0 would disable all pins
    esp_sleep_disable_ext1_wakeup_io(armed_mask);
#else
  // disable gpio wakeup for all pins
  if (gpio_wakeup_armed) {
    for (int pin = 0; pin < GPIO_NUM_MAX; pin++) {
      if (GPIO_IS_VALID_GPIO(pin))
        gpio_wakeup_disable(static_cast<gpio_num_t>(pin));
    }
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
  }
#endif
}
#endif

#ifdef USE_GPIO_HOLD
// Re-latch a held pad onto the values just written to its registers.
static inline void refresh_hold(const ESP32InternalGPIOPin &pin) {
  pin.set_hold(false);
  pin.set_hold(true);
}

static inline void IRAM_ATTR isr_refresh_hold(gpio_num_t pin, uint8_t rtc_io, bool hold) {
  if (!hold)
    return;
#if defined(ISR_PIN_USE_RTC) && defined(SOC_RTCIO_HOLD_SUPPORTED)
  if (rtc_io != 0) {
    rtcio_hal_hold_disable(rtc_io - 1);
    rtcio_hal_hold_enable(rtc_io - 1);
    return;
  }
#endif
  gpio_hal_hold_dis(&GPIO_HAL, pin);
  gpio_hal_hold_en(&GPIO_HAL, pin);
}
#endif

ISRInternalGPIOPin ESP32InternalGPIOPin::to_isr() const {
#ifdef ISR_PIN_USE_RTC
  // Only the ISR code reads rtc_io, so pins never handed to an ISR skip the lookup.
  auto *self = const_cast<ESP32InternalGPIOPin *>(this);  // NOLINT(cppcoreguidelines-pro-type-const-cast)
  const gpio_num_t pin = this->get_pin_num();
#ifdef RTCIO_NEED_MAPPING
  self->pin_flags_.rtc_io = rtc_gpio_is_valid_gpio(pin) ? rtc_io_number_get(pin) + 1 : 0;
#else
  self->pin_flags_.rtc_io = rtc_gpio_is_valid_gpio(pin) ? pin + 1 : 0;
#endif
#endif
  return ISRInternalGPIOPin(this);
}

#ifdef USE_GPIO_LIGHTSLEEP_WAKEUP
static void IRAM_ATTR arm_opposite(const ISRFuncArg *arg, bool level) {
  gpio_int_type_t type = level ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL;
  gpio_hal_set_intr_type(&GPIO_HAL, arg->pin, type);
#if SOC_RTCIO_WAKE_SUPPORTED && !defined(CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP)
  if (arg->rtc_pin >= 0)
    rtcio_hal_wakeup_enable(arg->rtc_pin, type);
#endif
}

static void IRAM_ATTR gpio_intr(void *arg) {
  // emulate edge interrupt
  auto *func_arg = reinterpret_cast<ISRFuncArg *>(arg);
  gpio_num_t pin = static_cast<gpio_num_t>(func_arg->pin);
  gpio_int_type_t type = static_cast<gpio_int_type_t>(func_arg->type);
  bool level = gpio_hal_get_level(&GPIO_HAL, pin);
  arm_opposite(func_arg, level);
  bool changed = true;
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
  changed = func_arg->level != level;
  func_arg->level = level;
#endif
  if (changed) {
    if (level) {
      if ((type == GPIO_INTR_POSEDGE) || (type == GPIO_INTR_ANYEDGE)) {
        func_arg->func(func_arg->arg);
      }
    } else {
      if ((type == GPIO_INTR_NEGEDGE) || (type == GPIO_INTR_ANYEDGE)) {
        func_arg->func(func_arg->arg);
      }
    }
  }
  gpio_hal_clear_intr_status_bit(&GPIO_HAL, pin);
}
#endif

void ESP32InternalGPIOPin::attach_interrupt_(void (*func)(void *), void *arg, gpio::InterruptType type) const {
  gpio_int_type_t idf_type = GPIO_INTR_ANYEDGE;
  switch (type) {
    case gpio::INTERRUPT_RISING_EDGE:
      idf_type = this->pin_flags_.inverted ? GPIO_INTR_NEGEDGE : GPIO_INTR_POSEDGE;
      break;
    case gpio::INTERRUPT_FALLING_EDGE:
      idf_type = this->pin_flags_.inverted ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE;
      break;
    case gpio::INTERRUPT_ANY_EDGE:
      idf_type = GPIO_INTR_ANYEDGE;
      break;
    case gpio::INTERRUPT_LOW_LEVEL:
      idf_type = this->pin_flags_.inverted ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL;
      break;
    case gpio::INTERRUPT_HIGH_LEVEL:
      idf_type = this->pin_flags_.inverted ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL;
      break;
  }

  if (!isr_service_installed) {
    auto res = gpio_install_isr_service(ESP_INTR_FLAG_LEVEL3);
    if (res != ESP_OK) {
      ESP_LOGE(TAG, "attach_interrupt(): call to gpio_install_isr_service() failed, error code: %d", res);
      return;
    }
    isr_service_installed = true;
  }

#ifndef USE_GPIO_LIGHTSLEEP_WAKEUP
  gpio_set_intr_type(this->get_pin_num(), idf_type);
  gpio_isr_handler_add(this->get_pin_num(), func, arg);
  return;
#else
  if (!can_wake(this->get_pin_num())) {
    ESP_LOGW(TAG, "GPIO%u cannot wake the chip; interrupts may be missed in light sleep", this->pin_);
    gpio_set_intr_type(this->get_pin_num(), idf_type);
    gpio_isr_handler_add(this->get_pin_num(), func, arg);
    return;
  }
  // Edge interrupts are not working with wakeup from light sleep. We emulate them with
  // wakeup + level interrupts. This adds some latency and short pulses might be missed.
  // Could let components opt-out and hold a sleep lock instead.

  ISRFuncArg *&func_args = this->isr_func_arg_;
  gpio_isr_handler_remove(this->get_pin_num());
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
  if (func_args != nullptr) {
    unlink_wakeup_arg(func_args);
    this->disable_wakeup_();
  }
#endif

  if (idf_type == GPIO_INTR_LOW_LEVEL || idf_type == GPIO_INTR_HIGH_LEVEL) {
    gpio_set_intr_type(this->get_pin_num(), idf_type);
    this->enable_wakeup_(idf_type);
    gpio_isr_handler_add(this->get_pin_num(), func, arg);
  } else {
    bool level = gpio_get_level(this->get_pin_num());
    if (func_args == nullptr)
      func_args = new ISRFuncArg();  // NOLINT(cppcoreguidelines-owning-memory)
    func_args->pin = this->get_pin_num();
    func_args->func = func;
    func_args->arg = arg;
    func_args->rtc_pin = -1;
#if SOC_RTCIO_WAKE_SUPPORTED
    if (rtc_gpio_is_valid_gpio(static_cast<gpio_num_t>(func_args->pin))) {
#if defined(RTCIO_NEED_MAPPING)
      func_args->rtc_pin = rtc_io_number_get(static_cast<gpio_num_t>(func_args->pin));
#else
      func_args->rtc_pin = static_cast<gpio_num_t>(func_args->pin);
#endif
    }
#endif
    func_args->type = idf_type;
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
    func_args->level = level;
    func_args->wake_level = level;
    link_wakeup_arg(func_args);
    if (!sleep_callback_registered) {
      // callback registration failed, fallback
      ESP_LOGW(TAG,
               "sleep callback registration failed; peripheral power down is disabled and interrupts may be missed in "
               "light sleep for GPIO%u",
               this->pin_);
      gpio_set_intr_type(this->get_pin_num(), idf_type);
      gpio_isr_handler_add(this->get_pin_num(), func, arg);
      unlink_wakeup_arg(func_args);
      esp_sleep_pd_config(ESP_PD_DOMAIN_TOP, ESP_PD_OPTION_ON);
      return;
    }
#endif
    arm_opposite(func_args, level);
    gpio_int_type_t opposite = level ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL;
    this->enable_wakeup_(opposite);
    gpio_isr_handler_add(this->get_pin_num(), gpio_intr, func_args);
  }
#endif
}

size_t ESP32InternalGPIOPin::dump_summary(char *buffer, size_t len) const {
  return snprintf(buffer, len, "GPIO%" PRIu32, static_cast<uint32_t>(this->pin_));
}

#ifdef USE_GPIO_HOLD
void ESP32InternalGPIOPin::set_hold(bool hold) const {
  if (!this->get_hold())
    return;
  if (hold) {
    gpio_hold_en(this->get_pin_num());
  } else {
    gpio_hold_dis(this->get_pin_num());
  }
}
#endif

void ESP32InternalGPIOPin::setup() {
#ifdef USE_GPIO_HOLD
  // Hold before gpio_config so the pad keeps its state while the registers change
  this->set_hold(true);
#endif
  gpio_config_t conf{};
  conf.pin_bit_mask = 1ULL << static_cast<uint32_t>(this->pin_);
  conf.mode = flags_to_mode(this->flags_);
  conf.pull_up_en = this->flags_ & gpio::FLAG_PULLUP ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
  conf.pull_down_en = this->flags_ & gpio::FLAG_PULLDOWN ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE;
  conf.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&conf);
#ifdef CONFIG_FREERTOS_USE_TICKLESS_IDLE
  // If auto light sleep is used gpio sleep mode needs to be disabled for the pin
  gpio_sleep_sel_dis(this->get_pin_num());
#endif
  if (this->flags_ & gpio::FLAG_OUTPUT) {
    gpio_set_drive_capability(this->get_pin_num(), this->get_drive_strength());
  }
#ifdef USE_GPIO_HOLD
  // gpio_hold_dis logs an error on input-only pads
  if (GPIO_IS_VALID_OUTPUT_GPIO(this->get_pin_num())) {
    if (!this->get_hold()) {
      // Release a hold left behind by an earlier boot
      gpio_hold_dis(this->get_pin_num());
    } else if (this->flags_ & gpio::FLAG_INPUT) {
      // Inputs apply the config now so reads work; outputs wait for the first write
      refresh_hold(*this);
    }
  }
#endif
}

void ESP32InternalGPIOPin::pin_mode(gpio::Flags flags) {
#if defined(USE_GPIO_LIGHTSLEEP_WAKEUP) && defined(CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP) && \
    (SOC_RTCIO_PIN_COUNT > 0)
  // in case ext1 wakeup was used normal gpio mode needs to be re-enabled
  if (this->wake_enabled_) {
    rtc_gpio_hold_dis(this->get_pin_num());
#ifdef SOC_RTCIO_WAKE_SUPPORTED
    rtc_gpio_deinit(this->get_pin_num());
#endif
  }
#endif
  // can't call gpio_config here because that logs in esp-idf which may cause issues
  gpio_set_direction(this->get_pin_num(), flags_to_mode(flags));
  gpio_pull_mode_t pull_mode = GPIO_FLOATING;
  if ((flags & gpio::FLAG_PULLUP) && (flags & gpio::FLAG_PULLDOWN)) {
    pull_mode = GPIO_PULLUP_PULLDOWN;
  } else if (flags & gpio::FLAG_PULLUP) {
    pull_mode = GPIO_PULLUP_ONLY;
  } else if (flags & gpio::FLAG_PULLDOWN) {
    pull_mode = GPIO_PULLDOWN_ONLY;
  }
  gpio_set_pull_mode(this->get_pin_num(), pull_mode);
#ifdef USE_GPIO_HOLD
  refresh_hold(*this);
#endif
}

bool ESP32InternalGPIOPin::digital_read() {
  return bool(gpio_get_level(this->get_pin_num())) != this->pin_flags_.inverted;
}
void ESP32InternalGPIOPin::digital_write(bool value) {
  gpio_set_level(this->get_pin_num(), value != this->pin_flags_.inverted ? 1 : 0);
#ifdef USE_GPIO_HOLD
  refresh_hold(*this);
#endif
}
void ESP32InternalGPIOPin::detach_interrupt() const {
  gpio_intr_disable(this->get_pin_num());
#ifdef USE_GPIO_LIGHTSLEEP_WAKEUP
#ifdef CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP
  gpio_isr_handler_remove(this->get_pin_num());
  if (can_wake(this->get_pin_num())) {
    const bool was_armed = this->wake_enabled_;
    this->disable_wakeup_();
#if (SOC_RTCIO_PIN_COUNT > 0)
    if (was_armed) {
      // in case ext1 wakeup was used normal gpio mode needs to be re-enabled
      rtc_gpio_hold_dis(this->get_pin_num());
#ifdef SOC_RTCIO_WAKE_SUPPORTED
      rtc_gpio_deinit(this->get_pin_num());
#endif
#ifdef USE_GPIO_HOLD
      this->set_hold(true);
#endif
    }
#endif
  }
  if (this->isr_func_arg_ != nullptr) {
    unlink_wakeup_arg(this->isr_func_arg_);
  }
#else
  gpio_isr_handler_remove(this->get_pin_num());
  gpio_wakeup_disable(this->get_pin_num());
  gpio_sleep_sel_dis(this->get_pin_num());
#endif
#endif
}

}  // namespace esp32

using namespace esp32;

// NOLINTBEGIN(clang-analyzer-core.FixedAddressDereference) -- some gpio_hal functions use MMIO at fixed addresses
// internally
bool IRAM_ATTR ISRInternalGPIOPin::digital_read() {
  auto *pin = static_cast<ESP32InternalGPIOPin *>(this->arg_);
  return bool(gpio_hal_get_level(&GPIO_HAL, pin->get_pin_num())) != pin->pin_flags_.inverted;
}

void IRAM_ATTR ISRInternalGPIOPin::digital_write(bool value) {
  auto *pin = static_cast<ESP32InternalGPIOPin *>(this->arg_);
  gpio_hal_set_level(&GPIO_HAL, pin->get_pin_num(), value != pin->pin_flags_.inverted);
#ifdef USE_GPIO_HOLD
  isr_refresh_hold(pin->get_pin_num(), pin->pin_flags_.rtc_io, pin->flags_ & gpio::FLAG_HOLD);
#endif
}

void IRAM_ATTR ISRInternalGPIOPin::clear_interrupt() {
  // not supported
}

void IRAM_ATTR ISRInternalGPIOPin::pin_mode(gpio::Flags flags) {
  auto *pin = static_cast<ESP32InternalGPIOPin *>(this->arg_);
  const gpio_num_t num = pin->get_pin_num();
#if defined(USE_GPIO_LIGHTSLEEP_WAKEUP) && defined(CONFIG_PM_POWER_DOWN_PERIPHERAL_IN_LIGHT_SLEEP) && \
    (SOC_RTCIO_PIN_COUNT > 0)
  // in case ext1 wakeup was used normal gpio mode needs to be re-enabled
  if (pin->wake_enabled_) {
    const uint8_t rtc_io = pin->pin_flags_.rtc_io;
    rtcio_hal_hold_disable(rtc_io - 1);
#ifdef SOC_RTCIO_WAKE_SUPPORTED
    rtcio_hal_function_select(rtc_io - 1, RTCIO_LL_FUNC_DIGITAL);
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
    // Disable any configuration of the RTC IO that may affect the GPIO behavior
    rtcio_ll_output_mode_set(rtc_io - 1, RTCIO_LL_OUTPUT_NORMAL);
    rtcio_hal_output_disable(rtc_io - 1);
    rtcio_hal_input_disable(rtc_io - 1);
#endif
    // Note: ext1 wakeup enables the RTC/LP IO clock without registering it, but we
    // cannot disable it here from ISR context. Any other caller of rtc_gpio_deinit
    // would disable it if it is not needed anymore.
#endif
  }
#endif

  gpio::Flags diff = (gpio::Flags) (flags ^ pin->isr_flags_);
  if (diff & gpio::FLAG_OUTPUT) {
    if (flags & gpio::FLAG_OUTPUT) {
      gpio_hal_output_enable(&GPIO_HAL, num);
      if (flags & gpio::FLAG_OPEN_DRAIN)
        gpio_hal_od_enable(&GPIO_HAL, num);
    } else {
      gpio_hal_output_disable(&GPIO_HAL, num);
    }
  }
  if (diff & gpio::FLAG_INPUT) {
    if (flags & gpio::FLAG_INPUT) {
      gpio_hal_input_enable(&GPIO_HAL, num);
#ifdef USE_ESP32_VARIANT_ESP32
      // Only ESP32 uses the RTC registers for pullup/pulldown
      if (const uint8_t rtc_io = pin->pin_flags_.rtc_io; rtc_io != 0) {
        if (flags & gpio::FLAG_PULLUP) {
          rtcio_hal_pullup_enable(rtc_io - 1);
        } else {
          rtcio_hal_pullup_disable(rtc_io - 1);
        }
        if (flags & gpio::FLAG_PULLDOWN) {
          rtcio_hal_pulldown_enable(rtc_io - 1);
        } else {
          rtcio_hal_pulldown_disable(rtc_io - 1);
        }
      } else
#endif
      {
        if (flags & gpio::FLAG_PULLUP) {
          gpio_hal_pullup_en(&GPIO_HAL, num);
        } else {
          gpio_hal_pullup_dis(&GPIO_HAL, num);
        }
        if (flags & gpio::FLAG_PULLDOWN) {
          gpio_hal_pulldown_en(&GPIO_HAL, num);
        } else {
          gpio_hal_pulldown_dis(&GPIO_HAL, num);
        }
      }
    } else {
      gpio_hal_input_disable(&GPIO_HAL, num);
    }
  }
#ifdef USE_GPIO_HOLD
  isr_refresh_hold(num, pin->pin_flags_.rtc_io, pin->flags_ & gpio::FLAG_HOLD);
#endif
  pin->isr_flags_ = flags;
}
// NOLINTEND(clang-analyzer-core.FixedAddressDereference)

}  // namespace esphome

#endif  // USE_ESP32
