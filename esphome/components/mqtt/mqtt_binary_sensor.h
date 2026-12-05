#pragma once

#include "esphome/core/defines.h"
#ifdef USE_MQTT
#ifdef USE_BINARY_SENSOR

#include "mqtt_component.h"
#include "esphome/components/binary_sensor/binary_sensor.h"

namespace esphome::mqtt {

class MQTTBinarySensorComponent final : public mqtt::MQTTComponent {
 public:
  /** Construct a MQTTBinarySensorComponent.
   *
   * @param binary_sensor The binary sensor.
   */
  explicit MQTTBinarySensorComponent(binary_sensor::BinarySensor *binary_sensor);

  void dump_config() override;

  void send_discovery(JsonObject root, mqtt::SendDiscoveryConfig &config) override;

  void set_is_status(bool status);

  bool send_initial_state() override;
  bool publish_state(bool state);
  /// From the binary sensor's listener block, which also runs before setup(); internal companions never send.
  void on_binary_sensor_state(bool state) {
    if (this->can_publish_state_())
      this->publish_state(state);
  }

 protected:
  const char *component_type() const override;
  const EntityBase *get_entity() const override;

  binary_sensor::BinarySensor *binary_sensor_;
};

}  // namespace esphome::mqtt

#endif
#endif  // USE_MQTT
