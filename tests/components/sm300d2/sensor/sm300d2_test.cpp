#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/sm300d2/sm300d2.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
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
    // Start the clock after 0, so a time the component never set does not pass as the right one
    this->wait_(1000);
  }

  // Bytes arrive on the UART, then the main loop runs loop() once
  void receive_(const std::vector<uint8_t> &bytes) {
    this->uart_.rx.insert(this->uart_.rx.end(), bytes.begin(), bytes.end());
    this->sut_.loop();
  }

  // The main loop's clock moves on by ms
  void wait_(uint32_t ms) { LoopBlockingGuard clock{nullptr, nullptr, App.get_loop_component_start_time() + ms}; }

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

// With update_interval: never no second poll comes, so the request ends after 5 s with a warning.
TEST_F(SM300D2Test, RequestWithoutAFrameWarnsAfterFiveSeconds) {
  this->sut_.update();
  this->wait_(4999);
  this->receive_({});
  EXPECT_FALSE(this->sut_.status_has_warning());
  this->wait_(1);
  this->receive_({});
  EXPECT_TRUE(this->sut_.status_has_warning());
  // A later frame is not published for the ended request
  this->receive_(frame(400));
  EXPECT_TRUE(this->co2_published_.empty());
}

// loop() reads before it checks the 5 s: a frame that came in time but is read late is still published.
TEST_F(SM300D2Test, InTimeFrameReadLateIsPublished) {
  this->sut_.update();
  this->wait_(1000);
  this->uart_.rx = frame(400);
  this->wait_(9000);
  this->sut_.loop();
  EXPECT_EQ(this->co2_published_, std::vector<float>{400});
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// Under a raised loop_interval, polls can come without a loop() pass between them.
TEST_F(SM300D2Test, UpdateReadsTheWaitingFrameFirst) {
  this->sut_.update();
  this->uart_.rx = frame(400);
  this->sut_.update();
  EXPECT_EQ(this->co2_published_, std::vector<float>{400});
  EXPECT_FALSE(this->sut_.status_has_warning());
}

// frame(423) has checksum 0xBC; without its last byte, the next header 0x3C would pass as that checksum.
TEST_F(SM300D2Test, FrameMissingItsLastByteIsDroppedInThePause) {
  this->sut_.update();
  this->receive_(first_bytes(frame(423), 16));
  this->wait_(250);
  this->receive_({});
  this->receive_(frame(424));
  EXPECT_EQ(this->co2_published_, std::vector<float>{424});
}

// A pause shorter than 250 ms inside a frame keeps it whole.
TEST_F(SM300D2Test, FrameWithAShortPauseIsJoined) {
  this->sut_.update();
  this->receive_(first_bytes(frame(400), 8));
  this->wait_(16);
  this->receive_({});
  this->receive_(last_bytes(frame(400), 9));
  EXPECT_EQ(this->co2_published_, std::vector<float>{400});
}

// A temperature tenths byte above 9 marks a misaligned frame, even with a matching checksum.
TEST_F(SM300D2Test, TemperatureTenthsAboveNineIsDropped) {
  std::vector<uint8_t> f = frame(400);
  f[13] = 10;
  f[16] = sum_bytes(f.data(), 16);
  this->sut_.update();
  this->receive_(f);
  EXPECT_TRUE(this->co2_published_.empty());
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
            "ReaderFindsTheRealHeaderAfterAFalseOne", {}, {last_bytes(frame(400, 60), 9), frame(410, 60)}, {410}},
        // After the bad frame the reader resyncs on its 3C 02; with the next frame those bytes form a frame whose
        // checksum matches (CO2 33084) but whose humidity tenths byte is 27
        ReceiveCase{
            "FalseFrameAfterResyncIsDropped", {}, {with_checksum_delta(frame(351, 60), 1), frame(356, 60)}, {356}}),
    [](const ::testing::TestParamInfo<ReceiveCase> &info) { return info.param.name; });

}  // namespace esphome::sm300d2::testing
