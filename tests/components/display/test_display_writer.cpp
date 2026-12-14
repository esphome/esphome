#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <type_traits>

#include "esphome/components/display/display.h"

namespace esphome::display::testing {

namespace {
int stateless_calls = 0;

class StubDisplay : public Display {
 public:
  void draw_pixel_at(int, int, Color) override {}
  void update() override {}
  DisplayType get_display_type() override { return DisplayType::DISPLAY_TYPE_COLOR; }
  int get_width_internal() override { return 1; }
  int get_height_internal() override { return 1; }
};
}  // namespace

static_assert(std::is_trivially_copyable_v<display_writer_t>, "copies must not allocate");
static_assert(sizeof(display_writer_t) == 2 * sizeof(void *));

struct Counter {
  int calls{0};
  display_writer_t writer() {
    return [this](Display &) { this->calls++; };
  }
};

TEST(DisplayWriter, EmptyWriterDoesNothing) {
  StubDisplay display;
  display_writer_t writer;
  EXPECT_FALSE(writer.has_value());
  writer.call(display);
}

TEST(DisplayWriter, StatelessLambda) {
  StubDisplay display;
  stateless_calls = 0;
  display_writer_t writer = [](Display &) { stateless_calls++; };
  ASSERT_TRUE(writer.has_value());
  writer(display);
  EXPECT_EQ(stateless_calls, 1);
}

TEST(DisplayWriter, ThisLambdaAndCopies) {
  StubDisplay display;
  Counter counter;
  display_writer_t writer = counter.writer();
  display_writer_t copy = writer;
  display_writer_t moved = std::move(copy);
  writer(display);
  moved(display);
  (*moved)(display);
  EXPECT_EQ(counter.calls, 3);
}

TEST(DisplayWriter, LargeCaptureAndStdFunction) {
  StubDisplay display;
  int calls = 0;
  std::array<int, 4> pad{1, 2, 3, 4};
  display_writer_t large = [&calls, pad](Display &) { calls += pad[3]; };
  std::function<void(Display &)> fn = [&calls](Display &) { calls += 10; };
  display_writer_t from_function = fn;
  display_writer_t large_copy = large;
  large(display);
  large_copy(display);
  from_function(display);
  EXPECT_EQ(calls, 18);
}

}  // namespace esphome::display::testing
