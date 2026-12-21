#pragma once

#include "esphome/core/component.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/components/light/light_output.h"
#include "../m5stack_8angle.h"
#include <array>

#ifdef USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS

namespace esphome::m5stack_8angle {

class VirtualLights;

// Virtual dimmable light: no writes to the Unit's RGB indicator registers.
class AngleLight final : public light::LightOutput {
 public:
  explicit AngleLight(VirtualLights *parent) : parent_(parent) {}
  void setup_state(light::LightState *state) override { this->state_ = state; }
  light::LightTraits get_traits() override;
  void write_state(light::LightState *state) override;
  void publish_level(uint8_t percent);
  void enforce_off();

 protected:
  VirtualLights *parent_;
  light::LightState *state_{nullptr};
};

// Install the interlock before codegen attaches automations or other listeners.
class VirtualLightState final : public light::LightState,
                                public light::LightRemoteValuesListener,
                                public light::LightTargetStateReachedListener {
 public:
  explicit VirtualLightState(AngleLight *output) : light::LightState(output) {
    output->setup_state(this);
    this->add_remote_values_listener(this);
    this->add_target_state_reached_listener(this);
  }
  void on_light_remote_values_update() override { this->output_->write_state(this); }
  void on_light_target_state_reached() override { this->output_->write_state(this); }
};

class VirtualLights final : public Component {
 public:
  explicit VirtualLights(M5Stack8AngleComponent *parent) : parent_(parent) {}
  void set_channel(uint8_t channel, AngleLight *output) { this->channels_[channel] = output; }
  void setup() override;
  void loop() override;
  void set_update_interval(uint32_t interval) { this->update_interval_ = interval; }
  void dump_config() override;
  bool enabled() const { return this->enabled_; }

 protected:
  M5Stack8AngleComponent *parent_;
  void disable_();
  uint32_t update_interval_{50};
  void fail_(uint8_t reg, const char *stage, int error);
  void finish_cycle_();
  uint32_t last_step_{0};
  uint32_t cycle_start_ms_{0};
  uint32_t wait_ms_{5000};
  std::array<uint8_t, 8> pending_levels_{};
  std::array<AngleLight *, 8> channels_{};
  uint8_t sample_{0};
  std::array<uint8_t, 8> levels_{};
  bool enabled_{false};
  bool initialized_{false};
};

}  // namespace esphome::m5stack_8angle

#endif
