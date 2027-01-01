#pragma once

#include "esphome/core/defines.h"

#if defined(USE_LIGHT_CALLER_ID) && defined(USE_LIGHT_TRANSITION_PUBLISH_INTERVAL)

#include <cstdint>

#include "esphome/components/light/light_state.h"
#include "zigbee_event_order.h"

namespace esphome::zigbee {

/// Says when a Zigbee call has to write its values back over ones the light wrote while it published its own
/// progress on an interval.
class TransitionSamples {
 public:
  /// On a publish that did not come from Zigbee. True when a light that publishes on an interval publishes its own
  /// progress: a step, or the end of a transition or a flash. Any call is new, also one that changes nothing or that
  /// an automation makes from a publish. Without the interval the end of a flash is a local change, as before.
  static bool is_progress(const light::LightState &state) {
    return state.get_transition_state_publish_interval() != 0 &&
           state.get_publish_reason() != light::LightPublishReason::LIGHT_PUBLISH_REASON_CALL;
  }
  /// The light wrote its values over the attributes, with `queued` Zigbee events queued until then.
  void wrote(uint32_t queued) { this->write_back_before_ = queued; }
  /// Before a Zigbee call whose first value was event `event`. True when the light wrote over that value, or when the
  /// call ends a local transition whose steps the attributes have, while the light goes to its target.
  bool needs_write_back(const light::LightState &state, uint32_t event) const {
    return local_sampled_transition(state) || queued_before_write(event, this->write_back_before_);
  }

  /// A local transition is running and publishes on an interval: only then are the reported values the current ones.
  static bool local_sampled_transition(const light::LightState &state) {
    return state.is_transitioning() && state.get_caller_id() != light::LightCallerId::LIGHT_CALLER_ID_ZIGBEE &&
           &state.get_reported_values() == &state.current_values;
  }

 protected:
  // Zigbee events queued when the light last wrote its progress; a call from an older one is written back
  uint32_t write_back_before_{0};
};

}  // namespace esphome::zigbee

#endif
