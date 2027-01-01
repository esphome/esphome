#include "adrc_loop.h"

#include <cmath>

#include "esphome/core/log.h"

namespace esphome::adrc_loop {

ESPHOME_LOG_TAG(TAG, "control_loop");  // one tag for all lines of a loop

void ADRCLoop::dump_method_config() {
  const ADRC &adrc = this->adrc_;
  ESP_LOGCONFIG(TAG,
                "  ADRC: gain %g units/s at full output (without sign), response time %g s, observer factor %g, "
                "delay %g s (whole update intervals)",
                std::fabs(adrc.get_b0()), 1.0f / adrc.get_wc(), adrc.get_wo() / adrc.get_wc(),
                static_cast<float>(adrc.get_input_delay()) * static_cast<float>(this->get_update_interval()) / 1000.0f);
}

}  // namespace esphome::adrc_loop
