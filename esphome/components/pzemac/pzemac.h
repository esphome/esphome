#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/modbus/modbus.h"

#include <span>

namespace esphome::pzemac {

class PZEMAC final : public PollingComponent, public modbus::ModbusClientDevice {
 public:
  SUB_SENSOR(voltage)
  SUB_SENSOR(current)
  SUB_SENSOR(power)
  SUB_SENSOR(energy)
  SUB_SENSOR(frequency)
  SUB_SENSOR(power_factor)

  void set_zero_on_timeout(bool zero_on_timeout) { this->zero_on_timeout_ = zero_on_timeout; }

  void setup() override;
  void update() override;

  void on_read_input_registers(uint16_t start_address, std::span<const uint16_t> registers,
                               modbus::ResponseStatus status) override;
  bool on_no_response(std::span<const uint8_t> request_pdu) override;
  void on_custom_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu,
                          modbus::ResponseStatus status) override;

  void dump_config() override;
  void reset_energy();

 protected:
  void note_measurement_reply_();
  bool warn_read_failure_(const LogString *message);

  static constexpr uint32_t WARNING_INTERVAL_MS = 5000;

  const LogString *last_warning_message_{nullptr};
  uint32_t last_reply_time_{0};
  RateLimiter<WARNING_INTERVAL_MS> warning_limiter_;
  bool zero_on_timeout_{false};
  bool timeout_published_{false};
};

}  // namespace esphome::pzemac
