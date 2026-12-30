#include "mitsubishi_cn105_component.h"

#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::mitsubishi_cn105 {

ESPHOME_LOG_TAG(TAG, "mitsubishi_cn105");

void MitsubishiCN105Component::dump_config() {
  ESP_LOGCONFIG(TAG, "Mitsubishi CN105:");
  if (this->hp_.is_telemetry_polling_enabled()) {
    ESP_LOGCONFIG(TAG, "  Telemetry polling min interval: %" PRIu32 " ms",
                  this->hp_.get_telemetry_request_min_interval());
  } else {
    ESP_LOGCONFIG(TAG, "  Telemetry polling: DISABLED");
  }
  ESP_LOGCONFIG(TAG,
                "  Update interval: %" PRIu32 " ms\n"
                "  UART: baud_rate=%" PRIu32 " data_bits=%u parity=%s stop_bits=%u",
                this->hp_.get_update_interval(), this->parent_->get_baud_rate(), this->parent_->get_data_bits(),
                LOG_STR_ARG(parity_to_str(this->parent_->get_parity())), this->parent_->get_stop_bits());
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  if (this->dump_publisher_ != nullptr)
    this->dump_publisher_(TAG);
#endif
}

void MitsubishiCN105Component::setup() { this->hp_.initialize(); }

void MitsubishiCN105Component::loop() {
  if (this->hp_.update()) {
    // Encoding A only supports whole °C values and cannot represent native °F setpoints accurately.
    // See https://github.com/esphome/esphome/pull/15488#issuecomment-5268304343
    if (this->temperature_mapping_.get_use_fahrenheit() && !this->hp_.is_temperature_encoding_b()) {
      ESP_LOGE(TAG, "Unit reports encoding A, which cannot accurately convert °F setpoints; disable 'use_fahrenheit'");
      this->mark_failed();
      return;
    }
    this->notify_status_listeners_();
  }
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  this->update_installer_numbers_();
#endif
}

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
void MitsubishiCN105Component::query_installer_settings() {
  if (!this->hp_.request_installer_settings()) {
    ESP_LOGW(TAG, "Installer query refused: operation or climate restoration pending, or status not initialized");
  }
}

void MitsubishiCN105Component::update_installer_numbers_() {
  if (this->installer_publisher_ == nullptr)
    return;
  using Result = MitsubishiCN105::InstallerResult;
  // Defer initial discovery until the driver accepts a transaction.
  if (this->installer_discovery_attempts_ < INSTALLER_DISCOVERY_MAX_ATTEMPTS &&
      (this->installer_discovery_attempts_ == 0 ||
       get_loop_time_ms() - this->installer_discovery_request_ms_ >= INSTALLER_DISCOVERY_RETRY_MS) &&
      this->hp_.request_installer_settings()) {
    this->installer_discovery_attempts_++;
    this->installer_discovery_request_ms_ = get_loop_time_ms();
  }
  const auto result = this->hp_.installer_result();
  const bool warn = result == Result::INSTALLER_RESULT_FAILED || result == Result::INSTALLER_RESULT_REFUSED ||
                    this->hp_.installer_restore_failed();
  if (warn && !this->status_has_warning()) {
    this->status_set_warning();
  } else if (!warn && result != Result::INSTALLER_RESULT_PENDING && this->status_has_warning()) {
    this->status_clear_warning();
  }
  if (result == this->last_installer_result_)
    return;
  this->last_installer_result_ = result;
  const bool has_pages = result == Result::INSTALLER_RESULT_READ || result == Result::INSTALLER_RESULT_VERIFIED ||
                         result == Result::INSTALLER_RESULT_REFUSED;
  if (has_pages)
    this->installer_discovery_attempts_ = INSTALLER_DISCOVERY_MAX_ATTEMPTS;
  if (has_pages || result == Result::INSTALLER_RESULT_FAILED)
    this->installer_publisher_();
}
#endif

void VaneCall::perform() {
  if (const auto &direction = this->vertical.get_direction(); direction.has_value()) {
    this->parent_->set_vane_mode(static_cast<MitsubishiCN105::VaneMode>(*direction));
  }
  if (const auto &direction = this->horizontal.get_direction(); direction.has_value()) {
    this->parent_->set_wide_vane_mode(static_cast<MitsubishiCN105::WideVaneMode>(*direction));
  }
  this->parent_->publish_status();
}

}  // namespace esphome::mitsubishi_cn105
