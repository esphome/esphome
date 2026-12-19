#include <gtest/gtest.h>
#include <cstdint>
#include <vector>

#include "esphome/components/script/script.h"

// The Before/After, stop and restart cases are the typed tests in core/test_apply_async_action.cpp; these cover what
// only script.wait does.
namespace esphome::script::testing {

namespace {

class FakeScript {
 public:
  bool is_running() const { return this->running; }
  bool running{true};
};

void log_before(const uint8_t & /*running*/, std::vector<int> *const &log) { log->push_back(1); }
void log_after(const uint8_t & /*running*/, std::vector<int> *const &log) { log->push_back(2); }

class RecordAction : public Action<std::vector<int> *> {
 public:
  void play(std::vector<int> *const &log) override { log->push_back(3); }
};

}  // namespace

TEST(ApplyScriptWaitAction, ScriptNotRunningContinuesAtOnce) {
  FakeScript script;
  script.running = false;
  const ApplyScriptWaitEntry<FakeScript, std::vector<int> *> entry{{log_before, log_after}, &script};
  ApplyScriptWaitAction<FakeScript, std::vector<int> *> wait(&entry);
  RecordAction next;
  ActionList<std::vector<int> *> list;
  list.add_actions({&wait, &next});
  std::vector<int> log;

  list.play(&log);
  EXPECT_EQ(log, (std::vector<int>{1, 2, 3}));
  EXPECT_FALSE(list.is_running());
}

TEST(ApplyScriptWaitAction, WaitsForTheScriptInTheEntry) {
  FakeScript script;
  const ApplyScriptWaitEntry<FakeScript, std::vector<int> *> entry{{log_before, log_after}, &script};
  ApplyScriptWaitAction<FakeScript, std::vector<int> *> wait(&entry);
  RecordAction next;
  ActionList<std::vector<int> *> list;
  list.add_actions({&wait, &next});
  std::vector<int> log;

  list.play(&log);
  wait.loop();
  EXPECT_EQ(log, (std::vector<int>{1}));
  script.running = false;
  wait.loop();
  EXPECT_EQ(log, (std::vector<int>{1, 2, 3}));
}

// The entry pointer takes the place of the plain action's script pointer
TEST(ApplyScriptWaitAction, SameSizeAsScriptWaitAction) {
  EXPECT_EQ((sizeof(ApplyScriptWaitAction<FakeScript, std::vector<int> *>)),
            (sizeof(ScriptWaitAction<FakeScript, std::vector<int> *>)));
}

}  // namespace esphome::script::testing
