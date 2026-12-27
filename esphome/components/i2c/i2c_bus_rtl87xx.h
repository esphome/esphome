#pragma once

#ifdef USE_LIBRETINY_VARIANT_RTL8720C

#include "esphome/core/component.h"
#include "i2c_bus.h"

struct i2c_s;

namespace esphome::i2c {

/// Hardware I2C controller driver for the RTL8720C (AmebaZ2).
/// The RTL8720C has one I2C controller (I2C0) with fixed pin pairs:
/// SCL PA2/SDA PA3, SCL PA11/SDA PA12, SCL PA15/SDA PA16, or SCL PA19/SDA PA20.
class RTL87xxI2CBus final : public InternalI2CBus, public Component {
 public:
  void setup() override;
  void dump_config() override;
  ErrorCode write_readv(uint8_t address, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                        size_t read_count) override;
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
  ErrorCode probe_(uint8_t address, uint32_t timeout_us);
  ErrorCode map_abort_();
  void recover_controller_();
  uint32_t transfer_timeout_us_() const;
  uint32_t probe_timeout_us_() const;

  i2c_s *i2c_{nullptr};
  uint8_t sda_pin_{0};
  uint8_t scl_pin_{0};
  uint32_t frequency_{100000};
  uint32_t timeout_{0};
  bool initialized_{false};
};

}  // namespace esphome::i2c

#endif  // USE_LIBRETINY_VARIANT_RTL8720C
