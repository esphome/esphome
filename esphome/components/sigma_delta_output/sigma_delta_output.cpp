#include "sigma_delta_output.h"
#include "esphome/core/log.h"

namespace esphome::sigma_delta_output {

ESPHOME_LOG_TAG(TAG, "output.sigma_delta");

void SigmaDeltaOutput::setup() {
  if (this->pin_)
    this->pin_->setup();
}

void SigmaDeltaOutput::dump_config() {
  ESP_LOGCONFIG(TAG, "Sigma Delta Output:");
  LOG_PIN("  Pin: ", this->pin_);
  LOG_UPDATE_INTERVAL(this);
  LOG_FLOAT_OUTPUT(this);
}

void SigmaDeltaOutput::update() {
  this->accum_ += this->state_;
  const bool next_value = this->accum_ > 0;

  if (next_value) {
    this->accum_ -= 1.;
  }

  if (next_value != this->value_) {
    this->value_ = next_value;
    if (this->pin_) {
      this->pin_->digital_write(next_value);
    }
#ifdef USE_SIGMA_DELTA_OUTPUT_STATE_CALLBACK
    this->state_callback_.call(next_value);
#endif
  }
}

}  // namespace esphome::sigma_delta_output
