#ifdef USE_HOST

#include <gtest/gtest.h>

#include <array>
#include <utility>
#include <vector>

#include "esphome/components/epaper_parallel/gray4_canvas.h"

namespace esphome::epaper_parallel::testing {

static constexpr int WIDTH = 16;
static constexpr int HEIGHT = 10;
static constexpr std::array<int, 4> ROTATIONS{0, 90, 180, 270};

class Gray4CanvasTest : public ::testing::Test {
 protected:
  std::vector<uint8_t> pixels_ = std::vector<uint8_t>(WIDTH * HEIGHT / 2, 0xFF);
  std::vector<uint8_t> expected_ = std::vector<uint8_t>(WIDTH * HEIGHT / 2, 0xFF);
  Gray4Canvas canvas_;
  Gray4Canvas reference_;

  void SetUp() override {
    this->canvas_.init(this->pixels_.data(), WIDTH, HEIGHT);
    this->reference_.init(this->expected_.data(), WIDTH, HEIGHT);
  }

  uint8_t level_at_(int x, int y) const {
    const uint8_t byte = this->pixels_[y * WIDTH / 2 + x / 2];
    return (x & 1) ? byte >> 4 : byte & 0x0F;
  }

  // Where DisplayBuffer::draw_pixel_at() puts a rotated pixel on the panel
  static std::pair<int, int> display_buffer_position(int x, int y, int degrees) {
    switch (degrees) {
      case 90:
        return {WIDTH - y - 1, x};
      case 180:
        return {WIDTH - x - 1, HEIGHT - y - 1};
      case 270:
        return {y, HEIGHT - x - 1};
      default:
        return {x, y};
    }
  }
};

// A configured mirror applies to the panel position that the rotation gives
TEST_F(Gray4CanvasTest, RotationMatchesDisplayBuffer) {
  // Every combination of TRANSFORM_MIRROR_X and TRANSFORM_MIRROR_Y
  for (uint8_t mirror = 0; mirror != 4; mirror++) {
    for (int degrees : ROTATIONS) {
      this->canvas_.set_transform(Gray4Canvas::rotated(mirror, degrees));
      const int w = this->canvas_.get_width();
      const int h = this->canvas_.get_height();
      EXPECT_EQ(w, degrees % 180 ? HEIGHT : WIDTH);
      EXPECT_EQ(h, degrees % 180 ? WIDTH : HEIGHT);
      for (auto [col, row] : {std::pair{0, 0}, {w - 1, 0}, {0, h - 1}, {w - 1, h - 1}, {3, 2}}) {
        this->canvas_.fill(15);
        this->canvas_.draw_pixel(col, row, 0);
        auto [px, py] = display_buffer_position(col, row, degrees);
        if (mirror & TRANSFORM_MIRROR_X)
          px = WIDTH - px - 1;
        if (mirror & TRANSFORM_MIRROR_Y)
          py = HEIGHT - py - 1;
        EXPECT_EQ(this->level_at_(px, py), 0)
            << "mirror " << int(mirror) << " rotation " << degrees << " at " << col << "," << row;
      }
    }
  }
}

TEST_F(Gray4CanvasTest, PixelsOutsideTheImageAreIgnored) {
  for (int degrees : ROTATIONS) {
    this->canvas_.set_transform(Gray4Canvas::rotated(TRANSFORM_MIRROR_X, degrees));
    this->canvas_.fill(15);
    const int w = this->canvas_.get_width();
    const int h = this->canvas_.get_height();
    for (auto [col, row] : {std::pair{-1, 0}, {0, -1}, {w, 0}, {0, h}})
      this->canvas_.draw_pixel(col, row, 0);
    EXPECT_EQ(this->pixels_, std::vector<uint8_t>(WIDTH * HEIGHT / 2, 0xFF)) << "rotation " << degrees;
  }
}

TEST_F(Gray4CanvasTest, LevelsFollowLuminance) {
  EXPECT_EQ(Gray4Canvas::color_to_level(Color::BLACK), 0);
  EXPECT_EQ(Gray4Canvas::color_to_level(Color::WHITE), 15);
  EXPECT_EQ(Gray4Canvas::color_to_level(Color(128, 128, 128)), 8);
}

// A block drawn by draw_rgb565() must match drawing each of its pixels, for every transform and byte order
TEST_F(Gray4CanvasTest, Rgb565BlockMatchesPerPixelDrawing) {
  uint32_t pattern = 1;
  for (uint8_t transform = 0; transform != 8; transform++) {
    for (bool big_endian : {false, true}) {
      this->canvas_.set_transform(transform);
      this->reference_.set_transform(transform);
      const int w = this->canvas_.get_width();
      const int h = this->canvas_.get_height();
      // The whole image, and blocks with odd and even starts and sizes, some cut from a larger source
      for (auto [x0, y0, bw, bh, x_offset, y_offset, x_pad] :
           {std::array{0, 0, w, h, 0, 0, 0}, std::array{1, 2, w - 3, h - 4, 2, 1, 3},
            std::array{2, 1, w - 5, h - 3, 1, 0, 0}, std::array{0, 1, w - 1, h - 2, 0, 0, 1},
            std::array{3, 3, 1, 1, 0, 0, 0}, std::array{1, 0, 2, h, 0, 0, 0}}) {
        const int stride = x_offset + bw + x_pad;
        std::vector<uint8_t> source((y_offset + bh) * stride * 2);
        // Varied bytes, so every gray level and both nibbles of each byte occur
        for (auto &byte : source) {
          pattern = pattern * 1103515245 + 12345;
          byte = pattern >> 16;
        }
        this->canvas_.fill(5);
        this->reference_.fill(5);
        this->canvas_.draw_rgb565(x0, y0, bw, bh, source.data(), big_endian, x_offset, y_offset, x_pad);
        for (int y = 0; y != bh; y++) {
          for (int x = 0; x != bw; x++) {
            const uint8_t *p = &source[((y_offset + y) * stride + x_offset + x) * 2];
            const uint16_t value = big_endian ? (p[0] << 8) | p[1] : (p[1] << 8) | p[0];
            const Color color = display::ColorUtil::to_color(value, display::COLOR_BITNESS_565);
            this->reference_.draw_pixel(x0 + x, y0 + y, Gray4Canvas::color_to_level(color));
          }
        }
        EXPECT_EQ(this->pixels_, this->expected_)
            << "transform " << int(transform) << (big_endian ? " big" : " little") << " endian, block at " << x0;
      }
    }
  }
}

TEST(Gray4CanvasLevel, WhiteChannelColorsAreGray) {
  EXPECT_EQ(Gray4Canvas::color_to_level(Color(0, 0, 0, 128)), 8);
  EXPECT_EQ(Gray4Canvas::color_to_level(Color(0, 0, 0, 255)), 15);
  EXPECT_EQ(Gray4Canvas::color_to_level(Color(255, 255, 255, 0)), 15);
  EXPECT_EQ(Gray4Canvas::color_to_level(Color(0, 0, 0, 0)), 0);
}

}  // namespace esphome::epaper_parallel::testing

#endif  // USE_HOST
