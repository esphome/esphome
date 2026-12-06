#include "am43_sensor.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32

namespace esphome::am43 {

ESPHOME_LOG_TAG(TAG, "am43");

void Am43::dump_config() {
  ESP_LOGCONFIG(TAG, "AM43");
  LOG_SENSOR(" ", "Battery", this->battery_sensor_);
  LOG_SENSOR(" ", "Illuminance", this->illuminance_sensor_);
}

void Am43::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_DISCONNECT_EVT: {
      this->node_state = espbt::ClientState::IDLE;
      PUBLISH_STATE(this->battery_sensor_, NAN);
      PUBLISH_STATE(this->illuminance_sensor_, NAN);
      break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT: {
      this->char_handle_ = this->parent_->find_char_handle(AM43_SERVICE_UUID, AM43_CHARACTERISTIC_UUID);
      if (this->char_handle_ == 0) {
        if (this->parent_->get_characteristic(AM43_TUYA_SERVICE_UUID, AM43_TUYA_CHARACTERISTIC_UUID) != nullptr) {
          ESP_LOGE(TAG, "[%s] Detected a Tuya AM43 which is not supported, sorry.", this->parent_->address_str());
        } else {
          ESP_LOGW(TAG, "[%s] Not an AM43?", this->parent_->address_str());
        }
      }
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
      this->node_state = espbt::ClientState::ESTABLISHED;
      this->update();
      break;
    }
    case ESP_GATTC_NOTIFY_EVT: {
      if (param->notify.handle != this->char_handle_)
        break;
      Am43Decoder decoder;
      decoder.decode(param->notify.value, param->notify.value_len);

      if (this->battery_sensor_ != nullptr && decoder.has_battery_level() &&
          millis() - this->last_battery_update_ > 10000) {
        this->battery_sensor_->publish_state(decoder.battery_level_);
        this->last_battery_update_ = millis();
      }

      if (this->illuminance_sensor_ != nullptr && decoder.has_light_level()) {
        this->illuminance_sensor_->publish_state(decoder.light_level_);
      }

      if (this->current_sensor_ > 0) {
        if (this->illuminance_sensor_ != nullptr)
          this->write_packet_(Am43Encoder::get_light_level_request());
        this->current_sensor_ = 0;
      }
      break;
    }
    default:
      break;
  }
}

void Am43::update() {
  if (this->node_state != espbt::ClientState::ESTABLISHED) {
    ESP_LOGW(TAG, "[%s] Cannot poll, not connected", this->parent_->address_str());
    return;
  }
  if (this->current_sensor_ == 0) {
    if (this->battery_sensor_ != nullptr)
      this->write_packet_(Am43Encoder::get_battery_level_request());
    this->current_sensor_++;
  }
}

void Am43::write_packet_(const Am43Packet &packet) {
  this->parent_->write_char(this->char_handle_, packet.data, packet.length);
}

}  // namespace esphome::am43

#endif
