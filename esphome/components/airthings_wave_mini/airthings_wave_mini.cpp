#include "airthings_wave_mini.h"

#ifdef USE_ESP32

namespace esphome::airthings_wave_mini {

ESPHOME_LOG_TAG(TAG, "airthings_wave_mini");

void AirthingsWaveMini::read_sensors(uint8_t *raw_value, uint16_t value_len) {
  auto *value = (WaveMiniReadings *) raw_value;

  if (sizeof(WaveMiniReadings) <= value_len) {
    PUBLISH_STATE(this->humidity_sensor_, value->humidity / 100.0f);

    PUBLISH_STATE(this->pressure_sensor_, value->pressure / 50.0f);

    PUBLISH_STATE(this->temperature_sensor_, value->temperature / 100.0f - 273.15f);

    if ((this->tvoc_sensor_ != nullptr) && this->is_valid_voc_value_(value->voc)) {
      this->tvoc_sensor_->publish_state(value->voc);
    }
  }

  this->response_received_();
}

void AirthingsWaveMini::dump_config() {
  this->dump_sub_sensors_(TAG);
  LOG_SENSOR("  ", "Battery Voltage", this->battery_voltage_);
}

AirthingsWaveMini::AirthingsWaveMini() {
  this->service_uuid_ = espbt::ESPBTUUID::from_raw(SERVICE_UUID);
  this->sensors_data_characteristic_uuid_ = espbt::ESPBTUUID::from_raw(CHARACTERISTIC_UUID);
  this->access_control_point_characteristic_uuid_ =
      espbt::ESPBTUUID::from_raw(ACCESS_CONTROL_POINT_CHARACTERISTIC_UUID);
}

}  // namespace esphome::airthings_wave_mini

#endif  // USE_ESP32
