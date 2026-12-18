#include "seven_segment_ocr.h"

#ifdef USE_SEVEN_SEGMENT_OCR

#include "esphome/core/hal.h"

#include <algorithm>
#include <cmath>

namespace esphome::seven_segment_ocr {

namespace {

// Segment order: A top, B top right, C bottom right, D bottom, E bottom left, F top left, G middle.
// The probes are placed from the digit itself: vertically between its first and last lit row, horizontally on
// its stroke columns, so a crop may be tight or loose.
constexpr uint8_t SEGMENT_COUNT = 7;
// A and D (entries 0 and 3) are probed at the centre of their stroke instead, see stroke_center().
constexpr uint8_t PROBE_Y[SEGMENT_COUNT] PROGMEM = {8, 69, 186, 247, 186, 69, 128};
// PROBE_Y positions are scaled from 0..PROBE_SCALE to the lit rows of the digit.
constexpr int PROBE_SCALE = 255;
constexpr uint8_t SEGMENT_A = 0;
constexpr uint8_t SEGMENT_D = 3;
// A horizontal stroke is at most this fraction of the digit's height thick.
constexpr int MAX_STROKE_DIVISOR = 4;

constexpr uint8_t PIXEL_LIT = 255;
constexpr uint8_t PIXEL_DARK = 0;
// A segment is lit when more than this fraction of its probe window is lit.
constexpr float LIT_RATIO = 0.5f;
// Thresholds as fractions of the image height: a column counts as signal above 1/40 of it, a digit needs a
// column at least 1/3 tall and a run at least 1/30 wide, and a run under a third of the height wide is a "1".
constexpr int MIN_SIGNAL_DIVISOR = 40;
constexpr int MIN_PEAK_DIVISOR = 3;
constexpr int MIN_WIDTH_DIVISOR = 30;
constexpr int MIN_WIDTH_FLOOR = 2;
constexpr int NARROW_DIVISOR = 3;
// The segments of one digit may not touch. A run too low to be a digit but at least 1/5 of the height wide is a
// horizontal stroke, and joins a neighbour that is at most 1/12 of the height away. A digit spans at least half
// the height.
constexpr int BAR_WIDTH_DIVISOR = 5;
constexpr int STROKE_GAP_DIVISOR = 12;
constexpr int MIN_EXTENT_DIVISOR = 2;
// A row belongs to the digit when this many of its pixels are lit, so a single speck does not.
constexpr int MIN_ROW_PIXELS = 2;

// Segment mask of each digit; bit i is set when segment i is lit.
constexpr uint8_t DIGIT_MASKS[10] PROGMEM = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};

/// Fraction of the 3x3 window centred on (x, y) that is lit.
float probe_ratio(const uint8_t *image, int width, int height, int stride, int x, int y) {
  int lit = 0;
  int sampled = 0;
  for (int dy = -1; dy <= 1; dy++) {
    for (int dx = -1; dx <= 1; dx++) {
      const int probe_x = x + dx;
      const int probe_y = y + dy;
      if (probe_x < 0 || probe_x >= width || probe_y < 0 || probe_y >= height)
        continue;
      sampled++;
      if (image[static_cast<size_t>(probe_y) * static_cast<size_t>(stride) + static_cast<size_t>(probe_x)] == PIXEL_LIT)
        lit++;
    }
  }
  // The centre is always inside the image, so at least one pixel is sampled.
  return static_cast<float>(lit) / static_cast<float>(sampled);
}

/// Finds the first and last row of the digit, the rows with at least MIN_ROW_PIXELS lit pixels.
/// Returns false when they span less than half of the image height, which no digit does.
bool lit_extent(const uint8_t *image, int width, int height, int stride, int &top, int &bottom) {
  top = -1;
  bottom = -1;
  for (int y = 0; y < height; y++) {
    const uint8_t *row = image + static_cast<size_t>(y) * static_cast<size_t>(stride);
    if (std::count(row, row + width, PIXEL_LIT) < MIN_ROW_PIXELS)
      continue;
    if (top < 0)
      top = y;
    bottom = y;
  }
  return top >= 0 && (bottom - top + 1) * MIN_EXTENT_DIVISOR >= height;
}

/// Row at the centre of the horizontal stroke that starts at edge_y and runs in direction step (1 down, -1 up)
/// through column x. A stroke may be thin, so its centre is measured instead of being placed proportionally.
int stroke_center(const uint8_t *image, int width, int stride, int x, int edge_y, int step, int max_rows) {
  int rows = 0;
  for (; rows < max_rows; rows++) {
    const uint8_t *row = image + static_cast<size_t>(edge_y + step * rows) * static_cast<size_t>(stride);
    // A speck in the stroke does not end it, so the neighbouring columns count too.
    if (std::count(row + std::max(x - 1, 0), row + std::min(x + 2, width), PIXEL_LIT) == 0)
      break;
  }
  return rows > 0 ? edge_y + step * ((rows - 1) / 2) : edge_y;
}

}  // namespace

bool SevenSegmentOCR::reserve(int width) {
  if (width <= 0)
    return false;
  this->column_sums_ = RAMAllocator<uint16_t>().make_unique_array_for_overwrite(static_cast<size_t>(width));
  this->column_capacity_ = this->column_sums_ != nullptr ? static_cast<size_t>(width) : 0;
  return this->column_sums_ != nullptr;
}

OcrResult SevenSegmentOCR::recognize(uint8_t *image, int width, int height, uint8_t expected_digits) {
  OcrResult result;
  result.expected = expected_digits;
  if (image == nullptr || width <= 0 || height <= 0 || expected_digits == 0)
    return result;
  if (static_cast<size_t>(width) > this->column_capacity_)
    return result;

  // Walk the rows so the pixels are read sequentially, and count the lit pixels of every column.
  std::fill_n(this->column_sums_.get(), width, 0);
  for (int y = 0; y < height; y++) {
    uint8_t *row = image + static_cast<size_t>(y) * width;
    for (int x = 0; x < width; x++) {
      row[x] = row[x] > this->threshold_level_ ? PIXEL_LIT : PIXEL_DARK;
      if (row[x] == PIXEL_LIT)
        this->column_sums_[x]++;
    }
  }

  const uint16_t min_signal = std::max<uint16_t>(1, static_cast<uint16_t>(height / MIN_SIGNAL_DIVISOR));
  const uint16_t min_peak = static_cast<uint16_t>(height / MIN_PEAK_DIVISOR);
  const int min_width = std::max(MIN_WIDTH_FLOOR, height / MIN_WIDTH_DIVISOR);
  const int max_stroke_gap = height / STROKE_GAP_DIVISOR;
  float confidence_sum = 0.0f;
  uint8_t recognised = 0;

  // The digit being assembled from one or more runs of columns.
  int digit_x = -1;
  int digit_end = 0;
  uint16_t digit_peak = 0;
  bool joined = false;
  bool last_bar = false;
  const auto read_digit = [&]() {
    // A decimal point or a short mark can pass the column threshold, but no digit is this short.
    if (digit_x < 0 || (!joined && digit_peak < min_peak))
      return;
    // Count every digit so complete() can tell an aligned crop from one with extra digits.
    if (result.digits < UINT8_MAX)
      result.digits++;
    if (result.digits > expected_digits)
      return;

    const int digit_width = digit_end - digit_x;
    float confidence = 0.0f;
    const bool narrow = digit_width * NARROW_DIVISOR < height;
    const int image_stride = width;
    const int8_t digit = narrow ? recognize_narrow(image + digit_x, digit_width, height, image_stride, confidence)
                                : recognize_digit(image + digit_x, this->column_sums_.get() + digit_x, digit_width,
                                                  height, image_stride, confidence);
    if (digit < 0) {
      result.unknown++;
    } else if (result.overflow || result.value > (UINT32_MAX - static_cast<uint32_t>(digit)) / 10u) {
      result.overflow = true;
    } else {
      result.value = result.value * 10 + static_cast<uint32_t>(digit);
      confidence_sum += confidence;
      recognised++;
    }
  };

  int run_start = -1;
  for (int x = 0; x <= width; x++) {
    const bool signal = (x < width) && (this->column_sums_[x] > min_signal);
    if (signal && run_start < 0) {
      run_start = x;
    } else if (!signal && run_start >= 0) {
      const int start = run_start;
      run_start = -1;
      if (x - start < min_width)
        continue;

      uint16_t peak = 0;
      for (int column = start; column < x; column++)
        peak = std::max(peak, this->column_sums_[column]);
      const bool bar = peak < min_peak && (x - start) * BAR_WIDTH_DIVISOR >= height;
      if (digit_x >= 0 && (bar || last_bar) && start - digit_end <= max_stroke_gap) {
        joined = true;
        digit_peak = std::max(digit_peak, peak);
      } else {
        read_digit();
        digit_x = start;
        digit_peak = peak;
        joined = false;
      }
      digit_end = x;
      last_bar = bar;
    }
  }
  read_digit();

  if (recognised > 0)
    result.confidence = confidence_sum / recognised;
  return result;
}

int8_t SevenSegmentOCR::recognize_narrow(const uint8_t *image, int digit_width, int height, int image_stride,
                                         float &confidence) {
  // The bar may sit anywhere in the crop, so its halves are found from its own rows.
  int top = 0;
  int bottom = 0;
  if (!lit_extent(image, digit_width, height, image_stride, top, bottom)) {
    confidence = 0.0f;
    return -1;
  }
  const int probe_x = digit_width / 2;
  float margin = 0.0f;
  bool complete = true;
  for (uint8_t half = 0; half < 2; half++) {
    const int probe_y = top + (half == 0 ? bottom - top : 2 * (bottom - top)) / NARROW_DIVISOR;
    const float ratio = probe_ratio(image, digit_width, height, image_stride, probe_x, probe_y);
    margin += std::abs(ratio - LIT_RATIO) * 2.0f;
    if (ratio <= LIT_RATIO)
      complete = false;
  }
  confidence = margin / 2.0f;
  return complete ? 1 : -1;
}

int8_t SevenSegmentOCR::recognize_digit(const uint8_t *image, const uint16_t *columns, int digit_width, int height,
                                        int image_stride, float &confidence) {
  // The horizontal strokes span the whole run, so the run width does not say where
  // the vertical strokes are. Use the strongest column of each half for them, which
  // also covers displays whose strokes sit at the outer edges.
  int left_best = -1;
  int right_best = -1;
  int left_sum = 0;
  int right_sum = 0;
  int left_columns = 0;
  int right_columns = 0;
  for (int x = 0; x < digit_width; x++) {
    if (x < digit_width / 2) {
      if (columns[x] > left_best) {
        left_best = columns[x];
        left_sum = x;
        left_columns = 1;
      } else if (columns[x] == left_best) {
        left_sum += x;
        left_columns++;
      }
    } else if (columns[x] > right_best) {
      right_best = columns[x];
      right_sum = x;
      right_columns = 1;
    } else if (columns[x] == right_best) {
      right_sum += x;
      right_columns++;
    }
  }
  // A run is at least two columns wide, so each half holds a column.
  const int left_x = left_sum / left_columns;
  const int right_x = right_sum / right_columns;

  int top = 0;
  int bottom = 0;
  if (!lit_extent(image, digit_width, height, image_stride, top, bottom))
    return -1;
  const int max_stroke = (bottom - top + 1) / MAX_STROKE_DIVISOR;

  uint8_t mask = 0;
  float margin = 0.0f;
  for (uint8_t i = 0; i < SEGMENT_COUNT; i++) {
    const int probe_x = (i == 1 || i == 2) ? right_x : ((i == 4 || i == 5) ? left_x : digit_width / 2);
    int probe_y;
    if (i == SEGMENT_A) {
      probe_y = stroke_center(image, digit_width, image_stride, probe_x, top, 1, max_stroke);
    } else if (i == SEGMENT_D) {
      probe_y = stroke_center(image, digit_width, image_stride, probe_x, bottom, -1, max_stroke);
    } else {
      const int offset = static_cast<int>(progmem_read_byte(&PROBE_Y[i])) * (bottom - top);
      probe_y = top + (offset + PROBE_SCALE / 2) / PROBE_SCALE;
    }
    const float ratio = probe_ratio(image, digit_width, height, image_stride, probe_x, probe_y);
    margin += std::abs(ratio - LIT_RATIO) * 2.0f;
    if (ratio > LIT_RATIO)
      mask |= static_cast<uint8_t>(1 << i);
  }
  confidence = margin / static_cast<float>(SEGMENT_COUNT);
  for (uint8_t i = 0; i < 10; i++) {
    if (progmem_read_byte(&DIGIT_MASKS[i]) == mask)
      return static_cast<int8_t>(i);
  }
  return -1;
}

}  // namespace esphome::seven_segment_ocr

#endif  // USE_SEVEN_SEGMENT_OCR
