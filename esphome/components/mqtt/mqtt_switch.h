#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MQTT
#ifdef USE_SWITCH

#include "esphome/components/switch/switch.h"
#include "mqtt_component.h"

namespace esphome::mqtt {

class MQTTSwitchComponent final : public mqtt::MQTTComponent {
 public:
  explicit MQTTSwitchComponent(switch_::Switch *a_switch);

  // ========== INTERNAL METHODS ==========
  // (In most use cases you won't need these)
  void setup() override;
  void dump_config() override;

  void send_discovery(JsonObject root, mqtt::SendDiscoveryConfig &config) override;

  bool send_initial_state() override;

  bool publish_state(bool state);
  /// Called from the generated switch state dispatch, also before setup(); sends the switch's state when the
  /// deferred call runs. Internal companions never send.
  void on_switch_state() {
    if (!this->is_ready() || this->is_internal())
      return;
    this->defer(SEND_DEFER_ID, [this]() { this->publish_state(this->switch_->state); });
  }

 protected:
  /// "switch" component type.
  const char *component_type() const override;
  const EntityBase *get_entity() const override;

  switch_::Switch *switch_;
};

}  // namespace esphome::mqtt

#endif
#endif  // USE_MQTT
