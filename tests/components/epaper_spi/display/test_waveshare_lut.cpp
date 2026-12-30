#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "../common.h"
#include "esphome/components/epaper_spi/epaper_waveshare.h"

namespace esphome::epaper_spi::testing {
namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint8_t LUT[] = {0x11, 0x12};
constexpr uint8_t PARTIAL_LUT[] = {0x21, 0x22, 0x23};

/// Reaches the protected steps of the driver, which is final and cannot be derived from.
class Access : public EPaperBase {
 public:
  static void install(EPaperBase &display, spi::SPIDelegate *delegate) { display.*(&Access::delegate_) = delegate; }
  static void update(EPaperBase &display, bool partial) {
    (display.*(&Access::initialise))(partial);
    (display.*(&Access::refresh_screen))(partial);
  }
};

bool sent(const RecordingDelegate &bus, uint8_t command) {
  return std::find(bus.commands.begin(), bus.commands.end(), command) != bus.commands.end();
}

/// A panel with its own full LUT gets that LUT, and a refresh that does not replace it.
TEST(EpaperWaveshareLut, FullUpdateSendsTheLut) {
  RecordingPin dc;
  EpaperWaveshare display("test", 16, 1, nullptr, 0, LUT, sizeof(LUT), PARTIAL_LUT, sizeof(PARTIAL_LUT));
  RecordingDelegate bus(&dc);
  display.set_dc_pin(&dc);
  Access::install(display, &bus);

  Access::update(display, false);
  EXPECT_EQ(bus.data[0x32], (Bytes{0x11, 0x12}));
  EXPECT_EQ(bus.data[0x22], (Bytes{0xC7}));
}

/// Without a full LUT nothing is written to the LUT register, and the refresh loads the panel's own waveform.
TEST(EpaperWaveshareLut, FullUpdateWithoutLutUsesThePanelWaveform) {
  RecordingPin dc;
  EpaperWaveshare display("test", 16, 1, nullptr, 0, nullptr, 0, PARTIAL_LUT, sizeof(PARTIAL_LUT));
  RecordingDelegate bus(&dc);
  display.set_dc_pin(&dc);
  Access::install(display, &bus);

  Access::update(display, false);
  EXPECT_FALSE(sent(bus, 0x32));
  EXPECT_EQ(bus.data[0x22], (Bytes{0xF7}));

  bus.clear();
  Access::update(display, true);
  EXPECT_EQ(bus.data[0x32], (Bytes{0x21, 0x22, 0x23}));
  EXPECT_EQ(bus.data[0x22], (Bytes{0xC0, 0x0F}));
}

}  // namespace
}  // namespace esphome::epaper_spi::testing
