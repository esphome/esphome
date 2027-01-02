#pragma once

#include <array>
#include <cstdint>

namespace esphome::sprinkler {

/// The controller's valve and pump timing options, in milliseconds
struct SprinklerPlanConfig {
  uint32_t start_delay_ms{0};
  uint32_t stop_delay_ms{0};
  /// Valve overlap or valve open delay, depending on valve_overlap; zero for neither
  uint32_t switching_ms{0};
  /// true: the pump starts first and the valve follows; false: the valve opens first and the pump follows
  bool start_delay_is_valve_delay{false};
  /// true: the pump stops first and the valve follows; false: the valve closes first and the pump follows
  bool stop_delay_is_valve_delay{false};
  bool valve_overlap{false};
  bool pump_off_during_open_delay{false};
};

/// What a transition moves between. "from" is the zone that is running, "to" is the zone to run next;
/// either may be absent (a start from idle, or a stop to idle)
struct SprinklerPlanZones {
  bool from{false};
  bool to{false};
  bool from_has_pump{false};
  bool to_has_pump{false};
  /// Both zones use the same pump
  bool same_pump{false};
  /// Another controller keeps the zone's pump running, so this controller's pump delays do not apply
  bool from_pump_held{false};
  bool to_pump_held{false};
};

enum class SprinklerStepOp : uint8_t {
  SPRINKLER_STEP_OP_FROM_VALVE_OFF,
  SPRINKLER_STEP_OP_FROM_PUMP_OFF,
  SPRINKLER_STEP_OP_TO_VALVE_ON,
  SPRINKLER_STEP_OP_TO_PUMP_ON,
  /// Water now flows to the "to" zone; its run duration is counted from here
  SPRINKLER_STEP_OP_TO_RUN_START,
};

struct SprinklerStep {
  uint32_t offset_ms;
  SprinklerStepOp op;

  bool operator==(const SprinklerStep &other) const = default;
};

struct SprinklerPlan {
  static constexpr uint8_t MAX_STEPS = 5;

  std::array<SprinklerStep, MAX_STEPS> steps{};
  uint8_t count{0};
  /// Time from the first step until flow to the "from" zone ends
  uint32_t lead_ms{0};
};

/// Returns the switch steps, in the order they must run, that move from one zone to the next.
/// The steps of a plan must all run; a plan is never cut short.
SprinklerPlan plan_transition(const SprinklerPlanConfig &config, const SprinklerPlanZones &zones);

}  // namespace esphome::sprinkler
