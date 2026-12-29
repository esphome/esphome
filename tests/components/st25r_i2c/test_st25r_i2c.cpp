#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "esphome/components/st25r_i2c/st25r_i2c.h"
#include "esphome/core/application.h"

namespace esphome::st25r_i2c::testing {

static constexpr uint8_t ADDRESS = 0x50;
static constexpr uint8_t SPACE_B_PREFIX = 0xFB;
static constexpr uint8_t FIFO_LOAD = 0x80;
static constexpr uint8_t FIFO_READ = 0x9F;
static constexpr uint8_t REGISTER_READ = 0x40;
static constexpr uint8_t IRQ_TXE_RXE = 0x18;
static constexpr uint8_t IRQ_RXE = 0x10;
static constexpr uint8_t TX_DRIVER_CONF_DEFAULT = 0x70;
static constexpr uint8_t RF_POWER = 10;
static constexpr uint8_t TX_DRIVER_CONF_RF_POWER = 15 - RF_POWER;

// An ST25R3916 with one 4-byte UID tag in its field. Every tag answer is ready at once.
class FakeChip final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    const uint8_t opcode = data[0];
    if (this->offline || (opcode == this->fail_opcode && this->fail_after-- == 0))
      return i2c::ERROR_NOT_ACKNOWLEDGED;

    if (opcode == FIFO_READ) {
      const size_t count = std::min(out_size, this->fifo_.size());
      std::copy_n(this->fifo_.begin(), count, out);
      this->fifo_.erase(this->fifo_.begin(), this->fifo_.begin() + count);
    } else if (opcode == SPACE_B_PREFIX || opcode == FIFO_LOAD) {
      std::fill_n(out, out_size, 0);
    } else if (out_size != 0) {
      this->read_register_(opcode & ~REGISTER_READ, out);
    } else if (size == 1) {
      this->run_command_(opcode);
    } else if (opcode == st25r::ST25R_REG_TX_DRIVER_CONF) {
      this->tx_driver_conf = data[1];
    } else if (opcode == st25r::ST25R_REG_OP_CONTROL) {
      this->op_control_ = data[1];
    }
    return i2c::ERROR_OK;
  }

  // Lets `after` transfers that start with `opcode` pass, then fails one
  void fail_once(uint8_t opcode, int after = 0) {
    this->fail_opcode = opcode;
    this->fail_after = after;
  }

  void unplug() {
    this->offline = true;
    this->reset_registers_();
  }

  bool offline{false};
  uint8_t tx_driver_conf{TX_DRIVER_CONF_DEFAULT};
  uint8_t fail_opcode{0};
  int fail_after{-1};

 protected:
  void reset_registers_() {
    this->tx_driver_conf = TX_DRIVER_CONF_DEFAULT;
    this->op_control_ = 0;
  }

  void read_register_(uint8_t reg, uint8_t *out) {
    *out = 0;
    if (reg == st25r::ST25R_REG_IC_IDENTITY) {
      *out = 0x2A;
    } else if (reg == st25r::ST25R_REG_OP_CONTROL) {
      *out = this->op_control_;
    } else if (reg == st25r::ST25R_REG_IRQ_MAIN) {
      *out = this->irq_;
      this->irq_ = 0;
    } else if (reg == st25r::ST25R_REG_FIFO_STATUS1) {
      *out = this->fifo_.size();
    }
  }

  void run_command_(uint8_t command) {
    if (command == st25r::ST25R_CMD_SET_DEFAULT) {
      this->reset_registers_();
    } else if (command == st25r::ST25R_CMD_CLEAR_FIFO) {
      this->fifo_.clear();
    } else if (command == st25r::ST25R_CMD_TRANSMIT_WUPA) {
      this->irq_ = IRQ_RXE;
    } else if (command == st25r::ST25R_CMD_TRANSMIT_WITHOUT_CRC) {
      this->fifo_ = {0x74, 0x10, 0x37, 0x94, 0x74 ^ 0x10 ^ 0x37 ^ 0x94};
      this->irq_ = IRQ_TXE_RXE;
    } else if (command == st25r::ST25R_CMD_TRANSMIT_WITH_CRC) {
      this->fifo_ = {0x08, 0xB6, 0xDD};
      this->irq_ = IRQ_TXE_RXE;
    }
  }

  std::vector<uint8_t> fifo_;
  uint8_t irq_{0};
  uint8_t op_control_{0};
};

class ST25RI2CTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->reader_.set_i2c_bus(&this->chip_);
    this->reader_.set_i2c_address(ADDRESS);
    this->reader_.set_rf_power(RF_POWER);
    this->reader_.add_on_tag_callback(
        [this](const std::string &uid, const nfc::NfcTag &) { this->tags_.push_back(uid); });
    this->reader_.add_on_tag_removed_callback([this](const std::string &, const nfc::NfcTag &) { this->removed_++; });
  }

  void scan_() {
    this->run_at_([this] { this->reader_.update(); });
    for (int i = 0; i < 20; i++)
      this->run_at_([this] { this->reader_.loop(); });
  }

  template<typename F> void run_at_(F &&step) {
    this->now_ += 11;
    LoopBlockingGuard guard{nullptr, nullptr, this->now_};
    step();
  }

  FakeChip chip_;
  ST25RI2C reader_;
  std::vector<std::string> tags_;
  int removed_{0};
  uint32_t now_{1000};
};

TEST_F(ST25RI2CTest, ReadsTag) {
  this->reader_.setup();
  ASSERT_FALSE(this->reader_.is_failed());
  this->scan_();
  EXPECT_EQ(this->tags_, std::vector<std::string>{"74-10-37-94"});
  EXPECT_FALSE(this->reader_.status_has_warning());
}

TEST_F(ST25RI2CTest, SetupFailsWhenOneConfigurationWriteFails) {
  this->chip_.fail_once(st25r::ST25R_REG_TX_DRIVER_CONF);
  this->reader_.setup();
  EXPECT_TRUE(this->reader_.is_failed());
}

struct ScanFailure {
  const char *name;
  uint8_t opcode;
  int after;
};

class ST25RI2CScanFailureTest : public ST25RI2CTest, public ::testing::WithParamInterface<ScanFailure> {};

TEST_P(ST25RI2CScanFailureTest, FailedTransferEndsScanWithoutTag) {
  this->reader_.setup();
  this->chip_.fail_once(GetParam().opcode, GetParam().after);
  this->scan_();
  EXPECT_EQ(this->chip_.fail_after, -1) << "the transfer to fail was never sent";
  EXPECT_TRUE(this->tags_.empty());
  EXPECT_TRUE(this->reader_.status_has_warning());

  this->scan_();
  EXPECT_EQ(this->tags_.size(), 1u);
  EXPECT_FALSE(this->reader_.status_has_warning());
}

INSTANTIATE_TEST_SUITE_P(Transfers, ST25RI2CScanFailureTest,
                         ::testing::Values(ScanFailure{"InterruptStatus", REGISTER_READ | st25r::ST25R_REG_IRQ_MAIN, 0},
                                           ScanFailure{"WakeUpCommand", st25r::ST25R_CMD_TRANSMIT_WUPA, 0},
                                           ScanFailure{"UidFromFifo", FIFO_READ, 0},
                                           ScanFailure{"SakFromFifo", FIFO_READ, 1}),
                         [](const ::testing::TestParamInfo<ScanFailure> &info) {
                           return std::string(info.param.name);
                         });

TEST_F(ST25RI2CTest, OneFailedScanDoesNotRemoveTag) {
  this->reader_.setup();
  this->scan_();
  this->chip_.fail_once(FIFO_READ, 1);
  this->scan_();
  this->scan_();
  EXPECT_EQ(this->tags_.size(), 1u);
  EXPECT_EQ(this->removed_, 0);
}

TEST_F(ST25RI2CTest, LostModuleRemovesTagAndRecovers) {
  this->reader_.setup();
  EXPECT_EQ(this->chip_.tx_driver_conf, TX_DRIVER_CONF_RF_POWER);
  this->scan_();
  this->chip_.unplug();
  for (int i = 0; i < 3; i++)
    this->scan_();
  EXPECT_EQ(this->removed_, 1);
  EXPECT_TRUE(this->reader_.status_has_warning());

  this->chip_.offline = false;
  this->scan_();
  EXPECT_EQ(this->chip_.tx_driver_conf, TX_DRIVER_CONF_RF_POWER);
  EXPECT_EQ(this->tags_.size(), 2u);
  EXPECT_FALSE(this->reader_.status_has_warning());
}

TEST_F(ST25RI2CTest, PowerLossBetweenScansRestoresConfiguration) {
  this->reader_.setup();
  this->scan_();
  this->chip_.unplug();
  this->chip_.offline = false;
  this->scan_();
  EXPECT_EQ(this->chip_.tx_driver_conf, TX_DRIVER_CONF_RF_POWER);
  EXPECT_EQ(this->tags_.size(), 1u);
  EXPECT_EQ(this->removed_, 0);
  EXPECT_FALSE(this->reader_.status_has_warning());
}

TEST_F(ST25RI2CTest, FailedReconfigurationIsRetried) {
  this->reader_.setup();
  this->chip_.unplug();
  this->scan_();
  this->chip_.offline = false;
  this->chip_.fail_once(st25r::ST25R_REG_TX_DRIVER_CONF);
  this->scan_();
  EXPECT_TRUE(this->tags_.empty());
  EXPECT_TRUE(this->reader_.status_has_warning());

  this->scan_();
  EXPECT_EQ(this->chip_.tx_driver_conf, TX_DRIVER_CONF_RF_POWER);
  EXPECT_EQ(this->tags_.size(), 1u);
  EXPECT_FALSE(this->reader_.status_has_warning());
}

}  // namespace esphome::st25r_i2c::testing
