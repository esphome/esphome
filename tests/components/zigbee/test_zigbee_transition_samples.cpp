// The host test manifest supplies these; clang-tidy does not.
#ifndef USE_ZIGBEE
#define USE_ZIGBEE
#endif
#ifndef USE_LIGHT
#define USE_LIGHT
#endif
#ifndef USE_LIGHT_BRIGHTNESS
#define USE_LIGHT_BRIGHTNESS
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "esphome/components/zigbee/zigbee_converters.h"
#include "esphome/components/zigbee/zigbee_event_order.h"
#include "esphome/components/zigbee/zigbee_transition_samples.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::zigbee::testing {

namespace {

using light::LightCallerId;

class BrightnessOutput final : public light::LightOutput {
 public:
  light::LightTraits get_traits() override {
    light::LightTraits traits;
    traits.set_supported_color_modes({light::ColorMode::BRIGHTNESS});
    return traits;
  }
  void write_state(light::LightState *state) override {}
};

// The Zigbee light's publish callback and Zigbee call, without the stack: Z for a publish of a Zigbee call,
// S for an interval step of a local transition, L for a new local call.
class LightWithHub {
 public:
  explicit LightWithHub(uint32_t publish_interval) : state(&this->output_) {
    this->state.set_transition_state_publish_interval(publish_interval);
    this->state.setup();
    this->state.add_remote_values_callback([this]() {
      if (this->state.get_caller_id() == LightCallerId::LIGHT_CALLER_ID_ZIGBEE) {
        this->publishes += 'Z';
      } else if (TransitionSamples::is_progress(this->state)) {
        // the step is written over the attributes
        this->samples.wrote(this->order.queued_count());
        this->publishes += 'S';
      } else {
        this->publishes += 'L';
      }
    });
    this->step(0);
  }

  /// A pass of the light's own loop, where its steps and the ends of its transitions and flashes are published.
  void step(uint32_t ms) {
    delay(ms);
    LoopBlockingGuard clock{&this->state, nullptr, millis()};
    this->state.loop();
  }
  void steps(uint32_t count, uint32_t ms) {
    for (uint32_t i = 0; i < count; i++)
      this->step(ms);
  }
  void local(float brightness, uint32_t transition_ms) {
    LoopBlockingGuard clock{nullptr, nullptr, millis()};
    this->state.turn_on().set_brightness(brightness).set_transition_length(transition_ms).perform();
  }
  void flash(float brightness, uint32_t length_ms) {
    LoopBlockingGuard clock{nullptr, nullptr, millis()};
    this->state.turn_on().set_brightness(brightness).set_flash_length(length_ms).perform();
  }
  /// The stack writes a value from the hub and queues its event.
  void hub_sends() { this->order.queued(); }
  /// The main loop takes the event and makes the call; true when the values are written back after it.
  bool hub_call(float brightness) {
    const bool write_back = this->samples.needs_write_back(this->state, this->order.handled());
    LoopBlockingGuard clock{nullptr, nullptr, millis()};
    this->state.make_call()
        .set_state(true)
        .set_brightness(brightness)
        .set_transition_length(100)
        .set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
        .perform();
    if (write_back)
      this->samples.wrote(this->order.queued_count());
    return write_back;
  }

  light::LightState state;
  ZigbeeEventOrder order;
  TransitionSamples samples;
  std::string publishes;

 protected:
  BrightnessOutput output_;
};

class ColorAndWhiteOutput final : public light::LightOutput {
 public:
  light::LightTraits get_traits() override {
    light::LightTraits traits;
    traits.set_supported_color_modes({light::ColorMode::RGB, light::ColorMode::COLOR_TEMPERATURE});
    traits.set_min_mireds(153);
    traits.set_max_mireds(500);
    return traits;
  }
  void write_state(light::LightState *state) override {}
};

struct ModeCase {
  const char *name;
  light::ColorMode from;
  light::ColorMode to;
  uint8_t expected;
};

class ZigbeeCallColorMode : public ::testing::TestWithParam<ModeCase> {};

}  // namespace

// Bench review: with a publish interval, the publish of a hub call that changes the mode wrote the old mode back
// for the 100 ms of its transition, so X/Y was dropped after a color from white and let through after a color
// temperature during a color move
TEST_P(ZigbeeCallColorMode, IsTheModeOfTheCallsTarget) {
  const auto &param = GetParam();
  ColorAndWhiteOutput output;
  light::LightState state(&output);
  state.set_transition_state_publish_interval(500);
  state.setup();
  {
    LoopBlockingGuard clock{nullptr, nullptr, millis()};
    state.turn_on().set_color_mode(param.from).set_transition_length(0).perform();
  }
  uint8_t published = 0;
  state.add_remote_values_callback([&]() {
    if (state.get_caller_id() == LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
      published = call_color_mode(state, true, true);
  });
  LoopBlockingGuard clock{nullptr, nullptr, millis()};
  state.make_call()
      .set_color_mode(param.to)
      .set_transition_length(100)
      .set_caller_id(LightCallerId::LIGHT_CALLER_ID_ZIGBEE)
      .perform();
  ASSERT_TRUE(state.is_transitioning());
  EXPECT_EQ(published, param.expected);
}

INSTANTIATE_TEST_SUITE_P(ZigbeeTransitionSamples, ZigbeeCallColorMode,
                         ::testing::Values(ModeCase{"ColorFromWhite", light::ColorMode::COLOR_TEMPERATURE,
                                                    light::ColorMode::RGB, ZB_COLOR_MODE_XY},
                                           ModeCase{"WhiteFromColor", light::ColorMode::RGB,
                                                    light::ColorMode::COLOR_TEMPERATURE,
                                                    ZB_COLOR_MODE_COLOR_TEMPERATURE}),
                         [](const ::testing::TestParamInfo<ModeCase> &info) { return info.param.name; });

TEST(ZigbeeTransitionSamples, StepsAndEndOfALocalTransitionAreNotNewCalls) {
  LightWithHub light(500);
  light.local(0.8f, 2000);
  light.steps(25, 100);
  EXPECT_FALSE(light.state.is_transitioning());
  // the call, three steps and the end
  EXPECT_EQ(light.publishes, "LSSSS");
}

TEST(ZigbeeTransitionSamples, LocalCallsDuringALocalTransitionAreNew) {
  LightWithHub light(500);
  light.local(0.8f, 10000);
  light.steps(6, 100);
  light.local(0.3f, 2000);
  light.steps(6, 100);
  light.local(0.6f, 0);
  EXPECT_EQ(light.publishes, "LSLSL");
}

TEST(ZigbeeTransitionSamples, CallFromAnAutomationOnAStepIsNew) {
  LightWithHub light(500);
  bool called = false;
  light.state.add_remote_values_callback([&]() {
    if (!called && light.publishes == "LS") {
      called = true;
      light.local(0.2f, 0);
    }
  });
  light.local(0.8f, 10000);
  light.steps(6, 100);
  EXPECT_TRUE(called);
  EXPECT_EQ(light.publishes, "LSL");
}

// Bench, publish interval 500 ms: an "on" that changes nothing during a local transition was taken for a step, so it
// left the hub's timed off running and the light went off, 10 of 10 times
TEST(ZigbeeTransitionSamples, CallThatChangesNothingDuringALocalTransitionIsNew) {
  LightWithHub light(500);
  light.local(0.8f, 8000);
  light.steps(11, 100);
  light.local(0.8f, 1000);
  light.steps(6, 100);
  EXPECT_EQ(light.publishes, "LSSLS");
}

// Bench, publish interval 500 ms: a hub level queued just before the end of a flash was dropped, 8 of 8 times
TEST(ZigbeeTransitionSamples, HubValueOverwrittenByTheEndOfAFlashIsWrittenBack) {
  LightWithHub light(500);
  light.local(0.4f, 0);
  light.flash(1.0f, 2000);
  light.steps(19, 100);
  light.hub_sends();  // queued just before the end is written over it
  light.steps(3, 100);
  ASSERT_FALSE(light.state.is_transitioning());
  EXPECT_EQ(light.publishes.back(), 'S');
  EXPECT_EQ(light.publishes.find('L', 2), std::string::npos);
  EXPECT_TRUE(light.hub_call(0.35f));
  light.hub_sends();
  EXPECT_FALSE(light.hub_call(0.45f));
}

// Bench, publish interval 500 ms: the end of a flash started during another flash was taken for a local change,
// which dropped the hub's level queued just before it
TEST(ZigbeeTransitionSamples, EndOfAFlashStartedDuringAFlashIsProgress) {
  LightWithHub light(500);
  light.local(0.4f, 0);
  light.flash(1.0f, 2000);
  light.steps(5, 100);
  light.flash(0.8f, 2000);
  light.steps(19, 100);
  light.hub_sends();  // queued just before the end is written over it
  light.steps(3, 100);
  ASSERT_FALSE(light.state.is_transitioning());
  // the call and the two flashes, then only steps and the end of the second flash
  const size_t second_flash = light.publishes.rfind('L');
  EXPECT_EQ(std::count(light.publishes.begin(), light.publishes.end(), 'L'), 3);
  EXPECT_EQ(light.publishes.back(), 'S');
  EXPECT_EQ(light.publishes.find_first_not_of('S', second_flash + 1), std::string::npos);
  EXPECT_TRUE(light.hub_call(0.35f));
}

// A call that changes nothing is new when no local transition runs, so it still stops a timed off or a hub fade
TEST(ZigbeeTransitionSamples, CallThatChangesNothingIsNewOutsideALocalTransition) {
  LightWithHub light(500);
  light.local(0.5f, 0);
  light.local(0.5f, 0);
  light.hub_sends();
  light.hub_call(0.7f);
  light.local(0.7f, 0);
  EXPECT_EQ(light.publishes, "LLZL");
}

// Bench, publish interval 500 ms: the hub's level within a few ms of a step left the attributes one command behind
TEST(ZigbeeTransitionSamples, HubValueOverwrittenByAStepIsWrittenBackOnce) {
  LightWithHub light(500);
  light.local(0.2f, 10000);
  light.steps(4, 100);
  light.hub_sends();  // queued just before the step that writes over it
  light.step(100);
  ASSERT_EQ(light.publishes, "LS");
  EXPECT_TRUE(light.hub_call(0.35f));
  light.steps(3, 100);
  for (float brightness : {0.47f, 0.63f, 0.78f, 0.24f, 0.55f}) {
    light.hub_sends();
    EXPECT_FALSE(light.hub_call(brightness));
    light.steps(20, 100);
  }
  EXPECT_EQ(light.publishes.find_first_not_of('Z', 2), std::string::npos);
}

// Bench, publish interval 500 ms: a hub command for another property during a local transition left the attributes
// on a step while the light went to the target, 19 of 20 times
TEST(ZigbeeTransitionSamples, HubCallDuringALocalTransitionIsWrittenBack) {
  LightWithHub light(500);
  light.local(0.9f, 10000);
  light.steps(7, 100);
  light.hub_sends();  // well after the step
  EXPECT_TRUE(light.hub_call(0.35f));
}

TEST(ZigbeeTransitionSamples, HubValueOverwrittenByTheEndOfALocalTransitionIsWrittenBack) {
  LightWithHub light(500);
  light.local(0.8f, 2000);
  light.steps(19, 100);
  light.hub_sends();  // queued just before the end is written over it
  light.step(100);
  ASSERT_FALSE(light.state.is_transitioning());
  ASSERT_EQ(light.publishes, "LSSSS");
  EXPECT_TRUE(light.hub_call(0.35f));
  light.hub_sends();
  EXPECT_FALSE(light.hub_call(0.45f));
}

// The light's steps of a Zigbee call's transition and a hub fade made of such calls write nothing
TEST(ZigbeeTransitionSamples, HubFadeIsNotWrittenBack) {
  LightWithHub light(150);
  light.local(0.5f, 0);
  for (int i = 1; i <= 10; i++) {
    light.hub_sends();
    EXPECT_FALSE(light.hub_call(0.5f + i * 0.04f));
    light.steps(2, 100);
  }
  EXPECT_EQ(light.publishes.find_first_not_of('Z', 1), std::string::npos);
  EXPECT_GT(light.publishes.size(), 11u);
}

// A value the write-back wrote over, queued during the write-back, is written back after its own call
TEST(ZigbeeTransitionSamples, ValueQueuedBeforeAWriteBackIsWrittenBackToo) {
  LightWithHub light(500);
  light.local(0.9f, 10000);
  light.steps(7, 100);
  light.hub_sends();
  light.hub_sends();  // the second command, queued before the first one's write-back
  EXPECT_TRUE(light.hub_call(0.35f));
  EXPECT_TRUE(light.hub_call(0.45f));
  light.hub_sends();
  EXPECT_FALSE(light.hub_call(0.55f));
}

TEST(ZigbeeTransitionSamples, WithoutPublishIntervalNothingIsASample) {
  LightWithHub light(0);
  light.local(0.8f, 2000);
  light.steps(25, 100);
  light.local(0.8f, 0);
  light.flash(1.0f, 500);
  light.steps(10, 100);
  // the end of the flash is a local change, as the light does not publish its steps
  EXPECT_EQ(light.publishes, "LLLL");
  light.local(0.3f, 10000);
  light.steps(5, 100);
  light.hub_sends();
  EXPECT_FALSE(light.hub_call(0.35f));
}

}  // namespace esphome::zigbee::testing
