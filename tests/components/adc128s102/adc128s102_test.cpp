#include <gtest/gtest.h>

#include <array>

#include "esphome/components/adc128s102/adc128s102.h"

namespace esphome::adc128s102::testing {

// Models the ADC128S102 serial interface: each 16-clock frame clocks out the conversion of the
// channel selected in the previous frame, while the control byte on DIN selects the next one.
class PipelinedADCDelegate : public spi::SPIDelegate {
 public:
  std::array<uint16_t, 8> values{0x0101, 0x0222, 0x0333, 0x0444, 0x0555, 0x0666, 0x0777, 0x0888};

  void begin_transaction() override { this->byte_index_ = 0; }
  void end_transaction() override { EXPECT_EQ(this->byte_index_ % 2, 0); }
  uint8_t transfer(uint8_t data) override {
    uint8_t out;
    if (this->byte_index_ % 2 == 0) {
      this->converting_ = this->selected_;
      this->selected_ = (data >> 3) & 0x07;
      out = this->values[this->converting_] >> 8;
    } else {
      out = this->values[this->converting_] & 0xFF;
    }
    this->byte_index_++;
    return out;
  }
  void transfer(uint8_t *data, size_t length) override {
    for (size_t i = 0; i < length; i++)
      data[i] = this->transfer(data[i]);
  }

 protected:
  size_t byte_index_{0};
  uint8_t selected_{0};  // IN0 after power-up
  uint8_t converting_{0};
};

class ADC128S102Read : public ::testing::Test {
 protected:
  void SetUp() override {
    this->component_.delegate_ = &this->delegate_;
    this->component_.set_cs_pin(&this->cs_);
  }

  PipelinedADCDelegate delegate_;
  spi::NullPin cs_;
  ADC128S102 component_;
};

TEST_F(ADC128S102Read, FirstReadReturnsRequestedChannel) { EXPECT_EQ(this->component_.read_data(3), 0x0444); }

TEST_F(ADC128S102Read, AlternatingChannelsReturnTheirOwnValues) {
  for (int i = 0; i < 3; i++) {
    EXPECT_EQ(this->component_.read_data(1), 0x0222);
    EXPECT_EQ(this->component_.read_data(6), 0x0777);
    EXPECT_EQ(this->component_.read_data(0), 0x0101);
  }
}

}  // namespace esphome::adc128s102::testing
