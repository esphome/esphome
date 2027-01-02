#include "zigbee_binary_sensor_zephyr.h"
#if defined(USE_ZIGBEE) && defined(USE_NRF52) && defined(USE_BINARY_SENSOR)
#include "esphome/core/log.h"
#include "esphome/core/optional.h"
extern "C" {
#include <zboss_api.h>
#include <zboss_api_addons.h>
#include <zb_nrf_platform.h>
#include <zigbee/zigbee_app_utils.h>
#include <zb_error_to_string.h>
}
namespace esphome::zigbee {

ESPHOME_LOG_TAG(TAG, "zigbee.binary_sensor");

ZigbeeBinarySensor::ZigbeeBinarySensor(binary_sensor::BinarySensor *binary_sensor) : binary_sensor_(binary_sensor) {}

void ZigbeeBinarySensor::setup() {
  // The on_state callback skips the first state unless trigger_on_initial_state is set
  this->binary_sensor_->add_full_state_callback([this](optional<bool> /*previous*/, optional<bool> state) {
    if (!state.has_value())
      return;
    this->cluster_attributes_->present_value = *state ? ZB_TRUE : ZB_FALSE;
    ESP_LOGD(TAG, "Set attribute endpoint: %d, present_value %d", this->endpoint_,
             this->cluster_attributes_->present_value);
    ZB_ZCL_SET_ATTRIBUTE(this->endpoint_, ZB_ZCL_CLUSTER_ID_BINARY_INPUT, ZB_ZCL_CLUSTER_SERVER_ROLE,
                         ZB_ZCL_ATTR_BINARY_INPUT_PRESENT_VALUE_ID, &this->cluster_attributes_->present_value,
                         ZB_FALSE);
    this->parent_->force_report();
  });
  // Published before this setup ran (gpio sets up earlier). No report: the device has not rejoined yet, so the hub
  // reads this value
  if (this->binary_sensor_->has_state())
    this->cluster_attributes_->present_value = this->binary_sensor_->state ? ZB_TRUE : ZB_FALSE;
}

void ZigbeeBinarySensor::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Zigbee Binary Sensor\n"
                "  Endpoint: %d, present_value %u",
                this->endpoint_, this->cluster_attributes_->present_value);
}

}  // namespace esphome::zigbee
#endif
