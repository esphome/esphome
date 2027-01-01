#include "pid_loop.h"

#include <cmath>

#include "esphome/core/log.h"

namespace esphome::pid_loop {

ESPHOME_LOG_TAG(TAG, "control_loop");  // one tag for all lines of a loop

void PIDLoop::dump_method_config() {
  const PID &pid = this->pid_;
  ESP_LOGCONFIG(TAG, "  PID (without sign): kp %g, ki %g /s, kd %g s, derivative filter %g s, tracking time %g s",
                std::fabs(pid.get_kp()), std::fabs(pid.get_ki()), std::fabs(pid.get_kd()), pid.get_derivative_filter(),
                pid.get_tracking_time());
}

}  // namespace esphome::pid_loop
