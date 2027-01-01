#include "mitsubishi_cn105_number.h"

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
#include "mitsubishi_cn105.h"
#include "esphome/core/log.h"
#include <cmath>

namespace esphome::mitsubishi_cn105 {

ESPHOME_LOG_TAG(TAG, "mitsubishi_cn105.number");

void InstallerNumber::dump_config(const char *tag) {
  number::log_number(tag, "", LOG_STR_LITERAL("Installer Function"), this);
  ESP_LOGCONFIG(tag, "  Function code: %u\n  Recover on write: %s", this->code_, YESNO(this->recover_on_write_));
}

void InstallerNumber::publish_installer_setting() {
  const auto value = this->parent_->installer_setting(this->code_);
  const float next = value.has_value() ? static_cast<float>(*value) : NAN;
  if (this->has_state() && (this->state == next || (std::isnan(this->state) && std::isnan(next))))
    return;
  this->publish_state(next);
}

void InstallerNumber::control(float value) {
  if (!std::isfinite(value) || value < MIN_INSTALLER_SETTING || value > MAX_INSTALLER_SETTING ||
      std::floor(value) != value) {
    ESP_LOGW(TAG, "Function %u: invalid setting value", this->code_);
    return;
  }
  using Result = MitsubishiCN105::InstallerResult;
  const auto result = this->parent_->installer_result();
  if (result == Result::INSTALLER_RESULT_PENDING) {
    ESP_LOGW(TAG, "Function %u: another installer operation is pending", this->code_);
    return;
  }
  const auto current = this->parent_->installer_setting(this->code_);
  const bool recover = this->recover_on_write_ && result == Result::INSTALLER_RESULT_FAILED;
  if (!current.has_value() && !recover) {
    ESP_LOGW(TAG, "Function %u: setting is unavailable", this->code_);
    return;
  }
  if (current.has_value() && *current == value)
    return;
  if (!this->parent_->request_installer_setting(this->code_, static_cast<uint8_t>(value))) {
    ESP_LOGW(TAG, "Function %u: request refused; operation or climate restoration pending, or status not initialized",
             this->code_);
  } else if (recover) {
    ESP_LOGW(TAG, "Function %u: recovering on user write; installer access can stop the indoor unit", this->code_);
  }
  // The hub publishes only after a confirmed transaction, never optimistically.
}

}  // namespace esphome::mitsubishi_cn105
#endif
