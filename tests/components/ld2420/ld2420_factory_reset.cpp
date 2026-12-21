#include <gtest/gtest.h>
#include <algorithm>
#include <cstring>
#include <vector>
#include "esphome/components/ld2420/ld2420.h"
#include "esphome/components/uart/uart_component.h"

namespace esphome::ld2420::testing {

// Answers every command frame except restart with a success reply, as the module does
class AckingUART : public uart::UARTComponent {
 public:
  void write_array(const uint8_t *data, size_t len) override {
    static constexpr uint8_t HEADER[] = {0xFD, 0xFC, 0xFB, 0xFA};
    if (len < 8 || memcmp(data, HEADER, sizeof(HEADER)) != 0 || data[6] == 0x68)
      return;
    const uint8_t ack[] = {0xFD, 0xFC, 0xFB, 0xFA, 0x04, 0x00, data[6], 0x01, 0x00, 0x00, 0x04, 0x03, 0x02, 0x01};
    this->rx_.insert(this->rx_.end(), ack, ack + sizeof(ack));
  }
  bool peek_byte(uint8_t *data) override {
    if (this->rx_.empty())
      return false;
    *data = this->rx_.front();
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx_.size() < len)
      return false;
    std::copy(this->rx_.begin(), this->rx_.begin() + len, data);
    this->rx_.erase(this->rx_.begin(), this->rx_.begin() + len);
    return true;
  }
  size_t available() override { return this->rx_.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
  void check_logger_conflict() override {}

 protected:
  std::vector<uint8_t> rx_;
};

class TestNumber : public number::Number {
 protected:
  void control(float value) override {}
};

class LD2420FactoryResetTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->ld2420_.set_uart_parent(&this->uart_);
    for (auto *config : {&this->ld2420_.new_config, &this->ld2420_.current_config}) {
      config->min_gate = 3;
      config->max_gate = 10;
      config->timeout = 60;
    }
  }

  AckingUART uart_;
  LD2420Component ld2420_;
};

TEST_F(LD2420FactoryResetTest, NumbersShowTheFactoryValues) {
  TestNumber min_gate;
  TestNumber max_gate;
  TestNumber timeout;
  this->ld2420_.set_min_gate_distance_number(&min_gate);
  this->ld2420_.set_max_gate_distance_number(&max_gate);
  this->ld2420_.set_presence_timeout_number(&timeout);

  this->ld2420_.factory_reset_action();

  EXPECT_FALSE(this->ld2420_.is_failed());
  EXPECT_EQ(min_gate.state, 1);
  EXPECT_EQ(max_gate.state, 12);
  EXPECT_EQ(timeout.state, 120);
  for (const auto *config : {&this->ld2420_.new_config, &this->ld2420_.current_config}) {
    EXPECT_EQ(config->min_gate, 1u);
    EXPECT_EQ(config->max_gate, 12u);
    EXPECT_EQ(config->timeout, 120u);
  }
}

TEST_F(LD2420FactoryResetTest, WorksWithoutTheDistanceAndTimeoutNumbers) {
  this->ld2420_.factory_reset_action();

  EXPECT_FALSE(this->ld2420_.is_failed());
  EXPECT_EQ(this->ld2420_.current_config.min_gate, 1u);
  EXPECT_EQ(this->ld2420_.current_config.max_gate, 12u);
  EXPECT_EQ(this->ld2420_.current_config.timeout, 120u);
}

}  // namespace esphome::ld2420::testing
