#include <gtest/gtest.h>

#include "esphome/components/midea/held_control.h"

namespace esphome::midea::ac::testing {

// The parts of MideaUART's Optional and Control that HeldControl uses
template<typename T> class FakeOptional {
 public:
  FakeOptional() = default;
  FakeOptional(const T &value) : value_(value), has_value_(true) {}  // NOLINT(google-explicit-constructor)
  bool hasValue() const { return this->has_value_; }                 // NOLINT(readability-identifier-naming)
  const T &value() const { return this->value_; }
  bool operator==(const T &value) const { return this->has_value_ && this->value_ == value; }

 protected:
  T value_{};
  bool has_value_{};
};

enum class FakeMode { MODE_OFF, MODE_AUTO, MODE_COOL, MODE_HEAT };
enum class FakePreset { PRESET_NONE, PRESET_TURBO };

struct FakeControl {
  FakeOptional<float> targetTemp{};  // NOLINT(readability-identifier-naming)
  FakeOptional<FakeMode> mode{};
  FakeOptional<FakePreset> preset{};
  FakeOptional<int> fanMode{};    // NOLINT(readability-identifier-naming)
  FakeOptional<int> swingMode{};  // NOLINT(readability-identifier-naming)
};

static FakeControl with_mode(FakeMode mode) {
  FakeControl control;
  control.mode = mode;
  return control;
}

static FakeControl with_temp(float temp) {
  FakeControl control;
  control.targetTemp = temp;
  return control;
}

TEST(MideaHeldControl, KeepsEveryFieldAndTheNewestValue) {
  HeldControl<FakeControl> held;
  EXPECT_FALSE(held.active());
  held.add(with_temp(22));
  held.add(with_mode(FakeMode::MODE_HEAT));
  held.add(with_temp(24));
  EXPECT_TRUE(held.active());
  const FakeControl control = held.take(FakeMode::MODE_COOL);
  EXPECT_TRUE(control.targetTemp == 24.0f);
  EXPECT_TRUE(control.mode == FakeMode::MODE_HEAT);
  EXPECT_FALSE(control.preset.hasValue());
  EXPECT_FALSE(held.active());
  EXPECT_FALSE(held.take(FakeMode::MODE_COOL).mode.hasValue());
}

TEST(MideaHeldControl, PowerOnUsesTheLastMode) {
  HeldControl<FakeControl> held;
  held.add_power_on();
  EXPECT_TRUE(held.active());
  EXPECT_TRUE(held.take(FakeMode::MODE_COOL).mode == FakeMode::MODE_COOL);
}

TEST(MideaHeldControl, PowerOnAfterOffTurnsOn) {
  HeldControl<FakeControl> held;
  held.add(with_mode(FakeMode::MODE_OFF));
  held.add_power_on();
  EXPECT_TRUE(held.take(FakeMode::MODE_COOL).mode == FakeMode::MODE_COOL);
}

TEST(MideaHeldControl, PowerOnAfterOffKeepsTheModeHeldBefore) {
  HeldControl<FakeControl> held;
  held.add(with_mode(FakeMode::MODE_HEAT));
  held.add(with_mode(FakeMode::MODE_OFF));
  held.add_power_on();
  EXPECT_TRUE(held.take(FakeMode::MODE_COOL).mode == FakeMode::MODE_HEAT);
}

TEST(MideaHeldControl, OffAfterPowerOnTurnsOff) {
  HeldControl<FakeControl> held;
  held.add_power_on();
  held.add(with_mode(FakeMode::MODE_OFF));
  EXPECT_TRUE(held.take(FakeMode::MODE_COOL).mode == FakeMode::MODE_OFF);
}

TEST(MideaHeldControl, PowerOnKeepsAHeldMode) {
  HeldControl<FakeControl> held;
  held.add(with_mode(FakeMode::MODE_HEAT));
  held.add_power_on();
  EXPECT_TRUE(held.take(FakeMode::MODE_COOL).mode == FakeMode::MODE_HEAT);
}

TEST(MideaHeldControl, ReplacesFanSpeed) {
  FakeControl fan_mode, preset, no_preset;
  fan_mode.fanMode = 1;
  preset.preset = FakePreset::PRESET_TURBO;
  no_preset.preset = FakePreset::PRESET_NONE;
  EXPECT_TRUE(replaces_fan_speed(fan_mode));
  EXPECT_TRUE(replaces_fan_speed(preset));
  EXPECT_TRUE(replaces_fan_speed(with_mode(FakeMode::MODE_AUTO)));
  EXPECT_FALSE(replaces_fan_speed(no_preset));
  EXPECT_FALSE(replaces_fan_speed(with_mode(FakeMode::MODE_COOL)));
  EXPECT_FALSE(replaces_fan_speed(with_temp(22)));
}

}  // namespace esphome::midea::ac::testing
