#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "esphome/components/st25r/st25r.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome::st25r::testing {

using Bytes = std::vector<uint8_t>;

// Chip with an ISO-DEP tag in its field. It ignores the first `lost_activations` RATS.
class IsoDepReader final : public ST25R {
 public:
  IsoDepReader() { this->registers_.fill(0); }

  Bytes uid{0x04, 0x11, 0x22, 0x33};
  bool present{true};
  bool answers_apdus{true};
  int lost_activations{0};
  int activations{0};
  int apdus{0};

 protected:
  uint8_t read_register(uint8_t reg) override {
    if (reg == ST25R_REG_IC_IDENTITY)
      return 0x2A;
    if (reg == ST25R_REG_FIFO_STATUS1)
      return this->fifo_.size();
    if (reg == ST25R_REG_IRQ_MAIN) {
      const uint8_t irq = this->irq_;
      this->irq_ = 0;
      return irq;
    }
    return this->registers_[reg];
  }
  void write_register(uint8_t reg, uint8_t value) override { this->registers_[reg] = value; }
  void write_command(uint8_t command) override {
    if (command == ST25R_CMD_CLEAR_FIFO) {
      this->fifo_.clear();
      this->irq_ = 0;
    } else if (command == ST25R_CMD_TRANSMIT_WUPA) {
      this->answer_({0x04, 0x00});
    } else if (command == ST25R_CMD_TRANSMIT_WITHOUT_CRC) {
      Bytes answer = this->uid;
      answer.push_back(answer[0] ^ answer[1] ^ answer[2] ^ answer[3]);
      this->answer_(answer);
    } else if (command == ST25R_CMD_TRANSMIT_WITH_CRC) {
      this->answer_frame_();
    }
  }
  void write_fifo(const uint8_t *data, size_t len) override { this->sent_.assign(data, data + len); }
  void read_fifo(uint8_t *data, size_t len) override {
    std::copy_n(this->fifo_.begin(), len, data);
    this->fifo_.erase(this->fifo_.begin(), this->fifo_.begin() + len);
  }

  void answer_(const Bytes &answer) {
    this->irq_ = IRQ_TXE;
    if (!this->present)
      return;
    this->irq_ |= IRQ_RXE;
    this->fifo_ = answer;
  }
  void answer_with_crc_(Bytes answer) {
    const uint16_t crc = crc16(answer.data(), answer.size(), 0x6363, 0x8408);
    answer.push_back(crc & 0xFF);
    answer.push_back(crc >> 8);
    this->answer_(answer);
  }
  void answer_frame_() {
    this->irq_ = IRQ_TXE;
    if (this->sent_[0] == 0x93) {
      this->answer_with_crc_({0x20});
    } else if (this->sent_[0] == 0xE0) {
      if (++this->activations > this->lost_activations)
        this->answer_with_crc_({0x02, 0x00});
    } else {
      this->apdus++;
      if (this->answers_apdus)
        this->answer_with_crc_({this->sent_[0], 0x90, 0x00});
    }
  }

  std::array<uint8_t, 0x80> registers_;
  Bytes fifo_;
  Bytes sent_;
  uint8_t irq_{0};
};

class ST25RIsoDepTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->reader_.setup();
    ASSERT_FALSE(this->reader_.is_failed());
    this->reader_.add_on_tag_callback([this](const std::string &, const nfc::NfcTag &) { this->log_ += "on "; });
    this->reader_.add_on_tag_removed_callback(
        [this](const std::string &, const nfc::NfcTag &) { this->log_ += "removed "; });
    this->reader_.add_on_iso_dep_tag_callback([this](const std::string &, const nfc::NfcTag &) {
      this->log_ += "iso_dep ";
      for (int i = 0; i < this->exchanges_; i++) {
        const uint8_t apdu[] = {0x00, 0xA4};
        uint8_t response[16];
        this->last_length_ = this->reader_.send_apdu(apdu, response);
      }
    });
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

  IsoDepReader reader_;
  std::string log_;
  int exchanges_{1};
  size_t last_length_{0};
  uint32_t now_{1000};
};

TEST_F(ST25RIsoDepTest, TagThatStaysIsReportedOnce) {
  for (int i = 0; i < 3; i++)
    this->scan_();
  EXPECT_EQ(this->log_, "iso_dep on ");
  EXPECT_EQ(this->last_length_, 2u);
  EXPECT_EQ(this->reader_.activations, 1);
}

TEST_F(ST25RIsoDepTest, FailedActivationIsTriedAgain) {
  this->reader_.lost_activations = 1;
  for (int i = 0; i < 4; i++)
    this->scan_();
  EXPECT_EQ(this->log_, "on iso_dep ");
  EXPECT_EQ(this->reader_.activations, 2);
}

TEST_F(ST25RIsoDepTest, ActivationAttemptsAreLimitedPerTag) {
  this->reader_.lost_activations = 3;
  for (int i = 0; i < 6; i++)
    this->scan_();
  EXPECT_EQ(this->log_, "on ");
  EXPECT_EQ(this->reader_.activations, 3);

  // Presented again, the tag gets new attempts
  this->reader_.present = false;
  for (int i = 0; i < 3; i++)
    this->scan_();
  this->reader_.present = true;
  this->scan_();
  EXPECT_EQ(this->log_, "on removed iso_dep on ");
}

TEST_F(ST25RIsoDepTest, RemovalIsReportedBeforeTheNextTag) {
  this->scan_();
  this->reader_.uid = {0x04, 0x44, 0x55, 0x66};
  this->scan_();
  EXPECT_EQ(this->log_, "iso_dep on removed iso_dep on ");
}

TEST_F(ST25RIsoDepTest, NoExchangeAfterAFailedOne) {
  this->reader_.answers_apdus = false;
  this->exchanges_ = 2;
  this->scan_();
  EXPECT_EQ(this->last_length_, 0u);
  EXPECT_EQ(this->reader_.apdus, 2);  // the command and one recovery, nothing for the second call
}

}  // namespace esphome::st25r::testing
