#include "pid_loop.h"

#include <cmath>

#include "esphome/core/log.h"

namespace esphome::pid_loop {

ESPHOME_LOG_TAG(TAG, "control_loop");  // one tag for all lines of a loop

void PIDLoop::dump_method_config() {
  const PID &pid = this->pid_;
  ESP_LOGCONFIG(TAG,
                "  Output limits: %.1f%% .. %.1f%%\n"
                "  PID (without sign): kp %g, ki %g /s, kd %g s, derivative filter %g s, tracking time %g s",
                pid.get_output_min() * 100.0f, pid.get_output_max() * 100.0f, std::fabs(pid.get_kp()),
                std::fabs(pid.get_ki()), std::fabs(pid.get_kd()), pid.get_derivative_filter(), pid.get_tracking_time());
}

}  // namespace esphome::pid_loop
