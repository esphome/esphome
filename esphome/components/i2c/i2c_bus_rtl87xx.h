#pragma once

#ifdef USE_LIBRETINY_VARIANT_RTL8720C

#include "esphome/core/component.h"
#include "i2c_bus.h"

struct i2c_s;

namespace esphome::i2c {

enum RecoveryCode {
  RECOVERY_FAILED_SCL_LOW,
  RECOVERY_FAILED_SDA_LOW,
  RECOVERY_COMPLETED,
};

enum class WaitResult : uint8_t {
  WAIT_RESULT_OK,
  WAIT_RESULT_ABORT,
  WAIT_RESULT_TIMEOUT,
};

/// Hardware I2C controller driver for the RTL8720C (AmebaZ2).
/// The RTL8720C has one I2C controller (I2C0) with fixed pin pairs:
/// SCL PA2/SDA PA3, SCL PA11/SDA PA12, SCL PA15/SDA PA16, or SCL PA19/SDA PA20.
class RTL87xxI2CBus final : public InternalI2CBus, public Component {
 public:
  void setup() override;
  void dump_config() override;
  ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                        size_t read_count) override {
    return this->transfer_(address, nullptr, 0, write_buffer, write_count, read_buffer, read_count);
  }
  ErrorCode write_prefixed(uint8_t address, const uint8_t *prefix, size_t prefix_len, const uint8_t *data,
                           size_t len) override {
    return this->transfer_(address, prefix, prefix_len, data, len, nullptr, 0);
  }
  float get_setup_priority() const override { return setup_priority::BUS; }

  void set_scan(bool scan) { this->scan_ = scan; }
  void set_sda_pin(uint8_t sda_pin) { this->sda_pin_ = sda_pin; }
  void set_scl_pin(uint8_t scl_pin) { this->scl_pin_ = scl_pin; }
  void set_frequency(uint32_t frequency) { this->frequency_ = frequency; }
  void set_timeout(uint32_t timeout) { this->timeout_ = timeout; }
  int get_port() const override { return 0; }
#ifdef I2C_PORT_FREQUENCY_COUNT
  ErrorCode switch_frequency(uint32_t frequency) override;
  uint32_t get_frequency() const override { return this->frequency_; }
#endif

 protected:
  /// Writes `prefix` then `write_buffer` in one transaction, then reads
  ErrorCode transfer_(uint8_t address, const uint8_t *prefix, size_t prefix_len, const uint8_t *write_buffer,
                      size_t write_count, uint8_t *read_buffer, size_t read_count);
  ErrorCode probe_(uint8_t address, uint32_t timeout_us);
  ErrorCode finish_wait_(WaitResult result);
  void recover_();
  void recover_controller_();
  uint32_t transfer_timeout_us_() const;
  uint32_t probe_timeout_us_() const;

  i2c_s *i2c_{nullptr};
  uint32_t frequency_{100000};
  uint32_t timeout_{0};
  uint8_t sda_pin_{0};
  uint8_t scl_pin_{0};
  RecoveryCode recovery_result_{RECOVERY_FAILED_SCL_LOW};
  bool initialized_{false};
};

}  // namespace esphome::i2c

#endif  // USE_LIBRETINY_VARIANT_RTL8720C
