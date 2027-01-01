#include "ventilation_mode_select.h"

#ifdef USE_ESP32
#ifdef USE_SELECT

#include "esphome/core/log.h"

namespace esphome::daikin_madoka {

ESPHOME_LOG_TAG(TAG, "daikin_madoka.select");

// Must match the options listed in select.py
static const char *const MODE_AUTO = "Auto";
static const char *const MODE_HEAT_RECOVERY = "Heat recovery";
static const char *const MODE_BYPASS = "Bypass";

void VentilationModeSelect::setup() {
  if (this->parent_ != nullptr) {
    this->parent_->add_on_ventilation_mode_callback([this](uint8_t mode) {
      switch (mode) {
        case 0:
          this->publish_state(MODE_AUTO);
          break;
        case 1:
          this->publish_state(MODE_HEAT_RECOVERY);
          break;
        case 2:
          this->publish_state(MODE_BYPASS);
          break;
        default:
          break;
      }
    });
  }
}

void VentilationModeSelect::dump_config() { LOG_SELECT("", "Daikin Madoka Ventilation Mode", this); }

void VentilationModeSelect::control(const std::string &value) {
  if (this->parent_ == nullptr) {
    return;
  }
  if (!this->parent_->is_vmc_mode()) {
    ESP_LOGW(TAG, "Ventilation mode select requires a VMC (set vmc_mode: true on the climate)");
    return;
  }
  uint8_t mode;
  if (value == MODE_AUTO) {
    mode = 0;
  } else if (value == MODE_HEAT_RECOVERY) {
    mode = 1;
  } else if (value == MODE_BYPASS) {
    mode = 2;
  } else {
    ESP_LOGW(TAG, "Unknown ventilation mode: %s", value.c_str());
    return;
  }
  // The new state is published once the unit reports it through the callback
  this->parent_->set_ventilation_mode(mode);
}

}  // namespace esphome::daikin_madoka

#endif  // USE_SELECT
#endif  // USE_ESP32
