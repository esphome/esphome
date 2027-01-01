#include "sprinkler_planner.h"

#include <algorithm>

namespace esphome::sprinkler {

namespace {

struct StepList {
  std::array<SprinklerStep, 3> steps{};
  uint8_t count{0};

  void add(uint32_t offset_ms, SprinklerStepOp op) { this->steps[this->count++] = {offset_ms, op}; }
  // Offset of the first step with this op; only called for an op the list holds
  uint32_t offset_of(SprinklerStepOp op) const {
    for (uint8_t i = 0; i < this->count; i++) {
      if (this->steps[i].op == op)
        return this->steps[i].offset_ms;
    }
    return 0;
  }
};

// How long `base` must be pushed back so that it comes no earlier than `earliest`
uint32_t shortfall(uint32_t earliest, uint32_t base) { return earliest > base ? earliest - base : 0; }

}  // namespace

SprinklerPlan plan_transition(const SprinklerPlanConfig &config, const SprinklerPlanZones &zones) {
  const bool handover = zones.from && zones.to;
  const bool open_delay = !config.valve_overlap && config.switching_ms != 0;
  const bool same_pump = handover && zones.same_pump;
  // A pump both zones share runs straight through the handover and is not switched at all
  const bool keep_pump = same_pump && !(open_delay && config.pump_off_during_open_delay);
  // A shared pump switched off for the open delay switches together with the valves; its delays are for a
  // real start or stop only
  const bool pump_off_in_gap = same_pump && !keep_pump;

  // Offsets from the moment flow to the "from" zone ends
  StepList stop;
  if (zones.from) {
    if (!zones.from_has_pump || keep_pump) {
      stop.add(0, SprinklerStepOp::SPRINKLER_STEP_OP_FROM_VALVE_OFF);
    } else {
      const uint32_t delay = (zones.from_pump_held || pump_off_in_gap) ? 0 : config.stop_delay_ms;
      if (delay != 0 && config.stop_delay_is_valve_delay) {
        stop.add(0, SprinklerStepOp::SPRINKLER_STEP_OP_FROM_PUMP_OFF);
        stop.add(delay, SprinklerStepOp::SPRINKLER_STEP_OP_FROM_VALVE_OFF);
      } else {
        stop.add(0, SprinklerStepOp::SPRINKLER_STEP_OP_FROM_VALVE_OFF);
        stop.add(delay, SprinklerStepOp::SPRINKLER_STEP_OP_FROM_PUMP_OFF);
      }
    }
  }

  // Offsets from the first step taken for the "to" zone
  StepList start;
  uint32_t flow_delay = 0;
  if (zones.to) {
    if (!zones.to_has_pump || keep_pump) {
      start.add(0, SprinklerStepOp::SPRINKLER_STEP_OP_TO_VALVE_ON);
    } else {
      flow_delay = (zones.to_pump_held || pump_off_in_gap) ? 0 : config.start_delay_ms;
      if (flow_delay != 0 && config.start_delay_is_valve_delay) {
        start.add(0, SprinklerStepOp::SPRINKLER_STEP_OP_TO_PUMP_ON);
        start.add(flow_delay, SprinklerStepOp::SPRINKLER_STEP_OP_TO_VALVE_ON);
      } else {
        start.add(0, SprinklerStepOp::SPRINKLER_STEP_OP_TO_VALVE_ON);
        start.add(flow_delay, SprinklerStepOp::SPRINKLER_STEP_OP_TO_PUMP_ON);
      }
    }
    start.add(flow_delay, SprinklerStepOp::SPRINKLER_STEP_OP_TO_RUN_START);
  }

  uint32_t stop_base = 0;
  uint32_t start_base = 0;
  if (handover) {
    if (open_delay) {
      // The open delay is time without water, so the pump delays count towards it; the old valve still
      // closes before the new one opens
      start_base = std::max(shortfall(config.switching_ms, flow_delay),
                            shortfall(stop.offset_of(SprinklerStepOp::SPRINKLER_STEP_OP_FROM_VALVE_OFF),
                                      start.offset_of(SprinklerStepOp::SPRINKLER_STEP_OP_TO_VALVE_ON)));
      if (same_pump && !keep_pump) {
        start_base = std::max(start_base, shortfall(stop.offset_of(SprinklerStepOp::SPRINKLER_STEP_OP_FROM_PUMP_OFF),
                                                    start.offset_of(SprinklerStepOp::SPRINKLER_STEP_OP_TO_PUMP_ON)));
      }
    } else {
      stop_base = flow_delay + (config.valve_overlap ? config.switching_ms : 0);
    }
  }

  // Merge by time. At the same moment a pump that keeps running must always see an open valve, so the new
  // valve opens first; otherwise the old zone closes first so that two zones are never open together
  const bool to_first = keep_pump;
  SprinklerPlan plan;
  plan.lead_ms = stop_base;
  uint8_t stop_index = 0;
  uint8_t start_index = 0;
  while (stop_index < stop.count || start_index < start.count) {
    bool take_start;
    if (stop_index == stop.count) {
      take_start = true;
    } else if (start_index == start.count) {
      take_start = false;
    } else {
      const uint32_t stop_at = stop_base + stop.steps[stop_index].offset_ms;
      const uint32_t start_at = start_base + start.steps[start_index].offset_ms;
      take_start = to_first ? start_at <= stop_at : start_at < stop_at;
    }
    if (take_start) {
      const auto &step = start.steps[start_index++];
      plan.steps[plan.count++] = {start_base + step.offset_ms, step.op};
    } else {
      const auto &step = stop.steps[stop_index++];
      plan.steps[plan.count++] = {stop_base + step.offset_ms, step.op};
    }
  }
  return plan;
}

}  // namespace esphome::sprinkler
