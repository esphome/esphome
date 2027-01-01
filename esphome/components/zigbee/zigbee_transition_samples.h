#pragma once

#include "esphome/core/defines.h"

#if defined(USE_LIGHT_CALLER_ID) && defined(USE_LIGHT_TRANSITION_PUBLISH_INTERVAL)

#include <bit>
#include <cstdint>

#include "esphome/components/light/light_state.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "zigbee_event_order.h"

namespace esphome::zigbee {

/// Tells the interval publishes of a local transition from new calls, and says when a Zigbee call has to write its
/// values back over ones the light wrote, from what LightState already exposes.
class TransitionSamples {
 public:
  /// On a publish that did not come from Zigbee. True when the light's own loop publishes its progress rather than a
  /// new call: an interval sample or the end of a local transition that publishes on an interval (the publish before
  /// left such a transition running, and the target has not changed), or the end of a flash, which goes back to the
  /// target before it. A call made outside the light's loop is always new, also when it changes nothing.
  bool is_sample(const light::LightState &state) {
    const uint32_t target = target_hash(state.remote_values);
    const bool from_loop = App.get_current_component() == &state;
    const bool step = this->sampling_ && target == this->target_;
    const bool restore = target != this->target_ && target == this->previous_target_;
    this->sampling_ = local_sampled_transition(state);
    if (from_loop && step)
      return true;
    this->previous_target_ = this->target_;
    this->target_ = target;
    return from_loop && restore;
  }
  /// On a publish of a Zigbee call or of its transition.
  void zigbee_publish() { this->sampling_ = false; }
  /// The light wrote its values over the attributes, with `queued` Zigbee events queued until then.
  void wrote(uint32_t queued) { this->write_events_ = queued; }
  /// Before a Zigbee call whose first value was event `event`. True when the light wrote over that value, or when the
  /// call ends a local transition whose steps the attributes have, while the light goes to its target.
  bool needs_write_back(const light::LightState &state, uint32_t event) const {
    return local_sampled_transition(state) || queued_before_write(event, this->write_events_);
  }

  /// A local transition is running and publishes on an interval: only then are the reported values the current ones.
  static bool local_sampled_transition(const light::LightState &state) {
    return state.is_transitioning() && state.get_caller_id() != light::LightCallerId::LIGHT_CALLER_ID_ZIGBEE &&
           &state.get_reported_values() == &state.current_values;
  }

 protected:
  static uint32_t target_hash(const light::LightColorValues &values) {
    uint32_t hash = fnv1_hash_extend(FNV1_OFFSET_BASIS, static_cast<uint8_t>(values.get_color_mode()));
    for (float value : {values.get_state(), values.get_brightness(), values.get_color_brightness(), values.get_red(),
                        values.get_green(), values.get_blue(), values.get_white(), values.get_color_temperature(),
                        values.get_cold_white(), values.get_warm_white()}) {
      hash = fnv1_hash_extend(hash, std::bit_cast<uint32_t>(value));
    }
    return hash;
  }

  uint32_t target_{0};
  // The target before the last new call, which a flash goes back to at its end
  uint32_t previous_target_{0};
  uint32_t write_events_{0};
  bool sampling_{false};
};

}  // namespace esphome::zigbee

#endif
