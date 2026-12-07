#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/tflite_ctc/tflite_ctc.h"

namespace esphome::tflite_ctc::testing {

namespace {
constexpr size_t CLASSES = 3;

/// Decode a matrix whose best class at each step is the given one.
std::vector<uint16_t> decode(const std::vector<size_t> &best, size_t blank) {
  std::vector<uint16_t> ids(best.size());
  ids.resize(ctc_greedy_decode(ids.data(), best.size(), CLASSES, blank,
                               [&](size_t index) { return index % CLASSES == best[index / CLASSES] ? 1.0f : -1.0f; }));
  return ids;
}
}  // namespace

TEST(CtcDecoderTest, RepeatsCollapseAndBlanksAreDropped) {
  EXPECT_EQ(decode({2, 0, 0, 2, 1, 1, 2}, 2), (std::vector<uint16_t>{0, 1}));
}

TEST(CtcDecoderTest, ABlankSeparatesARepeatedClass) { EXPECT_EQ(decode({0, 2, 0}, 2), (std::vector<uint16_t>{0, 0})); }

TEST(CtcDecoderTest, TheBlankMayBeTheFirstClass) {
  EXPECT_EQ(decode({0, 1, 0, 2, 2}, 0), (std::vector<uint16_t>{1, 2}));
}

TEST(CtcDecoderTest, OnlyBlanksDecodeToNothing) { EXPECT_TRUE(decode({2, 2, 2}, 2).empty()); }

TEST(CtcDecoderTest, EveryStepCanProduceAnId) {
  EXPECT_EQ(decode({0, 1, 0, 1}, 2), (std::vector<uint16_t>{0, 1, 0, 1}));
}

TEST(CtcDecoderTest, ANanScoreFailsTheDecode) {
  uint16_t ids[2];
  for (const size_t nan_at : {0u, 2u, 3u}) {
    EXPECT_EQ(ctc_greedy_decode(ids, 2, CLASSES, 2, [nan_at](size_t index) { return index == nan_at ? NAN : 0.0f; }),
              CTC_NAN_SCORE)
        << nan_at;
  }
  // The log of a zero probability is a score like any other.
  EXPECT_EQ(ctc_greedy_decode(ids, 2, CLASSES, 2, [](size_t index) { return index % CLASSES == 0 ? 0.0f : -INFINITY; }),
            1u);
}

TEST(CtcDecoderTest, ALabelListLeavesOutTheBlank) {
  EXPECT_EQ(ctc_label_index(0, 2), 0u);
  EXPECT_EQ(ctc_label_index(1, 0), 0u);
  EXPECT_EQ(ctc_label_index(2, 0), 1u);
  EXPECT_EQ(ctc_label_index(0, 1), 0u);
  EXPECT_EQ(ctc_label_index(2, 1), 1u);
}

TEST(CtcDecoderTest, LabelsAreJoinedWhileTheyFitWhole) {
  const char *const labels[] = {"ab", "c"};
  const uint16_t ids[] = {0, 1, 0};
  char out[8];
  EXPECT_EQ(ctc_join_labels(out, sizeof(out), ids, 3, labels, 2), 5u);
  EXPECT_STREQ(out, "abcab");
  // Cut short: the length of the whole text tells the caller.
  EXPECT_EQ(ctc_join_labels(out, 5, ids, 3, labels, 2), 5u);
  EXPECT_STREQ(out, "abc");
  EXPECT_EQ(ctc_join_labels(out, 1, ids, 3, labels, 2), 5u);
  EXPECT_STREQ(out, "");
  EXPECT_EQ(ctc_join_labels(out, 0, ids, 3, labels, 2), 5u);
}

TEST(CtcDecoderTest, ALaterShorterLabelDoesNotFollowOneThatWasLeftOut) {
  const char *const labels[] = {"abc", "d"};
  const uint16_t ids[] = {1, 0, 1};
  char out[3];
  EXPECT_EQ(ctc_join_labels(out, sizeof(out), ids, 3, labels, 2), 5u);
  EXPECT_STREQ(out, "d");
}

TEST(CtcDecoderTest, ScoresNeedDataAndAUsableScale) {
  const uint8_t data[1] = {0};
  EXPECT_EQ(ctc_data_error(data, false, 0.0f), nullptr);
  EXPECT_EQ(ctc_data_error(data, true, 0.5f), nullptr);
  EXPECT_NE(ctc_data_error(nullptr, false, 0.0f), nullptr);
  EXPECT_NE(ctc_data_error(data, true, 0.0f), nullptr);
  EXPECT_NE(ctc_data_error(data, true, -1.0f), nullptr);
  EXPECT_NE(ctc_data_error(data, true, NAN), nullptr);
}

TEST(CtcDecoderTest, OnlyTheShapeTheBuffersWereSizedForIsDecoded) {
  const int fits[] = {1, 49, 4};
  EXPECT_EQ(ctc_shape_error(fits, 3, 4, 49), nullptr);
  EXPECT_NE(ctc_shape_error(fits, 2, 4, 49), nullptr);  // rank
  EXPECT_NE(ctc_shape_error(fits, 3, 3, 49), nullptr);  // more classes than there are labels for
  EXPECT_NE(ctc_shape_error(fits, 3, 5, 49), nullptr);
  EXPECT_NE(ctc_shape_error(fits, 3, 4, 48), nullptr);  // steps beyond the buffer
  const int batch[] = {2, 49, 4};
  EXPECT_NE(ctc_shape_error(batch, 3, 4, 49), nullptr);
  const int empty[] = {1, 0, 4};
  EXPECT_NE(ctc_shape_error(empty, 3, 4, 49), nullptr);
}

}  // namespace esphome::tflite_ctc::testing
