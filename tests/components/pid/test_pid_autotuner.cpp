#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <memory>
#include <numbers>
#include <thread>
#include <vector>

#include "esphome/components/pid/pid_autotuner.h"

namespace esphome::pid {

class TestablePIDAutotuner : public PIDAutotuner {
 public:
  using PIDAutotuner::amplitude_detector_;
  using PIDAutotuner::frequency_detector_;
  using PIDAutotuner::OscillationAmplitudeDetector;
  using PIDAutotuner::relay_function_;
  using PIDAutotuner::RelayFunction;
};

using AmplitudeDetector = TestablePIDAutotuner::OscillationAmplitudeDetector;
using Relay = TestablePIDAutotuner::RelayFunction;

static constexpr int SAMPLES_PER_CYCLE = 120;

static void feed_sine_cycles(AmplitudeDetector &detector, const std::vector<float> &amplitudes) {
  Relay relay;
  relay.noiseband = 0.25f;
  for (float amplitude : amplitudes) {
    for (int k = 0; k < SAMPLES_PER_CYCLE; k++) {
      float error = amplitude * std::sin(2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / SAMPLES_PER_CYCLE);
      relay.update(error);
      detector.update(error, relay.state);
    }
  }
}

TEST(PIDAutotunerAmplitude, RejectsInsufficientData) {
  AmplitudeDetector detector;
  EXPECT_FALSE(detector.has_enough_data());
  EXPECT_FALSE(detector.is_amplitude_convergent());

  feed_sine_cycles(detector, {1.0f, 1.0f});
  ASSERT_FALSE(detector.has_enough_data());
  EXPECT_FALSE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerAmplitude, RejectsZeroAmplitude) {
  AmplitudeDetector detector;
  detector.phase_maxs = {0.0f, 0.0f, 0.0f};
  detector.phase_mins = {0.0f, 0.0f, 0.0f};
  ASSERT_TRUE(detector.has_enough_data());
  EXPECT_FALSE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerAmplitude, RejectsOneLargeSwing) {
  AmplitudeDetector detector;
  feed_sine_cycles(detector, {1.0f, 1.0f, 1.0f, 2.0f, 1.0f, 1.0f, 1.0f});
  ASSERT_TRUE(detector.has_enough_data());
  EXPECT_FALSE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerAmplitude, RejectsGrowingSwing) {
  AmplitudeDetector detector;
  std::vector<float> amplitudes;
  amplitudes.reserve(7);
  for (int c = 0; c < 7; c++) {
    amplitudes.push_back(std::pow(1.1f, static_cast<float>(c)));
  }
  feed_sine_cycles(detector, amplitudes);
  ASSERT_TRUE(detector.has_enough_data());
  EXPECT_FALSE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerAmplitude, AcceptsSteadySwing) {
  AmplitudeDetector detector;
  feed_sine_cycles(detector, {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f});
  ASSERT_TRUE(detector.has_enough_data());
  EXPECT_TRUE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerAmplitude, AcceptsSteadySwingAfterHeatUp) {
  AmplitudeDetector detector;
  Relay relay;
  relay.noiseband = 0.25f;
  for (int k = 0; k <= 60; k++) {
    float error = 15.0f - 15.3f * static_cast<float>(k) / 60.0f;
    relay.update(error);
    detector.update(error, relay.state);
  }
  bool checked_early = false;
  for (int k = 0; k < 7 * SAMPLES_PER_CYCLE; k++) {
    float error = -std::sin(2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / SAMPLES_PER_CYCLE);
    relay.update(error);
    detector.update(error, relay.state);
    if (!checked_early && detector.has_enough_data()) {
      EXPECT_TRUE(detector.is_amplitude_convergent());
      checked_early = true;
    }
  }
  ASSERT_TRUE(checked_early);
  EXPECT_TRUE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerAmplitude, AcceptsSteadySwingAfterCoolDown) {
  AmplitudeDetector detector;
  Relay relay;
  relay.noiseband = 0.25f;
  for (int k = 0; k <= 60; k++) {
    float error = -15.0f + 15.3f * static_cast<float>(k) / 60.0f;
    relay.update(error);
    detector.update(error, relay.state);
  }
  for (int k = 0; k < 7 * SAMPLES_PER_CYCLE; k++) {
    float error = std::sin(2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / SAMPLES_PER_CYCLE);
    relay.update(error);
    detector.update(error, relay.state);
  }
  ASSERT_TRUE(detector.has_enough_data());
  EXPECT_TRUE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerAmplitude, RecoversAfterDisturbedSwingAgesOut) {
  AmplitudeDetector detector;
  Relay relay;
  relay.noiseband = 0.25f;
  auto feed_one = [&](float amplitude) {
    for (int k = 0; k < SAMPLES_PER_CYCLE; k++) {
      float error = amplitude * std::sin(2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / SAMPLES_PER_CYCLE);
      relay.update(error);
      detector.update(error, relay.state);
    }
  };
  feed_one(1.0f);
  feed_one(2.0f);
  feed_one(1.0f);
  feed_one(1.0f);
  ASSERT_TRUE(detector.has_enough_data());
  EXPECT_FALSE(detector.is_amplitude_convergent());

  for (int c = 0; c < 6; c++) {
    feed_one(1.0f);
  }
  EXPECT_TRUE(detector.is_amplitude_convergent());
}

TEST(PIDAutotunerWait, WaitsSixMorePhasesWhenCheckFails) {
  auto tuner = std::make_unique<TestablePIDAutotuner>();
  tuner->set_noiseband(0.25f);
  uint32_t first_enough_phase = 0;
  uint32_t finished_phase = 0;

  auto step = [&](float error) {
    auto res = tuner->update(0.0f, -error);
    if (first_enough_phase == 0 && tuner->frequency_detector_.has_enough_data() &&
        tuner->amplitude_detector_.has_enough_data()) {
      first_enough_phase = tuner->relay_function_.phase_count;
    }
    if (res.result_params.has_value()) {
      finished_phase = tuner->relay_function_.phase_count;
    }
  };

  // Asymmetric half-periods (25 ms positive vs 5 ms negative) make the symmetry check fail.
  for (int cycle = 0; cycle < 15 && finished_phase == 0; cycle++) {
    step(1.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    if (finished_phase != 0) {
      break;
    }
    step(-1.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }

  ASSERT_NE(first_enough_phase, 0u);
  ASSERT_NE(finished_phase, 0u);
  EXPECT_FALSE(tuner->frequency_detector_.is_increase_decrease_symmetrical());
  EXPECT_EQ(finished_phase, first_enough_phase + 7);
}

}  // namespace esphome::pid
