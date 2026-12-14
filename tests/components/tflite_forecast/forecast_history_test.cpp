#include <gtest/gtest.h>

#include <cmath>
#include <initializer_list>

#include "esphome/components/tflite_forecast/forecast_history.h"

namespace esphome::tflite_forecast::testing {

using Status = FeatureStatus;

static const Readings CONSTANT{20.5f, 21.0f, 2.0f, 100.0f};
static const Readings NOTHING{NAN, NAN, NAN, NAN};

// One 15 minute step of one reading a minute.
static void step(ForecastHistory &history, const Readings &readings) {
  for (int i = 0; i < 15; i++)
    history.add(readings);
  history.close_step();
}

static Status status(const ForecastHistory &history) {
  float out[FEATURE_COUNT];
  return history.features(12.0f, 15, out);
}

// The averages of step number @p k of a changing history, each signal with its own slope.
static Readings ramp(int k) { return {10.0f + 0.01f * k, 15.0f + 0.005f * k, -5.0f + 0.02f * k, 100.0f + k}; }

// One step whose readings change from minute to minute and average to ramp(k).
static void ramp_step(ForecastHistory &history, int k) {
  const Readings mean = ramp(k);
  for (int minute = -7; minute <= 7; minute++) {
    const float offset = 0.1f * minute;
    history.add({mean.room + offset, mean.target + offset, mean.outdoor + offset, mean.solar + offset});
  }
  history.close_step();
}

// The lags and windows after @p steps steps of the changing history. On a straight line, the average
// of a window is the value at its middle.
static void check_changing_history(int steps) {
  ForecastHistory history;
  for (int k = 0; k < steps; k++)
    ramp_step(history, k);
  const Readings now{18.0f, 19.0f, 4.0f, 250.0f};
  history.add(now);
  float out[FEATURE_COUNT];
  ASSERT_EQ(history.features(12.0f, 15, out), Status::FEATURE_STATUS_OK);

  const int newest = steps - 1;
  size_t n = 4;  // after the four present values
  for (const int hours : {1, 3, 6, 12, 24, 48})
    EXPECT_NEAR(out[n++], ramp(newest - hours * 4).room - now.room, 1e-3f);
  const int windows[][2] = {{0, 3}, {3, 12}, {12, 24}, {24, 48}};
  for (const auto &window : windows) {
    // Steps window[0] * 4 to window[1] * 4 - 1 ago; their middle can fall between two steps.
    const float middle = newest - (window[0] * 4 + window[1] * 4 - 1) / 2.0f;
    EXPECT_NEAR(out[n++], 10.0f + 0.01f * middle - now.room, 1e-3f);
    EXPECT_NEAR(out[n++], 15.0f + 0.005f * middle - now.room, 1e-3f);
    EXPECT_NEAR(out[n++], -5.0f + 0.02f * middle - now.room, 1e-3f);
    EXPECT_NEAR(out[n++], (100.0f + middle) / 500.0f, 1e-4f);
  }
}

TEST(ForecastHistory, ReportsWhyThereIsNoForecast) {
  ForecastHistory history;
  EXPECT_EQ(history.hours_filled(), 0);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_MISSING_READING);

  for (int i = 0; i < ForecastHistory::STEPS - 1; i++)
    step(history, CONSTANT);
  EXPECT_EQ(history.hours_filled(), 47);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_SHORT_HISTORY);
  step(history, CONSTANT);
  EXPECT_EQ(history.hours_filled(), 48);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_OK);

  history.add({20.5f, 21.0f, INFINITY, 100.0f});
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_MISSING_READING);
  history.add(CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_OK);
}

TEST(ForecastHistory, BuildsTheInputsOfAChangingHistory) {
  check_changing_history(ForecastHistory::STEPS);          // just filled
  check_changing_history(3 * ForecastHistory::STEPS + 7);  // after the ring buffer has wrapped
}

TEST(ForecastHistory, ALostStepBlocksOnlyWhileItSitsOnALag) {
  ForecastHistory history;
  for (int i = 0; i < ForecastHistory::STEPS; i++)
    step(history, CONSTANT);
  step(history, NOTHING);
  history.add(CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_OK);
  for (int i = 0; i < 4; i++)
    step(history, CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_HISTORY_GAP);  // 1 h after it
  step(history, CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_OK);
}

TEST(ForecastHistory, AWindowNeedsEightyPercentOfItsSteps) {
  ForecastHistory history;
  for (int i = 0; i < ForecastHistory::STEPS; i++)
    step(history, CONSTANT);
  step(history, NOTHING);
  step(history, NOTHING);
  for (int i = 0; i < 5; i++)  // so that no missing step sits on a lag
    step(history, CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_OK);  // 10 of the 12 steps of the last 3 hours
  step(history, NOTHING);
  step(history, CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_HISTORY_GAP);  // 9 of them
}

// One step with @p valid readings of one signal set, the rest missing.
static void sparse_step(ForecastHistory &history, const Readings &readings, int valid) {
  for (int i = 0; i < ForecastHistory::SAMPLES_PER_STEP; i++)
    history.add(i < valid ? readings : NOTHING);
  history.close_step();
}

TEST(ForecastHistory, AWindowNeedsEightyPercentOfItsReadings) {
  ForecastHistory history;
  for (int i = 0; i < ForecastHistory::STEPS; i++)
    sparse_step(history, CONSTANT, 1);  // every step has a value, but 1 reading in 15
  history.add(CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_HISTORY_GAP);

  for (int i = 0; i < ForecastHistory::STEPS; i++)
    sparse_step(history, CONSTANT, 12);  // exactly 80 %
  history.add(CONSTANT);
  EXPECT_EQ(status(history), Status::FEATURE_STATUS_OK);
}

TEST(ForecastHistory, AWindowMeanWeighsStepsByTheirReadings) {
  ForecastHistory history;
  for (int i = 0; i < ForecastHistory::STEPS; i++)
    step(history, CONSTANT);
  Readings warm = CONSTANT;
  warm.room += 1.0f;
  sparse_step(history, warm, 3);  // newest step: 3 readings, against 15 in each of the other 11
  history.add(CONSTANT);
  float out[FEATURE_COUNT];
  ASSERT_EQ(history.features(12.0f, 15, out), Status::FEATURE_STATUS_OK);
  EXPECT_NEAR(out[10], 3.0f / (11 * 15 + 3), 1e-4f);  // mean room of the last 3 h minus room now
}

}  // namespace esphome::tflite_forecast::testing
