#include <deque>
#include <vector>

#include <gtest/gtest.h>

#include "esphome/components/hlk_fm22x/hlk_fm22x.h"

namespace esphome::hlk_fm22x::testing {

// Serves received bytes from a queue
class FakeRxUART : public uart::UARTComponent {
 public:
  void write_array(const uint8_t *data, size_t len) override {}
  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty())
      return false;
    *data = this->rx.front();
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (len > this->rx.size())
      return false;
    for (size_t i = 0; i < len; i++) {
      data[i] = this->rx.front();
      this->rx.pop_front();
    }
    return true;
  }
  size_t available() override { return this->rx.size(); }
  uart::UARTFlushResult flush() override { return {}; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
  void feed(const std::vector<uint8_t> &bytes) { this->rx.insert(this->rx.end(), bytes.begin(), bytes.end()); }

  std::deque<uint8_t> rx;
};

class HlkFm22xRecvTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->fm22x_.set_uart_parent(&this->uart_);
    this->fm22x_.add_on_face_scan_unmatched_callback([this]() { this->unmatched_++; });
  }

  FakeRxUART uart_;
  HlkFm22xComponent fm22x_;
  int unmatched_{0};
};

// The shortest frame has no payload: start code, type, length 0 and checksum
static const std::vector<uint8_t> EMPTY_FRAME{0xEF, 0xAA, 0x11, 0x00, 0x00, 0x11};
// REPLY to VERIFY with the result REJECTED
static const std::vector<uint8_t> VERIFY_REJECTED{0xEF, 0xAA, 0x00, 0x00, 0x02, 0x12, 0x01, 0x11};

TEST_F(HlkFm22xRecvTest, FrameWithoutPayloadIsRead) {
  this->uart_.feed(EMPTY_FRAME);
  this->fm22x_.update();
  EXPECT_TRUE(this->uart_.rx.empty());
}

TEST_F(HlkFm22xRecvTest, IncompleteHeaderIsLeftInTheBuffer) {
  this->uart_.feed({EMPTY_FRAME.begin(), EMPTY_FRAME.end() - 1});
  this->fm22x_.update();
  EXPECT_EQ(this->uart_.rx.size(), 5u);
}

TEST_F(HlkFm22xRecvTest, ReplyAfterFrameWithoutPayloadIsHandled) {
  this->fm22x_.scan_face();
  this->uart_.feed(EMPTY_FRAME);
  this->fm22x_.update();
  this->uart_.feed(VERIFY_REJECTED);
  this->fm22x_.update();
  EXPECT_EQ(this->unmatched_, 1);
}

}  // namespace esphome::hlk_fm22x::testing
