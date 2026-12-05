#include <benchmark/benchmark.h>

#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

namespace esphome::benchmarks {

class BenchPoller : public PollingComponent {
 public:
  BenchPoller() : PollingComponent(1) {}
  void update() override { this->count++; }
  void arm_at(uint32_t deadline) { this->arm_poller_(deadline); }
  static uint32_t run(PollingComponent *const *first, PollingComponent *const *last, uint32_t now) {
    return run_due_polls(first, last, now);
  }
  int count{0};
};

// The PollingComponent deadline walk with 5 pollers due on every call, the counterpart of
// Scheduler_Call_5IntervalsFiring. Fake time increases monotonically so every poller is due.
static void Polling_Walk_5PollersFiring(benchmark::State &state) {
  BenchPoller pollers[5];
  PollingComponent *list[5];
  uint32_t now = millis() + 100;
  for (int i = 0; i < 5; i++) {
    pollers[i].arm_at(now);
    list[i] = &pollers[i];
  }

  for (auto _ : state) {
    BenchPoller::run(list, list + 5, now);
    now++;
    benchmark::DoNotOptimize(pollers[0].count);
  }
}
BENCHMARK(Polling_Walk_5PollersFiring);

}  // namespace esphome::benchmarks
