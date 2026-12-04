#include <benchmark/benchmark.h>

#include "esphome/components/switch/switch.h"

namespace esphome::benchmarks {

// Inner iteration count to amortize CodSpeed instrumentation overhead.
static constexpr int kInnerIterations = 2000;

// Minimal Switch for benchmarking — write_state() publishes directly.
class BenchSwitch : public switch_::Switch {
 public:
  void configure(const char *name, uint32_t fields = 0) { this->configure_entity_(name, 0x12345678, fields); }

 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

// --- Switch::publish_state() alternating ---
// Forces state change every call, exercising the full publish path.

static void SwitchPublish_Alternating(benchmark::State &state) {
  BenchSwitch sw;
  sw.configure("test_switch");
  sw.set_restore_mode(switch_::SWITCH_ALWAYS_OFF);
  sw.publish_state(false);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      sw.publish_state(i % 2 == 0);
    }
    benchmark::DoNotOptimize(sw.state);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(SwitchPublish_Alternating);

// --- Switch::publish_state() no change ---
// Tests the deduplication fast path in publish_dedup_.

static void SwitchPublish_NoChange(benchmark::State &state) {
  BenchSwitch sw;
  sw.configure("test_switch");
  sw.set_restore_mode(switch_::SWITCH_ALWAYS_OFF);
  sw.publish_state(true);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      sw.publish_state(true);
    }
    benchmark::DoNotOptimize(sw.state);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(SwitchPublish_NoChange);

// --- Switch::publish_state() with callback ---
// Measures callback dispatch overhead on state changes.

static void SwitchPublish_WithCallback(benchmark::State &state) {
  BenchSwitch sw;
  sw.configure("test_switch");
  sw.set_restore_mode(switch_::SWITCH_ALWAYS_OFF);

  uint64_t callback_count = 0;
  sw.add_on_state_callback([&callback_count](bool) { callback_count++; });
  sw.publish_state(false);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      sw.publish_state(i % 2 == 0);
    }
    benchmark::DoNotOptimize(callback_count);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(SwitchPublish_WithCallback);

// --- Switch::publish_state() with a listener added in codegen ---
// Measures the generated dispatch function that runs the YAML automations and codegen listeners.

static uint64_t listener_count = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static BenchSwitch listened_switch;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void SwitchPublish_WithListener(benchmark::State &state) {
  // As codegen configures a switch that has a block in the dispatch function
  listened_switch.configure("test_switch", 1U << ENTITY_FIELD_DISPATCH_SHIFT);
  listened_switch.set_restore_mode(switch_::SWITCH_ALWAYS_OFF);
  listened_switch.publish_state(false);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      listened_switch.publish_state(i % 2 == 0);
    }
    benchmark::DoNotOptimize(listener_count);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(SwitchPublish_WithListener);

// --- Switch::turn_on() / turn_off() ---
// The front-end call path: turn_on → write_state → publish_state.

static void SwitchTurnOn(benchmark::State &state) {
  BenchSwitch sw;
  sw.configure("test_switch");
  sw.set_restore_mode(switch_::SWITCH_ALWAYS_OFF);
  sw.publish_state(false);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      sw.turn_on();
    }
    benchmark::DoNotOptimize(sw.state);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(SwitchTurnOn);

// --- Switch::toggle() alternating ---
// Exercises the toggle path which reads current state to determine target.

static void SwitchToggle(benchmark::State &state) {
  BenchSwitch sw;
  sw.configure("test_switch");
  sw.set_restore_mode(switch_::SWITCH_ALWAYS_OFF);
  sw.publish_state(false);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      sw.toggle();
    }
    benchmark::DoNotOptimize(sw.state);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(SwitchToggle);

// --- Switch::publish_state() inverted ---
// Verifies the inversion path doesn't add significant overhead.

static void SwitchPublish_Inverted(benchmark::State &state) {
  BenchSwitch sw;
  sw.configure("test_switch");
  sw.set_restore_mode(switch_::SWITCH_ALWAYS_OFF);
  sw.set_inverted(true);
  sw.publish_state(false);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      sw.publish_state(i % 2 == 0);
    }
    benchmark::DoNotOptimize(sw.state);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(SwitchPublish_Inverted);

}  // namespace esphome::benchmarks

namespace esphome::switch_ {
// Stands in for the function codegen writes from the YAML automations and codegen listeners
void switch_state_dispatch(Switch *s, bool /*state*/) {
  if (s == &benchmarks::listened_switch)
    benchmarks::listener_count++;
}
}  // namespace esphome::switch_
