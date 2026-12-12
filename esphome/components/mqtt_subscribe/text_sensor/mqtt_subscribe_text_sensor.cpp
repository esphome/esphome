#include "mqtt_subscribe_text_sensor.h"

#ifdef USE_MQTT

#include "esphome/core/log.h"
#include <utility>

namespace esphome::mqtt_subscribe {

ESPHOME_LOG_TAG(TAG, "mqtt_subscribe.text_sensor");

void MQTTSubscribeTextSensor::setup() {
  this->parent_->subscribe(
      this->topic_,
      [this](StringRef topic, StringRef payload) { this->publish_state(payload.c_str(), payload.size()); }, this->qos_);
}
float MQTTSubscribeTextSensor::get_setup_priority() const { return setup_priority::AFTER_CONNECTION; }
void MQTTSubscribeTextSensor::dump_config() {
  LOG_TEXT_SENSOR("", "MQTT Subscribe Text Sensor", this);
  ESP_LOGCONFIG(TAG, "  Topic: %s", this->topic_);
}

}  // namespace esphome::mqtt_subscribe

#endif  // USE_MQTT
