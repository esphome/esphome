#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/sm300d2/sm300d2.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/helpers.h"
#include "../common.h"

namespace esphome::sm300d2::testing {

namespace {

// A 17-byte frame as the sensor sends it on its own: the given CO2 reading, the given humidity plus 0.2 %, and the
// other readings of the example in the module's documentation. frame(2300) is that example (48.2 %), checksum 0x18.
std::vector<uint8_t> frame(uint16_t co2, uint8_t humidity = 48) {
  const uint8_t high = co2 >> 8;
  const uint8_t low = co2 & 0xFF;
  std::vector<uint8_t> f{
      0x3C,     0x02,  // header
      high,     low,   // CO2 in ppm
      0x00,     0x79,  // formaldehyde 121 µg/m³
      0x01,     0xD7,  // TVOC 471 µg/m³
      0x00,     0x13,  // PM2.5 19 µg/m³
      0x00,     0x22,  // PM10 34 µg/m³
      0x1B,     0x03,  // 27.3 °C
      humidity, 0x02,  // humidity in percent, then tenths
  };
  f.push_back(sum_bytes(f.data(), f.size()));
  return f;
}

class SM300D2Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sut_.set_uart_parent(&this->uart_);
    this->sut_.set_co2_sensor(&this->co2_);
    this->sut_.set_temperature_sensor(&this->temperature_);
    this->sut_.set_humidity_sensor(&this->humidity_);
    this->co2_.add_on_state_callback([this](float state) { this->co2_published_.push_back(state); });
  }

  // Bytes arrive on the UART, then the main loop runs loop() once
  void receive_(const std::vector<uint8_t> &bytes) {
    this->uart_.rx.insert(this->uart_.rx.end(), bytes.begin(), bytes.end());
    this->sut_.loop();
  }

  MockUARTComponent uart_;
  SM300D2Sensor sut_;
  sensor::Sensor co2_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
  std::vector<float> co2_published_;
};

}  // namespace

static std::vector<uint8_t> with_checksum_delta(std::vector<uint8_t> f, uint8_t delta) {
  f[16] += delta;
  return f;
}

static std::vector<uint8_t> first_bytes(const std::vector<uint8_t> &f, size_t n) { return {f.begin(), f.begin() + n}; }
static std::vector<uint8_t> last_bytes(const std::vector<uint8_t> &f, size_t n) { return {f.end() - n, f.end()}; }

TEST_F(SM300D2Test, DocumentationExampleIsPublishedAfterTheUpdate) {
  this->sut_.update();
  this->receive_(frame(2300));
  ASSERT_EQ(this->co2_published_.size(), 1u);
  EXPECT_FLOAT_EQ(this->co2_published_[0], 2300);
  EXPECT_FLOAT_EQ(this->temperature_.state, 27.3f);
  EXPECT_FLOAT_EQ(this->humidity_.state, 48.2f);
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// A poll with no valid frame by the next poll warns; the next frame clears it.
TEST_F(SM300D2Test, UpdateWithoutAFrameSinceTheLastWarns) {
  this->sut_.update();
  this->sut_.update();
  EXPECT_TRUE(this->sut_.status_has_warning());
  this->receive_(frame(400));
  EXPECT_FALSE(this->sut_.status_has_warning());
  EXPECT_EQ(this->co2_published_.size(), 1u);
}

struct ReceiveCase {
  const char *name;
  std::vector<std::vector<uint8_t>> before_update;
  std::vector<std::vector<uint8_t>> after_update;  // each one loop() pass
  std::vector<float> published;
};

class SM300D2Receive : public SM300D2Test, public ::testing::WithParamInterface<ReceiveCase> {};

TEST_P(SM300D2Receive, PublishesTheFirstValidFrameAfterTheUpdate) {
  for (const auto &chunk : GetParam().before_update)
    this->receive_(chunk);
  this->sut_.update();
  for (const auto &chunk : GetParam().after_update)
    this->receive_(chunk);
  // loop() takes everything off the UART, so the RX buffer cannot overflow between polls
  EXPECT_TRUE(this->uart_.rx.empty());
  EXPECT_EQ(this->co2_published_, GetParam().published);
}

INSTANTIATE_TEST_SUITE_P(
    Frames, SM300D2Receive,
    ::testing::Values(
        ReceiveCase{"OlderFrameIsNotPublished", {frame(400)}, {frame(410)}, {410}},
        ReceiveCase{"OneFramePerUpdate", {}, {frame(400), frame(410)}, {400}},
        // At 9600 baud a frame takes 18 ms, longer than a 16 ms loop pass
        ReceiveCase{"FrameInTwoPartsIsJoined", {}, {first_bytes(frame(400), 8), last_bytes(frame(400), 9)}, {400}},
        ReceiveCase{"BadChecksumIsNotPublished", {}, {with_checksum_delta(frame(400), 1)}, {}},
        ReceiveCase{"BadFrameIsSkipped", {}, {with_checksum_delta(frame(410), 1), frame(400)}, {400}},
        // The sensor sometimes flips bit 7 of the checksum: 0xA5 becomes 0x25, 0x18 becomes 0x98
        ReceiveCase{"ChecksumBit7LowIsPublished", {}, {with_checksum_delta(frame(400), 0x80)}, {400}},
        ReceiveCase{"ChecksumBit7HighIsPublished", {}, {with_checksum_delta(frame(2300), 0x80)}, {2300}},
        // At 60.2 % humidity a frame holds 0x3C 0x02, the header bytes; starting mid-frame, the reader resyncs
        ReceiveCase{
            "ReaderFindsTheRealHeaderAfterAFalseOne", {}, {last_bytes(frame(400, 60), 9), frame(410, 60)}, {410}}),
    [](const ::testing::TestParamInfo<ReceiveCase> &info) { return info.param.name; });

}  // namespace esphome::sm300d2::testing
