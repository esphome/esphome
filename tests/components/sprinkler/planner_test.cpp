#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <vector>

#include "esphome/components/sprinkler/sprinkler_planner.h"

namespace esphome::sprinkler {

// Lets gtest print a step in a failure message
std::ostream &operator<<(std::ostream &os, const SprinklerStep &step) {
  static constexpr const char *const NAMES[] = {"FROM_VALVE_OFF", "FROM_PUMP_OFF", "TO_VALVE_ON", "TO_PUMP_ON",
                                                "TO_RUN_START"};
  return os << "+" << step.offset_ms << " " << NAMES[static_cast<uint8_t>(step.op)];
}

}  // namespace esphome::sprinkler

namespace esphome::sprinkler::testing {

using enum SprinklerStepOp;

static constexpr SprinklerStepOp A_OFF = SPRINKLER_STEP_OP_FROM_VALVE_OFF;
static constexpr SprinklerStepOp PUMP_A_OFF = SPRINKLER_STEP_OP_FROM_PUMP_OFF;
static constexpr SprinklerStepOp B_ON = SPRINKLER_STEP_OP_TO_VALVE_ON;
static constexpr SprinklerStepOp PUMP_B_ON = SPRINKLER_STEP_OP_TO_PUMP_ON;
static constexpr SprinklerStepOp RUN_B = SPRINKLER_STEP_OP_TO_RUN_START;

static constexpr uint32_t DS = 3000;  // pump start delay
static constexpr uint32_t DE = 2000;  // pump stop delay
static constexpr uint32_t SW = 5000;  // overlap or open delay

// Start and stop delay kinds
enum Kind : uint8_t { NO_DELAY, PUMP_DELAY, VALVE_DELAY };
enum Switching : uint8_t { DIRECT, OVERLAP, OPEN_DELAY, OPEN_DELAY_PUMP_OFF };

static SprinklerPlanConfig make_config(Kind start, Kind stop, Switching switching) {
  SprinklerPlanConfig config;
  config.start_delay_ms = start == NO_DELAY ? 0 : DS;
  config.start_delay_is_valve_delay = start == VALVE_DELAY;
  config.stop_delay_ms = stop == NO_DELAY ? 0 : DE;
  config.stop_delay_is_valve_delay = stop == VALVE_DELAY;
  config.switching_ms = switching == DIRECT ? 0 : SW;
  config.valve_overlap = switching == OVERLAP;
  config.pump_off_during_open_delay = switching == OPEN_DELAY_PUMP_OFF;
  return config;
}

static constexpr SprinklerPlanZones START_NO_PUMP{.to = true};
static constexpr SprinklerPlanZones START_PUMP{.to = true, .to_has_pump = true};
static constexpr SprinklerPlanZones START_PUMP_HELD{.to = true, .to_has_pump = true, .to_pump_held = true};
static constexpr SprinklerPlanZones STOP_NO_PUMP{.from = true};
static constexpr SprinklerPlanZones STOP_PUMP{.from = true, .from_has_pump = true};
static constexpr SprinklerPlanZones STOP_PUMP_HELD{.from = true, .from_has_pump = true, .from_pump_held = true};
static constexpr SprinklerPlanZones NO_PUMPS{.from = true, .to = true};
static constexpr SprinklerPlanZones SAME_PUMP{
    .from = true, .to = true, .from_has_pump = true, .to_has_pump = true, .same_pump = true};
static constexpr SprinklerPlanZones TWO_PUMPS{.from = true, .to = true, .from_has_pump = true, .to_has_pump = true};
static constexpr SprinklerPlanZones PUMP_TO_NONE{.from = true, .to = true, .from_has_pump = true};
static constexpr SprinklerPlanZones NONE_TO_PUMP{.from = true, .to = true, .to_has_pump = true};

static std::vector<SprinklerStep> steps_of(const SprinklerPlan &plan) {
  return {plan.steps.begin(), plan.steps.begin() + plan.count};
}

struct PlanCase {
  const char *name;
  Kind start;
  Kind stop;
  Switching switching;
  SprinklerPlanZones zones;
  std::vector<SprinklerStep> steps;
  uint32_t lead_ms;
};

class PlanTableTest : public ::testing::TestWithParam<PlanCase> {};

TEST_P(PlanTableTest, StepsMatch) {
  const PlanCase &c = GetParam();
  const SprinklerPlan plan = plan_transition(make_config(c.start, c.stop, c.switching), c.zones);
  EXPECT_EQ(steps_of(plan), c.steps);
  EXPECT_EQ(plan.lead_ms, c.lead_ms);
}

INSTANTIATE_TEST_SUITE_P(
    Sprinkler, PlanTableTest,
    ::testing::Values(
        // Start a zone
        PlanCase{"StartNoPump", PUMP_DELAY, NO_DELAY, DIRECT, START_NO_PUMP, {{0, B_ON}, {0, RUN_B}}, 0},
        PlanCase{"StartNoDelay", NO_DELAY, NO_DELAY, DIRECT, START_PUMP, {{0, B_ON}, {0, PUMP_B_ON}, {0, RUN_B}}, 0},
        PlanCase{
            "StartPumpDelay", PUMP_DELAY, NO_DELAY, DIRECT, START_PUMP, {{0, B_ON}, {DS, PUMP_B_ON}, {DS, RUN_B}}, 0},
        PlanCase{
            "StartValveDelay", VALVE_DELAY, NO_DELAY, DIRECT, START_PUMP, {{0, PUMP_B_ON}, {DS, B_ON}, {DS, RUN_B}}, 0},
        PlanCase{"StartPumpHeldElsewhere",
                 VALVE_DELAY,
                 NO_DELAY,
                 DIRECT,
                 START_PUMP_HELD,
                 {{0, B_ON}, {0, PUMP_B_ON}, {0, RUN_B}},
                 0},
        // Stop a zone
        PlanCase{"StopNoPump", NO_DELAY, VALVE_DELAY, DIRECT, STOP_NO_PUMP, {{0, A_OFF}}, 0},
        PlanCase{"StopNoDelay", NO_DELAY, NO_DELAY, DIRECT, STOP_PUMP, {{0, A_OFF}, {0, PUMP_A_OFF}}, 0},
        PlanCase{"StopPumpDelay", NO_DELAY, PUMP_DELAY, DIRECT, STOP_PUMP, {{0, A_OFF}, {DE, PUMP_A_OFF}}, 0},
        PlanCase{"StopValveDelay", NO_DELAY, VALVE_DELAY, DIRECT, STOP_PUMP, {{0, PUMP_A_OFF}, {DE, A_OFF}}, 0},
        PlanCase{
            "StopPumpHeldElsewhere", NO_DELAY, VALVE_DELAY, DIRECT, STOP_PUMP_HELD, {{0, A_OFF}, {0, PUMP_A_OFF}}, 0},
        // Handover, the pump keeps running: no pump step, whatever the pump delays are
        PlanCase{"SamePumpDirect", PUMP_DELAY, VALVE_DELAY, DIRECT, SAME_PUMP, {{0, B_ON}, {0, RUN_B}, {0, A_OFF}}, 0},
        PlanCase{
            "SamePumpOverlap", PUMP_DELAY, VALVE_DELAY, OVERLAP, SAME_PUMP, {{0, B_ON}, {0, RUN_B}, {SW, A_OFF}}, SW},
        PlanCase{"SamePumpOpenDelay",
                 VALVE_DELAY,
                 PUMP_DELAY,
                 OPEN_DELAY,
                 SAME_PUMP,
                 {{0, A_OFF}, {SW, B_ON}, {SW, RUN_B}},
                 0},
        // Handover, the pump is switched off during the open delay: it switches with the valves, without its delays
        PlanCase{"SamePumpOpenDelayPumpOff",
                 VALVE_DELAY,
                 PUMP_DELAY,
                 OPEN_DELAY_PUMP_OFF,
                 SAME_PUMP,
                 {{0, A_OFF}, {0, PUMP_A_OFF}, {SW, B_ON}, {SW, PUMP_B_ON}, {SW, RUN_B}},
                 0},
        PlanCase{"SamePumpOpenDelayPumpOffOtherDelays",
                 PUMP_DELAY,
                 VALVE_DELAY,
                 OPEN_DELAY_PUMP_OFF,
                 SAME_PUMP,
                 {{0, A_OFF}, {0, PUMP_A_OFF}, {SW, B_ON}, {SW, PUMP_B_ON}, {SW, RUN_B}},
                 0},
        PlanCase{"SamePumpOpenDelayPumpOffNoDelays",
                 NO_DELAY,
                 NO_DELAY,
                 OPEN_DELAY_PUMP_OFF,
                 SAME_PUMP,
                 {{0, A_OFF}, {0, PUMP_A_OFF}, {SW, B_ON}, {SW, PUMP_B_ON}, {SW, RUN_B}},
                 0},
        // Handover without a pump
        PlanCase{"NoPumpsDirect", PUMP_DELAY, PUMP_DELAY, DIRECT, NO_PUMPS, {{0, A_OFF}, {0, B_ON}, {0, RUN_B}}, 0},
        PlanCase{"NoPumpsOverlap", PUMP_DELAY, PUMP_DELAY, OVERLAP, NO_PUMPS, {{0, B_ON}, {0, RUN_B}, {SW, A_OFF}}, SW},
        PlanCase{
            "NoPumpsOpenDelay", PUMP_DELAY, PUMP_DELAY, OPEN_DELAY, NO_PUMPS, {{0, A_OFF}, {SW, B_ON}, {SW, RUN_B}}, 0},
        // Handover between two pumps: the new zone starts early so that it flows when the old one ends
        PlanCase{"TwoPumpsDirect",
                 VALVE_DELAY,
                 PUMP_DELAY,
                 DIRECT,
                 TWO_PUMPS,
                 {{0, PUMP_B_ON}, {DS, A_OFF}, {DS, B_ON}, {DS, RUN_B}, {DS + DE, PUMP_A_OFF}},
                 DS},
        PlanCase{"TwoPumpsOverlap",
                 VALVE_DELAY,
                 PUMP_DELAY,
                 OVERLAP,
                 TWO_PUMPS,
                 {{0, PUMP_B_ON}, {DS, B_ON}, {DS, RUN_B}, {DS + SW, A_OFF}, {DS + SW + DE, PUMP_A_OFF}},
                 DS + SW},
        PlanCase{"TwoPumpsOpenDelay",
                 VALVE_DELAY,
                 VALVE_DELAY,
                 OPEN_DELAY,
                 TWO_PUMPS,
                 {{0, PUMP_A_OFF}, {DE, A_OFF}, {SW - DS, PUMP_B_ON}, {SW, B_ON}, {SW, RUN_B}},
                 0},
        // The pump delays fill the open delay: the new valve opens as the old one closes
        PlanCase{"TwoPumpsOpenDelayValveFirstStart",
                 PUMP_DELAY,
                 VALVE_DELAY,
                 OPEN_DELAY,
                 TWO_PUMPS,
                 {{0, PUMP_A_OFF}, {DE, A_OFF}, {DE, B_ON}, {DE + DS, PUMP_B_ON}, {DE + DS, RUN_B}},
                 0}),
    [](const ::testing::TestParamInfo<PlanCase> &info) { return std::string(info.param.name); });

// Plays a plan and checks the rules every transition must keep
static void check_rules(const SprinklerPlanConfig &config, const SprinklerPlanZones &zones) {
  const SprinklerPlan plan = plan_transition(config, zones);
  const bool open_delay = !config.valve_overlap && config.switching_ms != 0;
  const bool shared = zones.from && zones.to && zones.same_pump;
  const bool keep_pump = shared && !(open_delay && config.pump_off_during_open_delay);

  bool valve_a = zones.from;
  bool valve_b = false;
  // With a shared pump both names stand for the one pump
  bool pump_a = zones.from && zones.from_has_pump;
  bool pump_b = shared && pump_a;
  bool run_started = false;
  uint32_t both_flow_ms = 0;
  uint32_t flow_a_end = 0;
  uint32_t valve_a_off_at = 0;
  uint32_t valve_b_on_at = 0;
  uint32_t run_start_at = 0;
  uint32_t last_offset = 0;

  auto flow_a = [&]() { return valve_a && (pump_a || !zones.from_has_pump); };
  auto flow_b = [&]() { return valve_b && (pump_b || !zones.to_has_pump); };

  ASSERT_LE(plan.count, SprinklerPlan::MAX_STEPS);
  for (uint8_t i = 0; i < plan.count; i++) {
    const SprinklerStep &step = plan.steps[i];
    ASSERT_GE(step.offset_ms, last_offset) << "steps are out of order";
    if (flow_a() && flow_b())
      both_flow_ms += step.offset_ms - last_offset;
    if (step.offset_ms > last_offset) {
      EXPECT_FALSE(flow_b() && !run_started) << "water flows to the new zone before its run clock starts";
    }
    last_offset = step.offset_ms;

    const bool flowed_a = flow_a();
    switch (step.op) {
      case SPRINKLER_STEP_OP_FROM_VALVE_OFF:
        valve_a = false;
        valve_a_off_at = step.offset_ms;
        break;
      case SPRINKLER_STEP_OP_FROM_PUMP_OFF:
        EXPECT_FALSE(keep_pump) << "a pump that keeps running was switched off";
        pump_a = false;
        if (shared)
          pump_b = false;
        break;
      case SPRINKLER_STEP_OP_TO_VALVE_ON:
        valve_b = true;
        valve_b_on_at = step.offset_ms;
        break;
      case SPRINKLER_STEP_OP_TO_PUMP_ON:
        EXPECT_FALSE(keep_pump) << "a pump that keeps running was switched on again";
        pump_b = true;
        if (shared)
          pump_a = true;
        break;
      case SPRINKLER_STEP_OP_TO_RUN_START:
        EXPECT_TRUE(flow_b()) << "the run clock starts before water flows";
        run_started = true;
        run_start_at = step.offset_ms;
        break;
    }
    if (flowed_a && !flow_a())
      flow_a_end = step.offset_ms;
    // An open delay closes every valve on purpose
    if (keep_pump && !open_delay) {
      EXPECT_TRUE(valve_a || valve_b) << "the running pump has no open valve";
    }
  }

  EXPECT_EQ(both_flow_ms, config.valve_overlap && zones.from && zones.to ? config.switching_ms : 0U);
  EXPECT_EQ(plan.lead_ms, flow_a_end);
  EXPECT_FALSE(valve_a);
  EXPECT_EQ(valve_b, zones.to);
  EXPECT_EQ(run_started, zones.to);
  if (zones.to) {
    EXPECT_TRUE(flow_b());
  } else {
    EXPECT_FALSE(pump_a);
  }
  if (zones.from && zones.from_has_pump && !shared) {
    EXPECT_FALSE(pump_a);
  }
  if (open_delay && zones.from && zones.to) {
    EXPECT_GE(run_start_at, flow_a_end + config.switching_ms) << "water returns before the open delay is over";
    EXPECT_GE(valve_b_on_at, valve_a_off_at) << "two valves are open together";
  }
}

TEST(SprinklerPlanRules, HoldForEveryConfiguration) {
  static constexpr SprinklerPlanZones ZONES[] = {START_NO_PUMP, START_PUMP, STOP_NO_PUMP, STOP_PUMP,   NO_PUMPS,
                                                 SAME_PUMP,     TWO_PUMPS,  PUMP_TO_NONE, NONE_TO_PUMP};
  for (const auto &zones : ZONES) {
    for (Kind start : {NO_DELAY, PUMP_DELAY, VALVE_DELAY}) {
      for (Kind stop : {NO_DELAY, PUMP_DELAY, VALVE_DELAY}) {
        for (Switching switching : {DIRECT, OVERLAP, OPEN_DELAY, OPEN_DELAY_PUMP_OFF}) {
          SCOPED_TRACE(::testing::Message()
                       << "from=" << zones.from << " to=" << zones.to << " from_pump=" << zones.from_has_pump
                       << " to_pump=" << zones.to_has_pump << " same_pump=" << zones.same_pump
                       << " start=" << int(start) << " stop=" << int(stop) << " switching=" << int(switching));
          check_rules(make_config(start, stop, switching), zones);
        }
      }
    }
  }
}

}  // namespace esphome::sprinkler::testing
