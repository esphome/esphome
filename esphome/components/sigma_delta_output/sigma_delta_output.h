#pragma once
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/output/float_output.h"

namespace esphome::sigma_delta_output {

class SigmaDeltaOutput final : public PollingComponent, public output::FloatOutput {
 public:
#ifdef USE_SIGMA_DELTA_OUTPUT_STATE_CALLBACK
  /// Called with the new output state each time it switches
  template<typename F> void add_on_state_callback(F &&callback) {
    this->state_callback_.add(std::forward<F>(callback));
  }
#endif

  void set_pin(GPIOPin *pin) { this->pin_ = pin; };
  void write_state(float state) override { this->state_ = state; }
  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  GPIOPin *pin_{nullptr};

#ifdef USE_SIGMA_DELTA_OUTPUT_STATE_CALLBACK
  LazyCallbackManager<void(bool)> state_callback_;
#endif

  float accum_{0};
  float state_{0.};
  bool value_{false};
};
}  // namespace esphome::sigma_delta_output
