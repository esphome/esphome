#include <gtest/gtest.h>

#include "esphome/components/tflite_audio_window/detection_window.h"

namespace esphome::tflite_audio_window::testing {

constexpr uint8_t CUTOFF = 200;

/// A window whose cool-off has passed, on feature slices with a low probability.
DetectionWindow ready_window(size_t size) {
  DetectionWindow window;
  window.init(size);
  for (int i = 0; i < DetectionWindow::COOL_OFF_FEATURES; i++)
    window.count_feature(CUTOFF);
  return window;
}

TEST(DetectionWindowTest, TheWholeWindowHasToAverageAboveTheCutoff) {
  DetectionWindow window = ready_window(3);
  window.add(255);
  EXPECT_FALSE(window.detect(CUTOFF));
  window.add(255);
  EXPECT_FALSE(window.detect(CUTOFF));
  window.add(255);
  EXPECT_TRUE(window.detect(CUTOFF));
  EXPECT_EQ(window.average(), 255);
}

TEST(DetectionWindowTest, AnAverageEqualToTheCutoffIsNotADetection) {
  DetectionWindow window = ready_window(2);
  window.add(CUTOFF);
  window.add(CUTOFF);
  EXPECT_FALSE(window.detect(CUTOFF));
}

TEST(DetectionWindowTest, EachProbabilityIsEvaluatedOnce) {
  DetectionWindow window = ready_window(1);
  window.add(255);
  EXPECT_TRUE(window.detect(CUTOFF));
  EXPECT_FALSE(window.detect(CUTOFF));
}

TEST(DetectionWindowTest, OldProbabilitiesLeaveTheWindow) {
  DetectionWindow window = ready_window(2);
  window.add(0);
  window.add(255);
  EXPECT_FALSE(window.detect(CUTOFF));
  window.add(255);
  EXPECT_TRUE(window.detect(CUTOFF));
}

TEST(DetectionWindowTest, NothingIsDetectedDuringTheCoolOff) {
  DetectionWindow window;
  window.init(1);
  for (int i = 0; i < DetectionWindow::COOL_OFF_FEATURES - 1; i++)
    window.count_feature(CUTOFF);
  window.add(255);
  EXPECT_FALSE(window.detect(CUTOFF));
}

TEST(DetectionWindowTest, TheCoolOffDoesNotAdvanceWhileTheModelStaysAboveTheCutoff) {
  DetectionWindow window;
  window.init(1);
  window.add(255);
  for (int i = 0; i < 2 * DetectionWindow::COOL_OFF_FEATURES; i++)
    window.count_feature(CUTOFF);
  EXPECT_FALSE(window.detect(CUTOFF));
}

TEST(DetectionWindowTest, ResetClearsTheWindowAndRestartsTheCoolOff) {
  DetectionWindow window = ready_window(2);
  window.add(255);
  window.add(255);
  window.reset();
  EXPECT_EQ(window.average(), 0);
  window.add(255);
  window.add(255);
  EXPECT_FALSE(window.detect(CUTOFF));
}

TEST(DetectionWindowTest, AZeroCutoffStillEndsTheCoolOff) {
  DetectionWindow window;
  window.init(1);
  for (int i = 0; i < DetectionWindow::COOL_OFF_FEATURES; i++)
    window.count_feature(0);
  window.add(1);
  EXPECT_TRUE(window.detect(0));
}

TEST(DetectionWindowTest, ExceedsFollowsTheAverageWithoutTheCoolOff) {
  DetectionWindow window;
  window.init(2);
  window.add(255);
  EXPECT_FALSE(window.exceeds(CUTOFF));  // the other slot of the window is still empty
  window.add(255);
  EXPECT_TRUE(window.exceeds(CUTOFF));  // with the cool-off still running
  window.add(0);
  EXPECT_FALSE(window.exceeds(CUTOFF));
  window.add(CUTOFF + 1);
  window.add(CUTOFF + 1);
  EXPECT_TRUE(window.exceeds(CUTOFF));
  window.add(CUTOFF);
  window.add(CUTOFF);
  EXPECT_FALSE(window.exceeds(CUTOFF));  // an average equal to the cutoff is not above it
}

TEST(DetectionWindowTest, MaximumIsTheHighestProbabilityOfTheWindow) {
  DetectionWindow window;
  window.init(3);
  EXPECT_EQ(window.maximum(), 0);
  window.add(10);
  window.add(200);
  window.add(30);
  EXPECT_EQ(window.maximum(), 200);
  window.add(40);
  window.add(50);
  window.add(60);
  EXPECT_EQ(window.maximum(), 60);  // the old high left the window
}

TEST(DetectionWindowTest, AWindowWithoutMemoryHoldsNothingAndDetectsNothing) {
  DetectionWindow window = ready_window(3);
  window.add(255);

  EXPECT_FALSE(window.init(0));  // a null allocation, as when the heap is short
  window.add(255);
  for (int i = 0; i < DetectionWindow::COOL_OFF_FEATURES; i++)
    window.count_feature(CUTOFF);
  EXPECT_FALSE(window.detect(CUTOFF));
  EXPECT_FALSE(window.exceeds(CUTOFF));
  EXPECT_EQ(window.maximum(), 0);
  EXPECT_EQ(window.average(), 0);
}

}  // namespace esphome::tflite_audio_window::testing
