#include "uponor_smatrix_sensor.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::uponor_smatrix {

ESPHOME_LOG_TAG(TAG, "uponor_smatrix.sensor");

void UponorSmatrixSensor::dump_child_config() {
  ESP_LOGCONFIG(TAG,
                "Uponor Smatrix Sensor\n"
                "  Device address: 0x%08" PRIX32,
                this->address_);
  this->dump_sub_sensors_(TAG);
}

void UponorSmatrixSensor::on_device_data(const UponorSmatrixData *data, size_t data_len) {
  for (size_t i = 0; i < data_len; i++) {
    switch (data[i].id) {
      case UPONOR_ID_ROOM_TEMP:
        PUBLISH_STATE(this->temperature_sensor_, raw_to_celsius(data[i].value));
        break;
      case UPONOR_ID_EXTERNAL_TEMP:
        PUBLISH_STATE(this->external_temperature_sensor_, raw_to_celsius(data[i].value));
        break;
      case UPONOR_ID_HUMIDITY:
        PUBLISH_STATE(this->humidity_sensor_, data[i].value & 0x00FF);
        break;
      case UPONOR_ID_TARGET_TEMP:
        PUBLISH_STATE(this->target_temperature_sensor_, raw_to_celsius(data[i].value));
        break;
    }
  }
}

}  // namespace esphome::uponor_smatrix
