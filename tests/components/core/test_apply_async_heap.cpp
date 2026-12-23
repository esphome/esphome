#include <chrono>
#include <cstdint>
#include <thread>

#include "esphome/core/application.h"
#include "esphome/core/base_automation.h"
#include "esphome/core/hal.h"

#include "async_heap_test.h"

namespace esphome::testing {

namespace {

struct DelayKind {
  // A delay keeps scalar arguments in the scheduler item, so a run allocates nothing
  static constexpr size_t SCALAR_ALLOCATIONS = 0;
  template<typename... Ts> static uint32_t one_ms(Ts... /*x*/) { return 1; }
  template<typename... Ts> struct Waits {
    Waits() { this->plain.set_delay(one_ms<Ts...>); }
    template<class A> void start_wait(A & /*action*/) {}
    template<class A> void end_wait(A & /*action*/) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      App.scheduler.call(millis());
    }
    static constexpr ApplyDelayEntry<Ts...> ENTRY{{count_run<Ts...>, count_run<Ts...>}, one_ms<Ts...>};
    DelayAction<Ts...> plain;
    ApplyDelayAction<Ts...> merged{&ENTRY};
  };
};

template<typename... Ts> class ReadyCondition : public Condition<Ts...> {
 public:
  bool check(const Ts &...x) override { return this->ready; }
  bool ready{false};
};

struct WaitUntilKind {
  // Each queued wait is a list node
  static constexpr size_t SCALAR_ALLOCATIONS = 1;
  template<typename... Ts> struct Waits {
    template<class A> void start_wait(A & /*action*/) { this->condition.ready = false; }
    template<class A> void end_wait(A &action) {
      this->condition.ready = true;
      action.loop();
    }
    static constexpr ApplyWaitUntilEntry<Ts...> ENTRY{{count_run<Ts...>, count_run<Ts...>}, nullptr};
    ReadyCondition<Ts...> condition;
    WaitUntilAction<Ts...> plain{&this->condition};
    ApplyWaitUntilAction<Ts...> merged{&ENTRY, &this->condition};
  };
};

}  // namespace

using CoreKinds = ::testing::Types<DelayKind, WaitUntilKind>;
INSTANTIATE_TYPED_TEST_SUITE_P(Core, ApplyAsyncHeapTest, CoreKinds);

}  // namespace esphome::testing
