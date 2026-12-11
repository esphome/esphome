#pragma once
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/output/float_output.h"

namespace esphome::slow_pwm {

class SlowPWMOutput final : public output::FloatOutput, public Component {
 public:
  void set_pin(GPIOPin *pin) { pin_ = pin; };
  void set_period(unsigned int period) { period_ = period; };
  void set_restart_cycle_on_state_change(bool restart_cycle_on_state_change) {
    restart_cycle_on_state_change_ = restart_cycle_on_state_change;
  }
  void restart_cycle() { this->period_start_time_ = millis(); }

  /// Initialize pin
  void setup() override;
  void dump_config() override;
  /// HARDWARE setup_priority
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

#ifdef USE_SLOW_PWM_STATE_CALLBACK
  /// Called with the new output state each time it switches
  template<typename F> void add_on_state_callback(F &&callback) {
    this->state_callback_.add(std::forward<F>(callback));
  }
#endif

 protected:
  void loop() override;
  void write_state(float state) override;
  /// turn on/off the configured output
  void set_output_state_(bool state);

  GPIOPin *pin_{nullptr};
#ifdef USE_SLOW_PWM_STATE_CALLBACK
  LazyCallbackManager<void(bool)> state_callback_;
#endif
  float state_{0};
  unsigned int period_start_time_{0};
  unsigned int period_;
  bool current_state_{false};
  bool restart_cycle_on_state_change_;
};

}  // namespace esphome::slow_pwm
