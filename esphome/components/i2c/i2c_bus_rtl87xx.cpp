#include "i2c_bus_rtl87xx.h"

#if defined(USE_LIBRETINY_VARIANT_RTL8720C) && !defined(CLANG_TIDY)

#include <algorithm>
#include <cinttypes>

// ArduinoPrivate.h = Arduino.h + the SDK's mbed HAL, with the core's fixes for
// type-name collisions between the two (e.g. PinMode).
#include <ArduinoPrivate.h>
#include <i2c_ex_api.h>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::i2c {

ESPHOME_LOG_TAG(TAG, "i2c");

// Indexed by RecoveryCode
PROGMEM_STRING_TABLE(RecoveryStrings, "failed, SCL is held low on the bus", "failed, SDA is held low on the bus",
                     "bus successfully recovered");

namespace {

// The RTL8720C mbed I2C frequency is passed in kHz (hz / 1000).
static constexpr uint32_t MIN_FREQUENCY = 1000;
// Default time to wait for one controller/FIFO state change.
static constexpr uint32_t DEFAULT_TIMEOUT_US = 100000;
// Scan probes must fail fast when a broken bus stretches the clock.
static constexpr uint32_t MIN_PROBE_TIMEOUT_US = 5000;
static constexpr uint32_t MAX_PROBE_TIMEOUT_US = 50000;
static constexpr uint32_t CONTROLLER_RECOVERY_DELAY_US = 100;
static constexpr uint32_t POLL_DELAY_US = 1;
// Half of one SCL period while clocking out a stuck bus, about 100 kHz.
static constexpr uint32_t RECOVERY_HALF_PERIOD_US = 5;
// Clock pulses used to free a device that is holding SDA low.
static constexpr uint8_t RECOVERY_CLOCK_PULSES = 9;

WaitResult wait_status(I2C0_Type *reg, uint32_t mask, uint32_t value, uint32_t timeout_us) {
  const uint32_t start = micros();
  while (true) {
    if ((reg->raw_intr_stat & BIT_RAW_TX_ABRT) != 0) {
      return WaitResult::WAIT_RESULT_ABORT;
    }
    if ((reg->sts & mask) == value) {
      return WaitResult::WAIT_RESULT_OK;
    }
    if (static_cast<uint32_t>(micros() - start) > timeout_us) {
      return WaitResult::WAIT_RESULT_TIMEOUT;
    }
    delayMicroseconds(POLL_DELAY_US);
  }
}

WaitResult wait_raw_intr(I2C0_Type *reg, uint32_t bit, uint32_t timeout_us) {
  const uint32_t start = micros();
  while (true) {
    const uint32_t raw = reg->raw_intr_stat;
    if ((raw & BIT_RAW_TX_ABRT) != 0) {
      return WaitResult::WAIT_RESULT_ABORT;
    }
    if ((raw & bit) != 0) {
      return WaitResult::WAIT_RESULT_OK;
    }
    if (static_cast<uint32_t>(micros() - start) > timeout_us) {
      return WaitResult::WAIT_RESULT_TIMEOUT;
    }
    delayMicroseconds(POLL_DELAY_US);
  }
}

void clear_interrupts(I2C0_Type *reg) {
  (void) reg->clr_intr;
  (void) reg->clr_tx_abrt;
  (void) reg->clr_stp_det;
}

ErrorCode abort_error(I2C0_Type *reg) {
  const uint32_t src = reg->tx_abrt_src;
  if ((src & (BIT_ABRT_ADDR_7BIT_NACK | BIT_ABRT_TXDAT_NACK)) != 0) {
    return ERROR_NOT_ACKNOWLEDGED;
  }
  return ERROR_UNKNOWN;
}

}  // namespace

void RTL87xxI2CBus::setup() {
  if (this->frequency_ < MIN_FREQUENCY) {
    ESP_LOGE(TAG, "Frequency must be at least %" PRIu32 " Hz", MIN_FREQUENCY);
    this->mark_failed();
    return;
  }

  this->recover_();
  // pinMode() claims the pins for GPIO in the pinmux manager, which makes
  // i2c_init() fail to register them for I2C0; release them before init.
  pinModeNone(this->scl_pin_);  // NOLINT
  pinModeNone(this->sda_pin_);  // NOLINT

  this->i2c_ = new i2c_t{};  // NOLINT(cppcoreguidelines-owning-memory)
  i2c_init(this->i2c_, static_cast<PinName>(this->sda_pin_), static_cast<PinName>(this->scl_pin_));
  if (this->i2c_->i2c_adp.init_dat.reg_base == nullptr) {
    ESP_LOGE(TAG, "Invalid I2C pins: SDA PA%u, SCL PA%u", this->sda_pin_, this->scl_pin_);
    this->mark_failed();
    return;
  }

  i2c_frequency(this->i2c_, static_cast<int>(this->frequency_));
  // Repeated starts are controlled per transfer through the data command register.
  if (hal_i2c_mst_restr_ctrl(&this->i2c_->i2c_adp, I2CEnable) != HAL_OK) {
    ESP_LOGW(TAG, "Could not enable I2C repeated start");
  }

  this->initialized_ = true;
  if (this->scan_) {
    ESP_LOGV(TAG, "Scanning bus for active devices");
    this->i2c_scan_();
  }
}

void RTL87xxI2CBus::dump_config() {
  ESP_LOGCONFIG(TAG, "I2C Bus:");
  ESP_LOGCONFIG(TAG,
                "  SDA Pin: PA%u\n"
                "  SCL Pin: PA%u\n"
                "  Frequency: %" PRIu32 " Hz",
                this->sda_pin_, this->scl_pin_, this->frequency_);
  if (this->timeout_ > 0) {
    ESP_LOGCONFIG(TAG, "  Timeout: %" PRIu32 " us", this->timeout_);
  }
  ESP_LOGCONFIG(TAG, "  Recovery: %s", LOG_STR_ARG(RecoveryStrings::get_log_str(this->recovery_result_)));
  this->dump_scan_results_();
}

#ifdef I2C_PORT_FREQUENCY_COUNT
ErrorCode RTL87xxI2CBus::switch_frequency(uint32_t frequency) {
  if (frequency < MIN_FREQUENCY) {
    return ERROR_INVALID_ARGUMENT;
  }
  this->frequency_ = frequency;
  if (this->initialized_) {
    i2c_frequency(this->i2c_, static_cast<int>(frequency));
  }
  return ERROR_OK;
}
#endif

void RTL87xxI2CBus::recover_() {
  delayMicroseconds(RECOVERY_HALF_PERIOD_US);
  pinMode(this->scl_pin_, INPUT_PULLUP);  // NOLINT
  pinMode(this->sda_pin_, INPUT_PULLUP);  // NOLINT
  delayMicroseconds(RECOVERY_HALF_PERIOD_US);

  // With SCL held low the controller cannot start a transfer.
  if (digitalRead(this->scl_pin_) == LOW) {  // NOLINT
    ESP_LOGE(TAG, "Recovery failed: SCL is held LOW on the bus");
    this->recovery_result_ = RECOVERY_FAILED_SCL_LOW;
    return;
  }

  // Spec: "If the data line (SDA) is stuck LOW, send nine clock pulses."
  // Pulse only while SDA is low: a device receiving a write ACKs every ninth pulse.
  for (uint8_t i = 0; i < RECOVERY_CLOCK_PULSES && digitalRead(this->sda_pin_) == LOW; i++) {  // NOLINT
    pinMode(this->scl_pin_, INPUT);                                                            // NOLINT
    digitalWrite(this->scl_pin_, LOW);                                                         // NOLINT
    pinMode(this->scl_pin_, OUTPUT);                                                           // NOLINT
    delayMicroseconds(RECOVERY_HALF_PERIOD_US);

    pinMode(this->scl_pin_, INPUT);         // NOLINT
    pinMode(this->scl_pin_, INPUT_PULLUP);  // NOLINT
    delayMicroseconds(RECOVERY_HALF_PERIOD_US);

    // A device may stretch the clock. Wait for SCL to rise, but not forever.
    uint32_t wait = 250;
    while (wait-- != 0 && digitalRead(this->scl_pin_) == LOW) {  // NOLINT
      App.feed_wdt();
      delayMicroseconds(RECOVERY_HALF_PERIOD_US * 2);
    }
    if (digitalRead(this->scl_pin_) == LOW) {  // NOLINT
      ESP_LOGE(TAG, "Recovery failed: SCL is held LOW during clock pulse cycle");
      this->recovery_result_ = RECOVERY_FAILED_SCL_LOW;
      return;
    }
  }

  // A device still holding SDA after nine pulses cannot be freed here.
  if (digitalRead(this->sda_pin_) == LOW) {  // NOLINT
    ESP_LOGE(TAG, "Recovery failed: SDA is held LOW after clock pulse cycle");
    this->recovery_result_ = RECOVERY_FAILED_SDA_LOW;
    return;
  }

  // Generate a START followed by a STOP so every device returns to idle.
  delayMicroseconds(RECOVERY_HALF_PERIOD_US);
  pinMode(this->sda_pin_, INPUT);     // NOLINT
  digitalWrite(this->sda_pin_, LOW);  // NOLINT
  pinMode(this->sda_pin_, OUTPUT);    // NOLINT
  delayMicroseconds(RECOVERY_HALF_PERIOD_US);
  pinMode(this->sda_pin_, INPUT);         // NOLINT
  pinMode(this->sda_pin_, INPUT_PULLUP);  // NOLINT

  this->recovery_result_ = RECOVERY_COMPLETED;
}

uint32_t RTL87xxI2CBus::transfer_timeout_us_() const {
  return this->timeout_ > 0 ? this->timeout_ : DEFAULT_TIMEOUT_US;
}

uint32_t RTL87xxI2CBus::probe_timeout_us_() const {
  if (this->timeout_ > 0) {
    return std::min(this->timeout_, MAX_PROBE_TIMEOUT_US);
  }
  // One address byte takes 9 SCL periods. Leave room for clock stretching.
  const uint32_t byte_time_us = 20000000UL / this->frequency_;
  return std::clamp(std::max(MIN_PROBE_TIMEOUT_US, byte_time_us), MIN_PROBE_TIMEOUT_US, MAX_PROBE_TIMEOUT_US);
}

void RTL87xxI2CBus::recover_controller_() {
  I2C0_Type *reg = this->i2c_->i2c_adp.init_dat.reg_base;
  clear_interrupts(reg);
  // The controller needs time to leave the abort trap state before it is disabled.
  delayMicroseconds(CONTROLLER_RECOVERY_DELAY_US);
  i2c_enable_control(this->i2c_, 0);
  i2c_enable_control(this->i2c_, 1);
}

ErrorCode RTL87xxI2CBus::finish_wait_(WaitResult result) {
  if (result == WaitResult::WAIT_RESULT_OK) {
    return ERROR_OK;
  }
  I2C0_Type *reg = this->i2c_->i2c_adp.init_dat.reg_base;
  const ErrorCode err = result == WaitResult::WAIT_RESULT_ABORT ? abort_error(reg) : ERROR_TIMEOUT;
  this->recover_controller_();
  return err;
}

ErrorCode RTL87xxI2CBus::probe_(uint8_t address, uint32_t timeout_us) {
  hal_i2c_adapter_t *adapter = &this->i2c_->i2c_adp;
  I2C0_Type *reg = adapter->init_dat.reg_base;
  adapter->tx_dat.addr = address;
  adapter->rx_dat.addr = address;
  clear_interrupts(reg);
  hal_i2c_set_tar(adapter, I2CWrite);

  // A zero-length write sends nothing, so use the address-only NULL_DATA command.
  const char address_byte = static_cast<char>(address << 1);
  i2c_mst_null_data(this->i2c_, &address_byte, 1, 1);

  const ErrorCode err = this->finish_wait_(wait_raw_intr(reg, BIT_RAW_STOP_DET, timeout_us));
  if (err == ERROR_OK) {
    clear_interrupts(reg);
  }
  return err;
}

ErrorCode RTL87xxI2CBus::transfer_(uint8_t address, const uint8_t *prefix, size_t prefix_len,
                                   const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                                   size_t read_count) {
  if (!this->initialized_) {
    ESP_LOGD(TAG, "I2C bus not initialized");
    return ERROR_NOT_INITIALIZED;
  }
  if (address > 0x7F) {
    return ERROR_INVALID_ARGUMENT;
  }
  const size_t total_write = prefix_len + write_count;
  if (total_write == 0 && read_count == 0) {
    return this->probe_(address, this->probe_timeout_us_());
  }

  hal_i2c_adapter_t *adapter = &this->i2c_->i2c_adp;
  I2C0_Type *reg = adapter->init_dat.reg_base;
  const uint32_t timeout_us = this->transfer_timeout_us_();

  adapter->tx_dat.addr = address;
  adapter->rx_dat.addr = address;
  clear_interrupts(reg);
  hal_i2c_set_tar(adapter, total_write != 0 ? I2CWrite : I2CRead);

  if (total_write != 0) {
    for (size_t i = 0; i < total_write; i++) {
      const ErrorCode err = this->finish_wait_(wait_status(reg, BIT_IC_TFNF, BIT_IC_TFNF, timeout_us));
      if (err != ERROR_OK) {
        return err;
      }

      const uint8_t data = i < prefix_len ? prefix[i] : write_buffer[i - prefix_len];
      uint32_t command = data;
      if (i + 1 == total_write) {
        // Combined write+read transfers use a repeated start; write-only transfers use a stop.
        command |= read_count != 0 ? BIT_RESTART : BIT_STOP;
      }
      reg->dat_cmd = command;
    }

    const ErrorCode err = this->finish_wait_(wait_status(reg, BIT_IC_TFE, BIT_IC_TFE, timeout_us));
    if (err != ERROR_OK) {
      return err;
    }
  }

  if (read_count != 0) {
    for (size_t i = 0; i < read_count; i++) {
      const bool last = i + 1 == read_count;
      reg->dat_cmd = BIT_CMD | (last ? BIT_STOP : 0);

      const ErrorCode err = this->finish_wait_(wait_status(reg, BIT_IC_RFNE, BIT_IC_RFNE, timeout_us));
      if (err != ERROR_OK) {
        return err;
      }
      read_buffer[i] = static_cast<uint8_t>(reg->dat_cmd);
    }
  }

  const ErrorCode err = this->finish_wait_(wait_raw_intr(reg, BIT_RAW_STOP_DET, timeout_us));
  if (err != ERROR_OK) {
    return err;
  }
  clear_interrupts(reg);
  return ERROR_OK;
}

}  // namespace esphome::i2c

#endif  // USE_LIBRETINY_VARIANT_RTL8720C && !CLANG_TIDY
