#include <gtest/gtest.h>

#include <array>

#include "esphome/components/st25r/st25r.h"
#include "esphome/core/application.h"

namespace esphome::st25r::testing {

static constexpr uint8_t RF_POWER = 10;
static constexpr uint8_t TX_DRIVER_CONF_RF_POWER = 15 - RF_POWER;

// A reader on a bus that cannot report failed transfers, such as SPI, with no tag in its field
class TestReader final : public ST25R {
 public:
  TestReader() { this->power_on(); }

  void power_on() {
    this->powered_ = true;
    this->registers_.fill(0);
    this->registers_[ST25R_REG_IC_IDENTITY] = 0x2A;
  }
  void power_off() { this->powered_ = false; }
  uint8_t get_register(uint8_t reg) const { return this->registers_[reg]; }

 protected:
  uint8_t read_register(uint8_t reg) override { return this->powered_ ? this->registers_[reg] : 0xFF; }
  void write_register(uint8_t reg, uint8_t value) override {
    if (this->powered_)
      this->registers_[reg] = value;
  }
  void write_command(uint8_t command) override {
    if (this->powered_ && command == ST25R_CMD_SET_DEFAULT)
      this->power_on();
  }
  void write_fifo(const uint8_t *data, size_t len) override {}
  void read_fifo(uint8_t *data, size_t len) override {}

  std::array<uint8_t, 0x80> registers_;
  bool powered_;
};

class ST25RTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->reader_.set_rf_power(RF_POWER);
    this->reader_.setup();
    ASSERT_FALSE(this->reader_.is_failed());
  }

  void start_scan_() {
    this->run_at_([this] { this->reader_.update(); });
  }
  void finish_scan_() {
    for (int i = 0; i < 20; i++)
      this->run_at_([this] { this->reader_.loop(); });
  }
  void scan_() {
    this->start_scan_();
    this->finish_scan_();
  }

  template<typename F> void run_at_(F &&step) {
    this->now_ += 11;
    LoopBlockingGuard guard{nullptr, nullptr, this->now_};
    step();
  }

  TestReader reader_;
  uint32_t now_{1000};
};

TEST_F(ST25RTest, PowerLossBetweenScansRestoresConfiguration) {
  this->scan_();
  this->reader_.power_on();
  this->scan_();
  EXPECT_EQ(this->reader_.get_register(ST25R_REG_TX_DRIVER_CONF), TX_DRIVER_CONF_RF_POWER);
}

TEST_F(ST25RTest, PowerLossDuringScanRestoresConfiguration) {
  this->start_scan_();
  this->reader_.power_on();
  this->finish_scan_();
  this->scan_();
  EXPECT_EQ(this->reader_.get_register(ST25R_REG_TX_DRIVER_CONF), TX_DRIVER_CONF_RF_POWER);
}

TEST_F(ST25RTest, MissingChipWarnsUntilItReturns) {
  this->reader_.power_off();
  this->scan_();
  EXPECT_TRUE(this->reader_.status_has_warning());

  this->reader_.power_on();
  this->scan_();
  EXPECT_FALSE(this->reader_.status_has_warning());
  EXPECT_EQ(this->reader_.get_register(ST25R_REG_TX_DRIVER_CONF), TX_DRIVER_CONF_RF_POWER);
}

}  // namespace esphome::st25r::testing
