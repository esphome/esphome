#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/pulse_counter/pulse_counter_sensor.h"

#include <cinttypes>

namespace esphome::hlw8012 {

enum HLW8012InitialMode { HLW8012_INITIAL_MODE_CURRENT = 0, HLW8012_INITIAL_MODE_VOLTAGE };

class HLW8012Component final : public PollingComponent {
  SUB_SENSORS((voltage, "Voltage"), (current, "Current"), (power, "Power"), (energy, "Energy"))

 public:
  /// Power (W), current (A) and voltage (V) per Hz of the CF/CF1 outputs, worked out in codegen.
  HLW8012Component(float power_multiplier, float current_multiplier, float voltage_multiplier)
      : power_multiplier_(power_multiplier),
        current_multiplier_(current_multiplier),
        voltage_multiplier_(voltage_multiplier) {}

  void setup() override;
  void dump_config() override;
  void update() override;

  void set_initial_mode(HLW8012InitialMode initial_mode) {
    current_mode_ = initial_mode == HLW8012_INITIAL_MODE_CURRENT;
  }
  void set_change_mode_every(uint32_t change_mode_every) { change_mode_every_ = change_mode_every; }
  void set_sel_pin(GPIOPin *sel_pin) { sel_pin_ = sel_pin; }
  void set_cf_pin(InternalGPIOPin *cf_pin) { cf_pin_ = cf_pin; }
  void set_cf1_pin(InternalGPIOPin *cf1_pin) { cf1_pin_ = cf1_pin; }

 protected:
#ifdef HAS_PCNT
  using Storage = pulse_counter::HwPulseCounterStorage;
#else
  using Storage = pulse_counter::BasicPulseCounterStorage;
#endif

  uint32_t nth_value_{0};
  bool current_mode_{false};
  uint32_t change_mode_at_{0};
  uint32_t change_mode_every_{8};
  uint64_t cf_total_pulses_{0};
  GPIOPin *sel_pin_;
  InternalGPIOPin *cf_pin_;
  Storage cf_store_;
  InternalGPIOPin *cf1_pin_;
  Storage cf1_store_;

  float power_multiplier_;
  float current_multiplier_;
  float voltage_multiplier_;
};

}  // namespace esphome::hlw8012
