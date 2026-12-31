#include <gtest/gtest.h>

#include "esphome/components/ssd1325_base/ssd1325_base.h"

namespace esphome::ssd1325_base::testing {

class FakeSSD1325 final : public SSD1325 {
 public:
  display::DisplayType display_type() { return this->get_display_type(); }

 protected:
  void command(uint8_t /*value*/) override {}
  void write_display_data() override {}
};

TEST(SSD1325Test, ReportsGrayscaleDisplayType) {
  FakeSSD1325 display;
  EXPECT_EQ(display.display_type(), display::DISPLAY_TYPE_GRAYSCALE);
}

}  // namespace esphome::ssd1325_base::testing
