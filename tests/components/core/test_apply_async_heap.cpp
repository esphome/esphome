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

}  // namespace

using CoreKinds = ::testing::Types<DelayKind>;
INSTANTIATE_TYPED_TEST_SUITE_P(Core, ApplyAsyncHeapTest, CoreKinds);

}  // namespace esphome::testing
