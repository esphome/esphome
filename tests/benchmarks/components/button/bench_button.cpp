#include <benchmark/benchmark.h>

#include "esphome/components/button/button.h"

namespace esphome::button::benchmarks {

static constexpr int kInnerIterations = 2000;

// Minimal Button for benchmarking — press_action() is a no-op.
class BenchButton : public Button {
 public:
  void configure(const char *name, uint32_t fields = 0) { this->configure_entity_(name, 0x12345678, fields); }

 protected:
  void press_action() override {}
};

// --- Button::press() ---
// Measures: press_action() for a button without listeners, which skips the dispatch call.

static void ButtonPress(benchmark::State &state) {
  BenchButton button;
  button.configure("test_button");

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      button.press();
    }
    benchmark::DoNotOptimize(&button);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(ButtonPress);

// --- Button::press() with an on_press listener ---
// Measures the generated dispatch function that runs the listeners added in codegen.

static uint64_t callback_count = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static BenchButton callback_button;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void ButtonPress_WithCallback(benchmark::State &state) {
  // As codegen configures a button that has a block in the dispatch function
  callback_button.configure("test_button", 1U << ENTITY_FIELD_DISPATCH_SHIFT);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      callback_button.press();
    }
    benchmark::DoNotOptimize(callback_count);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(ButtonPress_WithCallback);

}  // namespace esphome::button::benchmarks

namespace esphome::button {
// Stands in for the function codegen writes from the on_press listeners
void button_press_dispatch(Button *b) {
  if (b == &benchmarks::callback_button)
    benchmarks::callback_count++;
}
}  // namespace esphome::button
