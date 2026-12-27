#include "i2c_bus_rtl87xx.h"

#if defined(USE_LIBRETINY_VARIANT_RTL8720C) && !defined(CLANG_TIDY)

#include <algorithm>
#include <cinttypes>

// ArduinoPrivate.h = Arduino.h + the SDK's mbed HAL, with the core's fixes for
// type-name collisions between the two (e.g. PinMode).
#include <ArduinoPrivate.h>
#include <i2c_ex_api.h>
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::i2c {

ESPHOME_LOG_TAG(TAG, "i2c");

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

enum class WaitResult : uint8_t {
  OK,
  ABORT,
  TIMEOUT,
};

WaitResult wait_status_(I2C0_Type *reg, uint32_t mask, uint32_t value, uint32_t timeout_us) {
  const uint32_t start = micros();
  while (true) {
    if ((reg->raw_intr_stat & BIT_RAW_TX_ABRT) != 0) {
      return WaitResult::ABORT;
    }
    if ((reg->sts & mask) == value) {
      return WaitResult::OK;
    }
    if (static_cast<uint32_t>(micros() - start) > timeout_us) {
      return WaitResult::TIMEOUT;
    }
    delayMicroseconds(POLL_DELAY_US);
  }
}

WaitResult wait_raw_intr_(I2C0_Type *reg, uint32_t bit, uint32_t timeout_us) {
  const uint32_t start = micros();
  while (true) {
    const uint32_t raw = reg->raw_intr_stat;
    if ((raw & BIT_RAW_TX_ABRT) != 0) {
      return WaitResult::ABORT;
    }
    if ((raw & bit) != 0) {
      return WaitResult::OK;
    }
    if (static_cast<uint32_t>(micros() - start) > timeout_us) {
      return WaitResult::TIMEOUT;
    }
    delayMicroseconds(POLL_DELAY_US);
  }
}

void clear_interrupts_(I2C0_Type *reg) {
  (void) reg->clr_intr;
  (void) reg->clr_tx_abrt;
  (void) reg->clr_stp_det;
}

ErrorCode abort_error_(I2C0_Type *reg) {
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
  clear_interrupts_(reg);
  // The controller needs time to leave the abort trap state before it is disabled.
  delayMicroseconds(CONTROLLER_RECOVERY_DELAY_US);
  i2c_enable_control(this->i2c_, 0);
  i2c_enable_control(this->i2c_, 1);
}

ErrorCode RTL87xxI2CBus::map_abort_() {
  I2C0_Type *reg = this->i2c_->i2c_adp.init_dat.reg_base;
  const ErrorCode err = abort_error_(reg);
  this->recover_controller_();
  return err;
}

ErrorCode RTL87xxI2CBus::probe_(uint8_t address, uint32_t timeout_us) {
  hal_i2c_adapter_t *adapter = &this->i2c_->i2c_adp;
  I2C0_Type *reg = adapter->init_dat.reg_base;
  adapter->tx_dat.addr = address;
  adapter->rx_dat.addr = address;
  clear_interrupts_(reg);
  hal_i2c_set_tar(adapter, I2CWrite);

  // A zero-length write sends nothing, so use the address-only NULL_DATA command.
  const char address_byte = static_cast<char>(address << 1);
  i2c_mst_null_data(this->i2c_, &address_byte, 1, 1);

  const WaitResult result = wait_raw_intr_(reg, BIT_RAW_STOP_DET, timeout_us);
  switch (result) {
    case WaitResult::OK:
      clear_interrupts_(reg);
      return ERROR_OK;
    case WaitResult::ABORT:
      return this->map_abort_();
    case WaitResult::TIMEOUT:
      this->recover_controller_();
      return ERROR_TIMEOUT;
  }
  return ERROR_UNKNOWN;
}

ErrorCode RTL87xxI2CBus::write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count,
                                     uint8_t *read_buffer, size_t read_count) {
  if (!this->initialized_) {
    ESP_LOGD(TAG, "I2C bus not initialized");
    return ERROR_NOT_INITIALIZED;
  }
  if (address > 0x7F) {
    return ERROR_INVALID_ARGUMENT;
  }
  if (write_count == 0 && read_count == 0) {
    return this->probe_(address, this->probe_timeout_us_());
  }

  hal_i2c_adapter_t *adapter = &this->i2c_->i2c_adp;
  I2C0_Type *reg = adapter->init_dat.reg_base;
  const uint32_t timeout_us = this->transfer_timeout_us_();

  adapter->tx_dat.addr = address;
  adapter->rx_dat.addr = address;
  clear_interrupts_(reg);
  hal_i2c_set_tar(adapter, write_count != 0 ? I2CWrite : I2CRead);

  if (write_count != 0) {
    for (size_t i = 0; i < write_count; i++) {
      const WaitResult fifo_result = wait_status_(reg, BIT_IC_TFNF, BIT_IC_TFNF, timeout_us);
      if (fifo_result == WaitResult::ABORT) {
        return this->map_abort_();
      }
      if (fifo_result == WaitResult::TIMEOUT) {
        this->recover_controller_();
        return ERROR_TIMEOUT;
      }

      uint32_t command = write_buffer[i];
      if (i + 1 == write_count) {
        // Combined write+read transfers use a repeated start; write-only transfers use a stop.
        command |= read_count != 0 ? BIT_RESTART : BIT_STOP;
      }
      reg->dat_cmd = command;
    }

    const WaitResult empty_result = wait_status_(reg, BIT_IC_TFE, BIT_IC_TFE, timeout_us);
    if (empty_result == WaitResult::ABORT) {
      return this->map_abort_();
    }
    if (empty_result == WaitResult::TIMEOUT) {
      this->recover_controller_();
      return ERROR_TIMEOUT;
    }
  }

  if (read_count != 0) {
    for (size_t i = 0; i < read_count; i++) {
      const bool last = i + 1 == read_count;
      reg->dat_cmd = BIT_CMD | (last ? BIT_STOP : 0);

      const WaitResult fifo_result = wait_status_(reg, BIT_IC_RFNE, BIT_IC_RFNE, timeout_us);
      if (fifo_result == WaitResult::ABORT) {
        return this->map_abort_();
      }
      if (fifo_result == WaitResult::TIMEOUT) {
        this->recover_controller_();
        return ERROR_TIMEOUT;
      }
      read_buffer[i] = static_cast<uint8_t>(reg->dat_cmd);
    }
  }

  const WaitResult stop_result = wait_raw_intr_(reg, BIT_RAW_STOP_DET, timeout_us);
  if (stop_result == WaitResult::ABORT) {
    return this->map_abort_();
  }
  if (stop_result == WaitResult::TIMEOUT) {
    this->recover_controller_();
    return ERROR_TIMEOUT;
  }
  clear_interrupts_(reg);
  return ERROR_OK;
}

}  // namespace esphome::i2c

#endif  // USE_LIBRETINY_VARIANT_RTL8720C && !CLANG_TIDY
