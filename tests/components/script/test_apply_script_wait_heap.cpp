#include "esphome/components/script/script.h"

#include "async_heap_test.h"
#include "fake_script.h"

namespace esphome::testing {

namespace {

struct ScriptWaitKind {
  // Each queued wait is a list node
  static constexpr size_t SCALAR_ALLOCATIONS = 1;
  template<typename... Ts> struct Waits {
    using FakeScript = script::testing::FakeScript;
    template<class A> void start_wait(A & /*action*/) { this->script.running = true; }
    template<class A> void end_wait(A &action) {
      this->script.running = false;
      action.loop();
    }
    FakeScript script;
    script::ScriptWaitAction<FakeScript, Ts...> plain{&this->script};
    script::ApplyScriptWaitEntry<FakeScript, Ts...> entry{{count_run<Ts...>, count_run<Ts...>}, &this->script};
    script::ApplyScriptWaitAction<FakeScript, Ts...> merged{&this->entry};
  };
};

}  // namespace

using ScriptKinds = ::testing::Types<ScriptWaitKind>;
INSTANTIATE_TYPED_TEST_SUITE_P(Script, ApplyAsyncHeapTest, ScriptKinds);

}  // namespace esphome::testing
