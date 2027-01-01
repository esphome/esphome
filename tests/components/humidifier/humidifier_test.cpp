#include <cmath>
#include <cstring>
#include <limits>

#include <gtest/gtest.h>

#include "esphome/components/humidifier/humidifier.h"
#include "esphome/core/scheduler_callback.h"

namespace esphome::humidifier {

// A web_server handler passes the (name, length) setter to parse_cstr_param_ and defers the filled call, so both
// must work without the heap: the setter resolvable as a member pointer, the captured call stored inline.
template<typename T, typename Ret> constexpr bool takes_cstr_setter(Ret (T::*)(const char *, size_t)) { return true; }
static_assert(takes_cstr_setter(&HumidifierCall::set_mode));
static_assert(SchedulerCallback::FITS_INLINE<HumidifierCall>);

static const char *const MODES[] = {"Silent", "Turbo"};
static constexpr float NOT_SET = std::numeric_limits<float>::quiet_NaN();

class TestHumidifier final : public Humidifier {
 public:
  TestHumidifier() { this->traits.set_modes(MODES); }
  int requests{0};
  optional<bool> last_state;
  float last_target{NOT_SET};
  int last_mode{-1};

 protected:
  void control(const HumidifierCall &call) override {
    this->requests++;
    this->last_state = call.get_state();
    this->last_target = call.get_target_humidity();
    this->last_mode = call.has_mode() ? call.get_mode_index() : -1;
  }
};

TEST(HumidifierCall, PerformDispatchesWithoutPublishing) {
  TestHumidifier humidifier;
  humidifier.make_call().set_state(true).set_target_humidity(55).set_mode("Turbo").perform();

  EXPECT_EQ(humidifier.requests, 1);
  EXPECT_EQ(humidifier.last_state, optional<bool>(true));
  EXPECT_EQ(humidifier.last_target, 55);
  EXPECT_EQ(humidifier.last_mode, 1);
  EXPECT_FALSE(humidifier.is_on());
  EXPECT_FALSE(humidifier.has_state());
}

TEST(HumidifierCall, OffAndZeroAreRequests) {
  TestHumidifier humidifier;
  humidifier.make_call().set_state(false).set_target_humidity(0).perform();

  EXPECT_EQ(humidifier.requests, 1);
  EXPECT_EQ(humidifier.last_state, optional<bool>(false));
  EXPECT_EQ(humidifier.last_target, 0);
  EXPECT_EQ(humidifier.last_mode, -1);
}

TEST(HumidifierCall, GetModeNamesTheMode) {
  TestHumidifier humidifier;
  auto call = humidifier.make_call();
  EXPECT_EQ(call.get_mode(), nullptr);
  call.set_mode_index(1);
  EXPECT_STREQ(call.get_mode(), "Turbo");
}

struct RejectedCall {
  float target;
  int mode_index;          // -1: not set
  const char *mode_name;   // nullptr: not set
  uint8_t min, max, step;  // range of the humidifier
};

class RejectsInvalidCall : public ::testing::TestWithParam<RejectedCall> {};

TEST_P(RejectsInvalidCall, NothingReachesControl) {
  const auto &param = GetParam();
  TestHumidifier humidifier;
  ASSERT_TRUE(humidifier.traits.set_humidity_range(param.min, param.max, param.step));
  auto call = humidifier.make_call().set_state(true).set_target_humidity(param.target);
  if (param.mode_index >= 0)
    call.set_mode_index(param.mode_index);
  if (param.mode_name != nullptr)
    call.set_mode(param.mode_name, strlen(param.mode_name));
  call.perform();
  EXPECT_EQ(humidifier.requests, 0);
}

INSTANTIATE_TEST_SUITE_P(
    HumidifierCall, RejectsInvalidCall,
    ::testing::Values(RejectedCall{101, -1, nullptr, 0, 100, 1}, RejectedCall{-1, -1, nullptr, 0, 100, 1},
                      RejectedCall{std::numeric_limits<float>::infinity(), -1, nullptr, 0, 100, 1},
                      RejectedCall{NOT_SET, 2, nullptr, 0, 100, 1}, RejectedCall{NOT_SET, -1, "Boost", 0, 100, 1},
                      RejectedCall{NOT_SET, -1, "Tur", 0, 100, 1}, RejectedCall{NOT_SET, -1, "", 0, 100, 1},
                      RejectedCall{33, -1, nullptr, 30, 70, 5}, RejectedCall{29, -1, nullptr, 30, 70, 5},
                      RejectedCall{71, -1, nullptr, 30, 70, 5}));

TEST(HumidifierCall, TargetOnTheRangeGridIsAccepted) {
  TestHumidifier humidifier;
  ASSERT_TRUE(humidifier.traits.set_humidity_range(30, 70, 5));
  humidifier.make_call().set_target_humidity(35).perform();
  EXPECT_EQ(humidifier.requests, 1);
}

TEST(HumidifierCall, EmptyCallDoesNotDispatch) {
  TestHumidifier humidifier;
  humidifier.make_call().perform();
  EXPECT_EQ(humidifier.requests, 0);
}

struct ModeLookup {
  const char *name;
  size_t len;  // the name need not be null-terminated, as a mode read from a received message
  int expected;
};

class FindModeMatchesWholeNamesOnly : public ::testing::TestWithParam<ModeLookup> {};

TEST_P(FindModeMatchesWholeNamesOnly, Lookup) {
  HumidifierTraits traits;
  traits.set_modes(MODES);
  const auto &param = GetParam();
  auto found = traits.find_mode(param.name, param.len);
  EXPECT_EQ(found.has_value() ? static_cast<int>(*found) : -1, param.expected);
}

INSTANTIATE_TEST_SUITE_P(HumidifierTraits, FindModeMatchesWholeNamesOnly,
                         ::testing::Values(ModeLookup{"Turbo", 5, 1}, ModeLookup{"SilentX", 6, 0},
                                           ModeLookup{"Tur", 3, -1}, ModeLookup{"Turbos", 6, -1}, ModeLookup{"", 0, -1},
                                           // An embedded NUL must not match "Silent" or read past it
                                           ModeLookup{"Silent\0X", 8, -1}));

struct HumidityRange {
  uint8_t min, max, step;
};

class InvalidRangeKeepsTheConfiguredRange : public ::testing::TestWithParam<HumidityRange> {};

TEST_P(InvalidRangeKeepsTheConfiguredRange, IsRejected) {
  HumidifierTraits traits;
  ASSERT_TRUE(traits.set_humidity_range(30, 70, 5));
  const auto &range = GetParam();
  EXPECT_FALSE(traits.set_humidity_range(range.min, range.max, range.step));
  EXPECT_EQ(traits.get_min_humidity(), 30);
  EXPECT_EQ(traits.get_max_humidity(), 70);
  EXPECT_EQ(traits.get_humidity_step(), 5.0f);
}

INSTANTIATE_TEST_SUITE_P(HumidifierTraits, InvalidRangeKeepsTheConfiguredRange,
                         ::testing::Values(HumidityRange{70, 30, 1}, HumidityRange{0, 100, 0},
                                           HumidityRange{0, 100, 101}, HumidityRange{0, 101, 1},
                                           HumidityRange{0, 100, 7}, HumidityRange{30, 70, 3}));

TEST(HumidifierTraits, ActivityIsUnsupportedByDefault) {
  HumidifierTraits traits;
  EXPECT_FALSE(traits.get_supports_active());
  traits.set_supports_active(true);
  EXPECT_TRUE(traits.get_supports_active());
}

TEST(Humidifier, ConfirmedPowerMakesTheStateKnown) {
  TestHumidifier humidifier;
  humidifier.set_on(true);
  EXPECT_TRUE(humidifier.is_on());
  EXPECT_TRUE(humidifier.has_state());
}

TEST(Humidifier, HumidityOnlyUpdatesDoNotMakePowerKnown) {
  TestHumidifier humidifier;
  EXPECT_TRUE(humidifier.set_current_humidity(40));
  EXPECT_TRUE(humidifier.set_target_humidity(50));
  EXPECT_TRUE(humidifier.set_mode(0));
  humidifier.set_active(true);
  EXPECT_FALSE(humidifier.has_state());
}

TEST(Humidifier, ValidStateIsStored) {
  TestHumidifier humidifier;
  humidifier.set_active(true);
  EXPECT_TRUE(humidifier.set_current_humidity(45));
  EXPECT_TRUE(humidifier.set_target_humidity(55));
  EXPECT_TRUE(humidifier.set_mode(1));
  EXPECT_TRUE(humidifier.is_active());
  EXPECT_EQ(humidifier.get_current_humidity(), 45);
  EXPECT_EQ(humidifier.get_target_humidity(), 55);
  EXPECT_EQ(humidifier.get_mode(), "Turbo");
}

// A value that is not valid reports the field as unknown instead of keeping the old value
class InvalidHumidityIsUnknown : public ::testing::TestWithParam<float> {};

TEST_P(InvalidHumidityIsUnknown, CurrentAndTarget) {
  TestHumidifier humidifier;
  ASSERT_TRUE(humidifier.set_current_humidity(45));
  ASSERT_TRUE(humidifier.set_target_humidity(55));
  EXPECT_FALSE(humidifier.set_current_humidity(GetParam()));
  EXPECT_FALSE(humidifier.set_target_humidity(GetParam()));
  EXPECT_TRUE(std::isnan(humidifier.get_current_humidity()));
  EXPECT_TRUE(std::isnan(humidifier.get_target_humidity()));
}

INSTANTIATE_TEST_SUITE_P(Humidifier, InvalidHumidityIsUnknown,
                         ::testing::Values(101.0f, -1.0f, 150.0f, std::numeric_limits<float>::infinity()));

TEST(Humidifier, UnknownCurrentHumidityIsAccepted) {
  TestHumidifier humidifier;
  ASSERT_TRUE(humidifier.set_current_humidity(45));
  EXPECT_TRUE(humidifier.set_current_humidity(NOT_SET));
  EXPECT_TRUE(std::isnan(humidifier.get_current_humidity()));
}

TEST(Humidifier, InvalidModeIsUnknown) {
  TestHumidifier humidifier;
  ASSERT_TRUE(humidifier.set_mode(0));
  EXPECT_FALSE(humidifier.set_mode(2));
  EXPECT_TRUE(humidifier.get_mode().empty());
}

TEST(Humidifier, ConfirmedTargetOffTheCommandGridIsKept) {
  TestHumidifier humidifier;
  ASSERT_TRUE(humidifier.traits.set_humidity_range(30, 70, 5));
  // Set on the device itself, off the 5% grid, then below the range clients may request
  EXPECT_TRUE(humidifier.set_target_humidity(33));
  EXPECT_EQ(humidifier.get_target_humidity(), 33);
  EXPECT_TRUE(humidifier.set_target_humidity(20));
  EXPECT_EQ(humidifier.get_target_humidity(), 20);
}

// A platform's dump_config() logs through LOG_HUMIDIFIER; a null entity must be skipped, not dereferenced
TEST(Humidifier, LogHumidifierSkipsNullAndLogsTraits) {
  log_humidifier("test", "", "Humidifier", nullptr);
  TestHumidifier humidifier;
  humidifier.traits.set_supports_active(true);
  log_humidifier("test", "  ", "Humidifier", &humidifier);
  EXPECT_FALSE(humidifier.has_state());
}

}  // namespace esphome::humidifier
