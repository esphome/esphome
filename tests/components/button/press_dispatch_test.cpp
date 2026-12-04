#include <gtest/gtest.h>

#include <array>

#include "esphome/components/button/button.h"

// The runtime listeners under test are deprecated
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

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

static void no_action(Button * /*entity*/) {}

static ApplyButton<no_action> button_a;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static ApplyButton<no_action> button_b;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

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

#pragma GCC diagnostic pop

namespace esphome::button {
// Stands in for the function codegen writes from the YAML on_press automations
void button_press_dispatch(Button *b) { testing::record(testing::Source::SOURCE_YAML, b, 0); }
}  // namespace esphome::button
