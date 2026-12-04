#include <benchmark/benchmark.h>

#include "esphome/components/button/button.h"
#include "esphome/core/helpers.h"

namespace esphome::button::benchmarks {

static constexpr int kInnerIterations = 2000;

// Minimal Button for benchmarking — press_action() is a no-op.
class BenchButton : public Button {
 public:
  void configure(const char *name) { this->configure_entity_(name, 0x12345678, 0); }
  // As generated setup() does: point the press callbacks at a constant block
  void install_listeners(ConstantCallbackBlock<void(), 1> &record) {
    record.manager = &this->press_callback_;
    callback_blocks_install(&record, 1);
  }

 protected:
  void press_action() override {}
};

// --- Button::press() ---
// Measures: ESP_LOGV + press_action() of a button without listeners.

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
// Measures the call through the button's constant listener block.

static uint64_t callback_count = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static void on_press() { callback_count++; }
// What codegen emits for an on_press automation that is one static function
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static ConstantCallbackBlock<void(), 1> listener_block = {
    nullptr, {CallbackBlockHeader::FLASH | 1u}, {{&callback_function_thunk<>, reinterpret_cast<void *>(&on_press)}}};

static void ButtonPress_WithCallback(benchmark::State &state) {
  BenchButton button;
  button.configure("test_button");
  button.install_listeners(listener_block);

  for (auto _ : state) {
    for (int i = 0; i < kInnerIterations; i++) {
      button.press();
    }
    benchmark::DoNotOptimize(callback_count);
  }
  state.SetItemsProcessed(state.iterations() * kInnerIterations);
}
BENCHMARK(ButtonPress_WithCallback);

}  // namespace esphome::button::benchmarks
