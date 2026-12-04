#include <gtest/gtest.h>

#include <array>

#include "esphome/components/button/button.h"

namespace esphome::button::testing {

enum class Source : uint8_t { SOURCE_YAML, SOURCE_LISTENER };

struct Event {
  Source source;
  Button *button;
  int listener;
};

static std::array<Event, 8> events{};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static size_t event_count = 0;         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void record(Source source, Button *button, int listener) {
  ASSERT_LT(event_count, events.size());
  events[event_count++] = {source, button, listener};
}

class TestButton : public Button {
 public:
  // As codegen configures it: only a button with a block in the dispatch function has the flag
  explicit TestButton(bool dispatched) {
    this->configure_entity_("button", 0, dispatched ? 1U << ENTITY_FIELD_DISPATCH_SHIFT : 0);
  }

 protected:
  void press_action() override {}
};

static TestButton button_a{true};         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static TestButton button_b{true};         // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static TestButton not_dispatched{false};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

TEST(ButtonPress, ButtonWithoutDispatchBlockSkipsTheCall) {
  event_count = 0;
  not_dispatched.press();
  EXPECT_EQ(event_count, 0u);
}

TEST(ButtonPress, RuntimeListenersRunAfterYamlForTheirOwnButtonOnly) {
  button_a.add_on_press_callback([]() { record(Source::SOURCE_LISTENER, &button_a, 1); });
  button_b.add_on_press_callback([]() { record(Source::SOURCE_LISTENER, &button_b, 2); });
  button_a.add_on_press_callback([]() { record(Source::SOURCE_LISTENER, &button_a, 3); });

  event_count = 0;
  button_a.press();
  ASSERT_EQ(event_count, 3u);
  EXPECT_EQ(events[0].source, Source::SOURCE_YAML);
  EXPECT_EQ(events[0].button, &button_a);
  EXPECT_EQ(events[1].source, Source::SOURCE_LISTENER);
  EXPECT_EQ(events[1].listener, 1);
  EXPECT_EQ(events[2].source, Source::SOURCE_LISTENER);
  EXPECT_EQ(events[2].listener, 3);

  event_count = 0;
  button_b.press();
  ASSERT_EQ(event_count, 2u);
  EXPECT_EQ(events[0].source, Source::SOURCE_YAML);
  EXPECT_EQ(events[0].button, &button_b);
  EXPECT_EQ(events[1].source, Source::SOURCE_LISTENER);
  EXPECT_EQ(events[1].listener, 2);
}

}  // namespace esphome::button::testing

namespace esphome::button {
// Stands in for the function codegen writes from the YAML on_press automations
void button_press_dispatch(Button *b) { testing::record(testing::Source::SOURCE_YAML, b, 0); }
}  // namespace esphome::button
