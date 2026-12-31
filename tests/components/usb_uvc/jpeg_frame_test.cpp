#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/usb_uvc/jpeg_frame.h"

namespace esphome::usb_uvc::testing {

static std::vector<uint8_t> frame(size_t trailing, uint8_t fill = 0x00) {
  std::vector<uint8_t> data{0xFF, 0xD8, 0x12, 0xFF, 0x00, 0x34, 0xFF, 0xD9};
  data.insert(data.end(), trailing, fill);
  return data;
}

class JpegTrailingBytes : public ::testing::TestWithParam<size_t> {};

TEST_P(JpegTrailingBytes, FrameIsComplete) {
  const auto zeros = frame(GetParam());
  EXPECT_TRUE(is_complete_jpeg(zeros.data(), zeros.size()));
  const auto alignment = frame(GetParam(), 0xA5);
  EXPECT_TRUE(is_complete_jpeg(alignment.data(), alignment.size()));
}

INSTANTIATE_TEST_SUITE_P(UsbUvc, JpegTrailingBytes, ::testing::Values(0, 1, 2, 3, 16, MAX_JPEG_TRAILING_BYTES));

TEST(UsbUvcJpeg, TooMuchTrailingDataIsDropped) {
  const auto data = frame(MAX_JPEG_TRAILING_BYTES + 1);
  EXPECT_FALSE(is_complete_jpeg(data.data(), data.size()));
}

TEST(UsbUvcJpeg, FrameWithoutEndMarkerIsDropped) {
  // Cut short: the data ends before the end marker
  std::vector<uint8_t> data{0xFF, 0xD8, 0x12, 0xFF, 0x00, 0x34, 0x56, 0x78};
  EXPECT_FALSE(is_complete_jpeg(data.data(), data.size()));
  data.insert(data.end(), 16, 0x00);
  EXPECT_FALSE(is_complete_jpeg(data.data(), data.size()));
}

TEST(UsbUvcJpeg, FrameWithoutStartMarkerIsDropped) {
  auto data = frame(0);
  data[1] = 0x00;
  EXPECT_FALSE(is_complete_jpeg(data.data(), data.size()));
}

TEST(UsbUvcJpeg, ShortestFrame) {
  const std::vector<uint8_t> markers{0xFF, 0xD8, 0xFF, 0xD9};
  EXPECT_TRUE(is_complete_jpeg(markers.data(), markers.size()));
  // The start marker does not count as the end marker
  const std::vector<uint8_t> start_only{0xFF, 0xD8, 0xD9, 0x00};
  EXPECT_FALSE(is_complete_jpeg(start_only.data(), start_only.size()));
  EXPECT_FALSE(is_complete_jpeg(markers.data(), 3));
}

}  // namespace esphome::usb_uvc::testing
