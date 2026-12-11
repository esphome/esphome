#include <gtest/gtest.h>

#include <string>

#include "esphome/components/update/update_entity.h"

namespace esphome::update::testing {

class TestUpdate final : public UpdateEntity {
 public:
  void perform(bool force) override {}
  void check() override {}
  void set_latest(const char *version) { this->update_info_.latest_version = version; }
  void notify() { this->notify_update_available_(); }
  bool has_listeners() const { return this->has_update_available_listeners_(); }
};

TEST(UpdateEntityUpdateAvailable, NotifyCallsCallbacksWithInfo) {
  TestUpdate update;
  std::string seen;
  update.add_on_update_available_callback([&seen](const UpdateInfo &info) { seen = info.latest_version; });
  update.set_latest("2.0.0");
  update.notify();
  EXPECT_EQ(seen, "2.0.0");
}

TEST(UpdateEntityUpdateAvailable, HasListenersOnlyWithACallback) {
  TestUpdate update;
  EXPECT_FALSE(update.has_listeners());
  update.add_on_update_available_callback([](const UpdateInfo &) {});
  EXPECT_TRUE(update.has_listeners());
}

// Remove in 2027.7.0 with get_update_available_trigger()
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
TEST(UpdateEntityUpdateAvailable, DeprecatedTriggerReachesCallbacks) {
  TestUpdate update;
  int calls = 0;
  std::string seen;
  update.add_on_update_available_callback([&](const UpdateInfo &info) {
    calls++;
    seen = info.latest_version;
  });
  UpdateInfo info;
  info.latest_version = "3.0.0";
  Trigger<const UpdateInfo &> *trigger = update.get_update_available_trigger();
  EXPECT_EQ(update.get_update_available_trigger(), trigger);
  trigger->trigger(info);
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(seen, "3.0.0");
}

TEST(UpdateEntityUpdateAvailable, DeprecatedTriggerWithoutCallbacksDoesNothing) {
  TestUpdate update;
  update.get_update_available_trigger()->trigger(UpdateInfo{});
}

TEST(UpdateEntityUpdateAvailable, DeprecatedTriggerCountsAsListener) {
  TestUpdate update;
  update.get_update_available_trigger();
  EXPECT_TRUE(update.has_listeners());
}

// A C++ listener on the legacy trigger, with no on_update_available, still fires when a platform notifies
struct RecordAction final : Action<const UpdateInfo &> {
  void play(const UpdateInfo &info) override {
    this->calls++;
    this->seen = info.latest_version;
  }
  int calls{0};
  std::string seen;
};

TEST(UpdateEntityUpdateAvailable, NotifyReachesDeprecatedTriggerListener) {
  TestUpdate update;
  RecordAction action;
  Automation<const UpdateInfo &> listener(update.get_update_available_trigger());
  listener.add_action(&action);
  update.set_latest("4.0.0");
  update.notify();
  EXPECT_EQ(action.calls, 1);
  EXPECT_EQ(action.seen, "4.0.0");
}
#pragma GCC diagnostic pop

}  // namespace esphome::update::testing
