#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"

#ifdef USE_TPS65185_TEMPERATURE
#include "esphome/components/sensor/sensor.h"
#endif

namespace esphome::tps65185 {

// What a display driver sees of the panel supply
enum class PowerState : uint8_t {
  // Power is not requested; the rails may still be discharging for up to 181 ms
  POWER_STATE_OFF,
  POWER_STATE_STARTING,
  // Checked once at power up; a rail fault while the power stays on is not seen
  POWER_STATE_GOOD,
  // The last power-up failed, or the chip did not answer at setup; cleared by the next request_power(true)
  POWER_STATE_FAILED,
};

enum class ChipState : uint8_t {
  CHIP_STATE_SLEEP,          // WAKEUP low, registers reset
  CHIP_STATE_WAKING,         // WAKEUP high, waiting until I2C is accepted
  CHIP_STATE_STANDBY,        // I2C works, rails off
  CHIP_STATE_POWERING_DOWN,  // PWRUP low, the power-down sequence running
  CHIP_STATE_POWERING_UP,    // PWRUP high, waiting for the panel rails
  CHIP_STATE_CHECKING,       // rails enabled, waiting for every PG bit
  CHIP_STATE_ACTIVE,         // all rails in regulation
};

enum class TemperatureRead : uint8_t {
  TEMPERATURE_READ_NONE,
  TEMPERATURE_READ_REQUESTED,
  TEMPERATURE_READ_CONVERTING,
};

class TPS65185 final : public Component, public i2c::I2CDevice {
 public:
  TPS65185(GPIOPin *wakeup_pin, GPIOPin *pwrup_pin, GPIOPin *vcom_ctrl_pin, uint16_t vcom)
      : wakeup_pin_(wakeup_pin), pwrup_pin_(pwrup_pin), vcom_ctrl_pin_(vcom_ctrl_pin), vcom_(vcom) {}
  void set_power_good_pin(GPIOPin *pin) { this->power_good_pin_ = pin; }
#ifdef USE_TPS65185_TEMPERATURE
  SUB_SENSOR(temperature)
  // Starts a thermistor reading, waking the chip if it is asleep
  void request_temperature();
#endif

  void setup() override;
  void loop() override;
  void dump_config() override;
  // Keeps the rails going while the display finishes an update in its own teardown
  bool teardown() override;
  // Runs after teardown, so the display has finished with the rails; the chip discharges them before it sleeps
  void on_powerdown() override;

  // Turns the panel rails on or off. The rails come up over several loop passes; poll get_power_state().
  void request_power(bool on);
  PowerState get_power_state() const;

 protected:
  bool power_good_();
  bool write_vcom_();
  void power_down_();
  void power_fault_();
  void sleep_();
  void start_work_();
  // True while a thermistor conversion holds the chip awake
  bool handle_temperature_(uint32_t now);
  // Ends a pending thermistor reading with NAN
  void fail_temperature_();

  GPIOPin *wakeup_pin_;
  GPIOPin *pwrup_pin_;
  GPIOPin *vcom_ctrl_pin_;
  GPIOPin *power_good_pin_{nullptr};
  uint32_t state_start_{0};
  uint16_t vcom_;  // magnitude in 10 mV steps
  uint8_t revision_{0};
  ChipState state_{ChipState::CHIP_STATE_SLEEP};
  TemperatureRead temperature_read_{TemperatureRead::TEMPERATURE_READ_NONE};
  bool power_requested_{false};
  bool power_failed_{false};
  bool tearing_down_{false};
  HighFrequencyLoopRequester high_freq_;
};

#ifdef USE_TPS65185_TEMPERATURE
class TPS65185TemperatureSensor final : public sensor::Sensor, public PollingComponent, public Parented<TPS65185> {
 public:
  void update() override { this->parent_->request_temperature(); }
  void dump_config() override;
};
#endif

}  // namespace esphome::tps65185
