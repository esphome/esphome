#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <vector>

#include "esphome/components/tflite_detection/input_detection.h"

namespace esphome::tflite_detection::testing {

namespace {
Detection make_box(float score, int class_id, float x_min, float y_min, float x_max, float y_max) {
  Detection detection;
  detection.score = score;
  detection.class_id = class_id;
  detection.x_min = x_min;
  detection.y_min = y_min;
  detection.x_max = x_max;
  detection.y_max = y_max;
  return detection;
}

Detection full_frame(float score, int class_id = 0) { return make_box(score, class_id, 0.0f, 0.0f, 1.0f, 1.0f); }

Detection small_box(float score, int class_id = 0) { return make_box(score, class_id, 0.2f, 0.2f, 0.4f, 0.4f); }

std::vector<Detection> select(const std::vector<Detection> &candidates, size_t cap) {
  std::vector<Detection> kept(cap);
  kept.resize(select_detections(kept.data(), cap, 0.5f, candidates.size(), [&](size_t index, Detection &detection) {
    detection = candidates[index];
    return true;
  }));
  return kept;
}
}  // namespace

// An overlapping pair must not fill the cap and hide a distinct detection.
TEST(DetectionDecoder, CapAppliesAfterSuppression) {
  const auto kept = select({full_frame(0.9f), full_frame(0.8f), small_box(0.7f)}, 2);

  ASSERT_EQ(kept.size(), 2u);
  EXPECT_FLOAT_EQ(kept[0].score, 0.9f);
  EXPECT_FLOAT_EQ(kept[1].score, 0.7f);
}

// A suppressed box suppresses nothing, whatever order the candidates arrive in.
TEST(DetectionDecoder, SuppressedBoxDoesNotSuppress) {
  const auto kept = select({make_box(0.8f, 0, 0.0f, 0.0f, 0.7f, 1.0f), make_box(0.7f, 0, 0.0f, 0.0f, 0.45f, 1.0f),
                            make_box(0.9f, 0, 0.0f, 0.0f, 1.0f, 1.0f)},
                           3);

  ASSERT_EQ(kept.size(), 2u);
  EXPECT_FLOAT_EQ(kept[0].score, 0.9f);
  EXPECT_FLOAT_EQ(kept[1].score, 0.7f);
}

// Equal scores are each considered once.
TEST(DetectionDecoder, EqualScoresAreNotRepeated) {
  const auto kept = select({make_box(0.9f, 0, 0.0f, 0.0f, 0.2f, 0.2f), make_box(0.9f, 0, 0.3f, 0.3f, 0.5f, 0.5f)}, 4);

  ASSERT_EQ(kept.size(), 2u);
  EXPECT_FLOAT_EQ(kept[0].score, 0.9f);
  EXPECT_FLOAT_EQ(kept[1].score, 0.9f);
}

// Distinct boxes are capped to the best ones.
TEST(DetectionDecoder, CapKeepsTheBestBoxes) {
  const auto kept = select({make_box(0.7f, 0, 0.6f, 0.6f, 0.8f, 0.8f), make_box(0.9f, 0, 0.0f, 0.0f, 0.2f, 0.2f),
                            make_box(0.8f, 0, 0.3f, 0.3f, 0.5f, 0.5f)},
                           2);

  ASSERT_EQ(kept.size(), 2u);
  EXPECT_FLOAT_EQ(kept[0].score, 0.9f);
  EXPECT_FLOAT_EQ(kept[1].score, 0.8f);
}

// Overlap only suppresses boxes of the same class.
TEST(DetectionDecoder, DifferentClassesAreNotSuppressed) {
  const auto kept = select({full_frame(0.9f, 0), full_frame(0.8f, 1)}, 2);

  ASSERT_EQ(kept.size(), 2u);
  EXPECT_FLOAT_EQ(kept[0].score, 0.9f);
  EXPECT_FLOAT_EQ(kept[1].score, 0.8f);
}

TEST(YoloCandidateTest, TheScoreIsObjectnessTimesTheBestClass) {
  const std::vector<float> fields{0.5f, 0.4f, 0.2f, 0.4f, 0.8f, 0.1f, 0.9f, 0.3f};
  Detection detection;
  ASSERT_TRUE(yolo_candidate([&](size_t field) { return fields[field]; }, 3, true, 0.5f, detection));
  EXPECT_EQ(detection.class_id, 1);
  EXPECT_FLOAT_EQ(detection.score, 0.72f);
  EXPECT_FLOAT_EQ(detection.x_min, 0.4f);
  EXPECT_FLOAT_EQ(detection.x_max, 0.6f);
  EXPECT_FLOAT_EQ(detection.y_min, 0.2f);
  EXPECT_FLOAT_EQ(detection.y_max, 0.6f);
}

TEST(YoloCandidateTest, WithoutObjectnessTheClassesFollowTheBox) {
  const std::vector<float> fields{0.5f, 0.5f, 1.0f, 1.0f, 0.2f, 0.7f};
  Detection detection;
  ASSERT_TRUE(yolo_candidate([&](size_t field) { return fields[field]; }, 2, false, 0.5f, detection));
  EXPECT_EQ(detection.class_id, 1);
  EXPECT_FLOAT_EQ(detection.score, 0.7f);
}

TEST(YoloCandidateTest, ANanClassScoreDoesNotHideTheOthers) {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const std::vector<float> fields{0.5f, 0.5f, 1.0f, 1.0f, nan, 0.8f};
  Detection detection;
  ASSERT_TRUE(yolo_candidate([&](size_t field) { return fields[field]; }, 2, false, 0.5f, detection));
  EXPECT_EQ(detection.class_id, 1);
  EXPECT_FLOAT_EQ(detection.score, 0.8f);
}

TEST(YoloCandidateTest, OnlyNanClassScoresAreSkipped) {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const std::vector<float> fields{0.5f, 0.5f, 1.0f, 1.0f, nan, nan};
  Detection detection;
  EXPECT_FALSE(yolo_candidate([&](size_t field) { return fields[field]; }, 2, false, 0.5f, detection));
}

TEST(YoloCandidateTest, ALowScoreIsSkipped) {
  const std::vector<float> fields{0.5f, 0.5f, 1.0f, 1.0f, 0.6f, 0.6f};
  Detection detection;
  EXPECT_FALSE(yolo_candidate([&](size_t field) { return fields[field]; }, 1, true, 0.5f, detection));
}

TEST(YoloCandidateTest, ALowObjectnessSkipsTheClassScores) {
  size_t highest_field_read = 0;
  Detection detection;
  EXPECT_FALSE(yolo_candidate(
      [&](size_t field) {
        highest_field_read = std::max(highest_field_read, field);
        return 0.1f;
      },
      80, true, 0.5f, detection));
  EXPECT_EQ(highest_field_read, 4u);
}

namespace {
constexpr TensorTypeCodes TYPES{1, 3, 9, 2};

/// The members of TfLiteTensor the readers use.
struct FakeTensor {
  struct Dims {
    int size;
    int data[3];
  };
  int type;
  Dims *dims;
  union {
    void *raw;
    float *f;
    uint8_t *uint8;
    int8_t *int8;
    int32_t *i32;
  } data;
  struct {
    float scale;
    int zero_point;
  } params;
};

/// Decodes two candidates, each {x, y, width, height, (objectness,) two class scores} in quarters,
/// from a quantized tensor in the layout of @p format, with scale 1/4.
template<typename Element>
std::vector<Detection> decode_quantized(DetectionFormat format, int type, int zero_point,
                                        const std::vector<std::vector<int>> &candidates) {
  const int fields = candidates[0].size();
  const int rows = candidates.size();
  const bool v5 = format == DetectionFormat::DETECTION_FORMAT_YOLOV5;
  std::vector<Element> values(fields * rows);
  for (int c = 0; c < rows; c++) {
    for (int f = 0; f < fields; f++)
      values[v5 ? c * fields + f : f * rows + c] = static_cast<Element>(candidates[c][f] + zero_point);
  }
  FakeTensor::Dims dims{3, {1, v5 ? rows : fields, v5 ? fields : rows}};
  FakeTensor tensor{type, &dims, {values.data()}, {0.25f, zero_point}};
  std::vector<Detection> kept(4);
  std::vector<Detection> pool(16);
  size_t count = 0;
  EXPECT_TRUE(decode_yolo_tensor(&tensor, TYPES, format, 0.5f, 0.5f, kept.data(), kept.size(), pool.data(), pool.size(),
                                 count));
  kept.resize(count);
  return kept;
}

void expect_two_boxes(const std::vector<Detection> &kept) {
  ASSERT_EQ(kept.size(), 2u);
  // The better score comes first: the second candidate, class 1, centered at (2, 2) with size 1x1.
  EXPECT_EQ(kept[0].class_id, 1);
  EXPECT_FLOAT_EQ(kept[0].score, 1.0f);
  EXPECT_FLOAT_EQ(kept[0].x_min, 1.5f);
  EXPECT_FLOAT_EQ(kept[0].y_max, 2.5f);
  EXPECT_EQ(kept[1].class_id, 0);
  EXPECT_FLOAT_EQ(kept[1].score, 0.75f);
  EXPECT_FLOAT_EQ(kept[1].x_max, 0.75f);
  EXPECT_FLOAT_EQ(kept[1].y_min, 0.0f);
}

const std::vector<std::vector<int>> V5_CANDIDATES{{2, 2, 2, 4, 4, 3, 1}, {8, 8, 4, 4, 4, 1, 4}};
const std::vector<std::vector<int>> V8_CANDIDATES{{2, 2, 2, 4, 3, 1}, {8, 8, 4, 4, 1, 4}};
}  // namespace

TEST(YoloTensorTest, Yolov5ReadsOneCandidatePerRow) {
  expect_two_boxes(decode_quantized<int8_t>(DetectionFormat::DETECTION_FORMAT_YOLOV5, TYPES.int8, -20, V5_CANDIDATES));
  expect_two_boxes(
      decode_quantized<uint8_t>(DetectionFormat::DETECTION_FORMAT_YOLOV5, TYPES.uint8, 100, V5_CANDIDATES));
}

TEST(YoloTensorTest, Yolov8ReadsOneCandidatePerColumn) {
  expect_two_boxes(decode_quantized<int8_t>(DetectionFormat::DETECTION_FORMAT_YOLOV8, TYPES.int8, -20, V8_CANDIDATES));
  expect_two_boxes(
      decode_quantized<uint8_t>(DetectionFormat::DETECTION_FORMAT_YOLOV8, TYPES.uint8, 100, V8_CANDIDATES));
}

TEST(YoloTensorTest, AnUnusableTensorIsRejected) {
  float values[12]{};
  FakeTensor::Dims dims{3, {1, 2, 6}};
  FakeTensor tensor{TYPES.float32, &dims, {values}, {1.0f, 0}};
  Detection kept[1];
  Detection pool[4];
  size_t count = 1;
  const auto decode = [&](DetectionFormat format) {
    return decode_yolo_tensor(&tensor, TYPES, format, 0.5f, 0.5f, kept, 1, pool, 4, count);
  };
  EXPECT_TRUE(decode(DetectionFormat::DETECTION_FORMAT_YOLOV5));
  EXPECT_EQ(count, 0u);
  // yolov8 reads the same shape as two fields per candidate, too few for a box and a class.
  EXPECT_FALSE(decode(DetectionFormat::DETECTION_FORMAT_YOLOV8));
  tensor.type = 4;  // int64
  EXPECT_FALSE(decode(DetectionFormat::DETECTION_FORMAT_YOLOV5));
  tensor.type = TYPES.float32;
  dims.data[0] = 2;
  EXPECT_FALSE(decode(DetectionFormat::DETECTION_FORMAT_YOLOV5));
}

// The pool keeps the best candidates in descending order and drops the worst when full.
TEST(YoloPoolTest, DuplicatesOfOneObjectDoNotPushOutAnother) {
  Detection pool[3];
  size_t count = 0;
  bool distinct = false;
  Detection near;
  near.x_max = 0.4f;
  near.y_max = 0.4f;
  // More overlapping candidates than the pool holds, rising so each replaces the one before.
  for (float score : {0.80f, 0.85f, 0.90f, 0.95f, 0.70f}) {
    near.score = score;
    count = keep_distinct(pool, count, 3, 0.5f, near, distinct);
  }
  Detection far = near;
  far.x_min = far.y_min = 0.6f;
  far.x_max = far.y_max = 0.9f;
  far.score = 0.6f;
  count = keep_distinct(pool, count, 3, 0.5f, far, distinct);
  ASSERT_EQ(count, 2u);
  EXPECT_FLOAT_EQ(pool[0].score, 0.95f);
  EXPECT_FLOAT_EQ(pool[1].score, 0.6f);

  Detection other_class = near;
  other_class.class_id = 1;
  other_class.score = 0.5f;
  EXPECT_EQ(keep_distinct(pool, count, 3, 0.5f, other_class, distinct), 3u);
}

TEST(YoloPoolTest, ASuppressedBoxDoesNotEvictAnotherWhileThereIsRoom) {
  // b overlaps a and c, which do not overlap each other.
  Detection a;
  a.x_max = a.y_max = 0.4f;
  a.score = 0.80f;
  Detection b = a;
  b.x_min = 0.1f;
  b.x_max = 0.5f;
  b.score = 0.90f;
  Detection c = a;
  c.x_min = 0.2f;
  c.x_max = 0.6f;
  c.score = 0.95f;
  Detection pool[4];
  size_t count = 0;
  bool distinct = false;
  for (const Detection &candidate : {a, b, c})
    count = keep_distinct(pool, count, 4, 0.5f, candidate, distinct);
  Detection selected[4];
  const size_t kept = select_detections(selected, 4, 0.5f, count, [&pool](size_t index, Detection &detection) {
    detection = pool[index];
    return true;
  });
  ASSERT_EQ(kept, 2u);
  EXPECT_FLOAT_EQ(selected[0].score, 0.95f);
  EXPECT_FLOAT_EQ(selected[1].score, 0.80f);
}

TEST(YoloPoolTest, AFullPoolWithoutOverlapsIsNotCheckedAgainUntilABoxEnters) {
  Detection pool[2];
  size_t count = 0;
  bool distinct = false;
  auto add = [&](int class_id, float score) {
    Detection candidate;
    candidate.x_max = candidate.y_max = 0.4f;
    candidate.class_id = class_id;  // boxes of different classes never suppress each other
    candidate.score = score;
    count = keep_distinct(pool, count, 2, 0.5f, candidate, distinct);
  };
  add(0, 0.9f);
  add(1, 0.8f);
  EXPECT_FALSE(distinct);
  add(2, 0.5f);  // no room and nothing to drop
  EXPECT_TRUE(distinct);
  add(3, 0.95f);
  EXPECT_FALSE(distinct);
  ASSERT_EQ(count, 2u);
  EXPECT_FLOAT_EQ(pool[1].score, 0.9f);
}

TEST(YoloPoolTest, KeepsTheBestCandidates) {
  Detection pool[3];
  size_t count = 0;
  for (float score : {0.6f, 0.9f, 0.7f, 0.5f, 0.8f}) {
    Detection candidate;
    candidate.score = score;
    count = keep_best(pool, count, 3, candidate);
  }
  ASSERT_EQ(count, 3u);
  EXPECT_FLOAT_EQ(pool[0].score, 0.9f);
  EXPECT_FLOAT_EQ(pool[1].score, 0.8f);
  EXPECT_FLOAT_EQ(pool[2].score, 0.7f);
}

}  // namespace esphome::tflite_detection::testing
