#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <initializer_list>

#include "esphome/components/combination/combination.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::combination::testing {

// Sources with the given states, held in the static storage code generation would emit
template<typename T, size_t N> struct Fixture {
  T combination;
  std::array<sensor::Sensor, N> sources;
  std::array<sensor::Sensor *, N> storage{};

  explicit Fixture(std::initializer_list<float> states) {
    this->combination.set_sensor_storage(this->storage);
    size_t i = 0;
    for (float state : states) {
      this->sources[i].state = state;
      this->combination.add_source(&this->sources[i++]);
    }
  }

  float run() {
    this->combination.handle_new_value(0.0f);
    return this->combination.get_state();
  }
};

// Sources with the given states, each weighted by its compute function
template<size_t N> struct WeightedMeanFixture {
  std::array<sensor::Sensor, N> sources;
  std::array<WeightedMeanCombinationComponent::SensorSource, N> storage{};
  WeightedMeanCombinationComponent combination;

  WeightedMeanFixture(const std::array<float, N> &states, const std::array<float (*)(float), N> &weights) {
    this->combination.set_source_storage(this->storage);
    for (size_t i = 0; i < N; i++) {
      this->sources[i].state = states[i];
      this->combination.add_source(&this->sources[i], weights[i]);
    }
  }

  float run() {
    this->combination.handle_new_value(0.0f);
    return this->combination.get_state();
  }
};

TEST(MedianCombination, OddCountTakesTheMiddle) {
  Fixture<MedianCombinationComponent, 3> f({3.0f, 1.0f, 2.0f});
  EXPECT_FLOAT_EQ(f.run(), 2.0f);
}

TEST(MedianCombination, EvenCountAveragesTheMiddleTwo) {
  Fixture<MedianCombinationComponent, 4> f({4.0f, 1.0f, 3.0f, 2.0f});
  EXPECT_FLOAT_EQ(f.run(), 2.5f);
}

TEST(MedianCombination, SkipsNonFiniteStates) {
  Fixture<MedianCombinationComponent, 3> f({NAN, 5.0f, 1.0f});
  EXPECT_FLOAT_EQ(f.run(), 3.0f);
}

TEST(MedianCombination, MoreSourcesThanTheStackBuffer) {
  Fixture<MedianCombinationComponent, 9> f({9.0f, 8.0f, 7.0f, 6.0f, 5.0f, 4.0f, 3.0f, 2.0f, 1.0f});
  EXPECT_FLOAT_EQ(f.run(), 5.0f);
}

TEST(MedianCombination, NoFiniteStateIsNan) {
  Fixture<MedianCombinationComponent, 2> f({NAN, INFINITY});
  EXPECT_TRUE(std::isnan(f.run()));
}

TEST(MinMaxCombination, SkipNonFiniteStates) {
  Fixture<MinimumCombinationComponent, 3> min({3.0f, NAN, -2.0f});
  EXPECT_FLOAT_EQ(min.run(), -2.0f);
  Fixture<MaximumCombinationComponent, 3> max({3.0f, NAN, -2.0f});
  EXPECT_FLOAT_EQ(max.run(), 3.0f);
}

TEST(MinMaxCombination, NoFiniteStateIsInfinite) {
  Fixture<MinimumCombinationComponent, 1> min({NAN});
  EXPECT_EQ(min.run(), INFINITY);
  Fixture<MaximumCombinationComponent, 1> max({NAN});
  EXPECT_EQ(max.run(), -INFINITY);
}

TEST(RangeCombination, LargestMinusSmallest) {
  Fixture<RangeCombinationComponent, 4> f({3.0f, -2.0f, NAN, 5.0f});
  EXPECT_FLOAT_EQ(f.run(), 7.0f);
}

TEST(RangeCombination, OneFiniteStateIsZero) {
  Fixture<RangeCombinationComponent, 2> f({NAN, 4.0f});
  EXPECT_FLOAT_EQ(f.run(), 0.0f);
}

TEST(RangeCombination, NoFiniteStateIsNan) {
  Fixture<RangeCombinationComponent, 2> f({NAN, -INFINITY});
  EXPECT_TRUE(std::isnan(f.run()));
}

TEST(LinearCombination, SumsStatesTimesComputedCoefficients) {
  LinearCombinationComponent combination;
  std::array<sensor::Sensor, 3> sources;
  std::array<LinearCombinationComponent::SensorSource, 3> storage{};
  combination.set_source_storage(storage);
  sources[0].state = 2.0f;
  sources[1].state = NAN;
  sources[2].state = 3.0f;
  combination.add_source(&sources[0], [](float) -> float { return 1.5f; });
  combination.add_source(&sources[1], [](float) -> float { return 1.0f; });
  combination.add_source(&sources[2], [](float x) -> float { return x; });
  combination.handle_new_value(0.0f);
  EXPECT_FLOAT_EQ(combination.get_state(), 12.0f);
}

TEST(CombinationSetup, LinearHoldsItsLastSumWhenASourcePublishesNan) {
  LinearCombinationComponent combination;
  std::array<sensor::Sensor, 2> sources;
  std::array<LinearCombinationComponent::SensorSource, 2> storage{};
  combination.set_source_storage(storage);
  combination.add_source(&sources[0], [](float) -> float { return 2.0f; });
  combination.add_source(&sources[1], [](float) -> float { return 3.0f; });
  combination.setup();

  sources[0].publish_state(4.0f);
  sources[1].publish_state(5.0f);
  App.scheduler.call(millis());
  ASSERT_FLOAT_EQ(combination.get_state(), 23.0f);

  sources[1].publish_state(NAN);
  App.scheduler.call(millis());
  EXPECT_FLOAT_EQ(combination.get_state(), 23.0f);
}

TEST(CombinationSetup, LinearDoesNotPublishAtBootForExistingSourceStates) {
  LinearCombinationComponent combination;
  std::array<sensor::Sensor, 1> sources;
  std::array<LinearCombinationComponent::SensorSource, 1> storage{};
  combination.set_source_storage(storage);
  sources[0].publish_state(4.0f);
  combination.add_source(&sources[0], [](float) -> float { return 2.0f; });

  combination.setup();
  App.scheduler.call(millis());

  EXPECT_TRUE(std::isnan(combination.get_state()));
}

TEST(CombinationSetup, DoesNotPublishSyntheticStateForExistingNoParameterSources) {
  MostRecentCombinationComponent combination;
  sensor::Sensor source;
  std::array<sensor::Sensor *, 1> storage{};
  combination.set_sensor_storage(storage);
  source.publish_state(4.0f);
  combination.add_source(&source);

  combination.setup();
  App.scheduler.call(millis());

  EXPECT_TRUE(std::isnan(combination.get_state()));
}

// Each source's error comes from its compute function when the source publishes
TEST(KalmanCombination, WeightsSourcesByComputedError) {
  KalmanCombinationComponent combination;
  std::array<sensor::Sensor, 2> sources;
  std::array<KalmanCombinationComponent::SensorSource, 2> storage{};
  combination.set_source_storage(storage);
  combination.add_source(&sources[0], [](float) -> float { return 1.0f; });
  combination.add_source(&sources[1], [](float x) -> float { return x / 10.0f; });
  combination.setup();
  sources[0].publish_state(10.0f);  // error 1, the first value is taken as is
  sources[1].publish_state(20.0f);  // error 2: 10 + 1 * (20 - 10) / (1 + 4)
  EXPECT_FLOAT_EQ(combination.get_state(), 12.0f);
}

static float weight_0(float) { return 0.0f; }
static float weight_1(float) { return 1.0f; }
static float weight_2(float) { return 2.0f; }
static float weight_3(float) { return 3.0f; }
static float weight_nan(float) { return NAN; }
static float weight_inf(float) { return INFINITY; }
static float weight_state(float x) { return x; }

TEST(WeightedMeanCombination, ComputesFromFiniteStatesAndPositiveWeights) {
  struct Case {
    const char *name;
    std::array<float, 3> states;
    std::array<float (*)(float), 3> weights;
    float expected;
  };
  static const Case CASES[] = {
      {"weighted mean", {10.0f, 20.0f, NAN}, {weight_1, weight_3, weight_1}, 17.5f},
      {"non-finite state and zero weight skipped", {10.0f, NAN, 20.0f}, {weight_0, weight_2, weight_1}, 20.0f},
      {"non-finite weights skipped", {10.0f, 20.0f, 30.0f}, {weight_nan, weight_inf, weight_1}, 30.0f},
      {"weight from the source state", {10.0f, 20.0f, NAN}, {weight_state, weight_2, weight_1}, 140.0f / 12.0f},
      {"no positive weight", {10.0f, 20.0f, NAN}, {weight_0, weight_0, weight_1}, NAN},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    WeightedMeanFixture<3> f(c.states, c.weights);
    const float result = f.run();
    if (std::isnan(c.expected)) {
      EXPECT_TRUE(std::isnan(result));
    } else {
      EXPECT_FLOAT_EQ(result, c.expected);
    }
  }
}

TEST(WeightedMeanCombination, PublishesOnceAtBootFromExistingSourceStates) {
  WeightedMeanFixture<2> f({10.0f, 20.0f}, {weight_1, weight_3});
  size_t publish_count = 0;
  f.combination.add_on_state_callback([&publish_count](float) { ++publish_count; });

  f.combination.setup();
  App.scheduler.call(millis());

  EXPECT_FLOAT_EQ(f.combination.get_state(), 17.5f);
  EXPECT_EQ(publish_count, 1);
}

TEST(WeightedMeanCombination, NoBootPublishWithoutSourceStates) {
  WeightedMeanFixture<2> f({NAN, NAN}, {weight_1, weight_3});
  size_t publish_count = 0;
  f.combination.add_on_state_callback([&publish_count](float) { ++publish_count; });

  f.combination.setup();
  App.scheduler.call(millis());

  EXPECT_EQ(publish_count, 0);
}

TEST(WeightedMeanCombination, UpdatesThroughCallbacksAndScheduler) {
  WeightedMeanFixture<2> f({NAN, NAN}, {weight_1, weight_3});
  size_t publish_count = 0;
  f.combination.add_on_state_callback([&publish_count](float) { ++publish_count; });
  f.combination.setup();

  f.sources[0].publish_state(10.0f);
  f.sources[1].publish_state(20.0f);
  App.scheduler.call(millis());
  ASSERT_FLOAT_EQ(f.combination.get_state(), 17.5f);
  EXPECT_EQ(publish_count, 1);

  // A source going NaN drops out of the mean
  f.sources[0].publish_state(NAN);
  App.scheduler.call(millis());
  EXPECT_FLOAT_EQ(f.combination.get_state(), 20.0f);
  EXPECT_EQ(publish_count, 2);

  f.sources[1].publish_state(NAN);
  App.scheduler.call(millis());
  EXPECT_TRUE(std::isnan(f.combination.get_state()));
  EXPECT_EQ(publish_count, 3);
}

}  // namespace esphome::combination::testing
