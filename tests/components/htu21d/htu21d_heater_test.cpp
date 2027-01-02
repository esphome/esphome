#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/htu21d/htu21d.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::htu21d::testing {
namespace {

constexpr uint8_t ADDRESS = 0x40;
constexpr uint8_t CMD_TEMPERATURE = 0xF3;
constexpr uint8_t CMD_HUMIDITY = 0xF5;
constexpr uint8_t CMD_READ_USER_REGISTER = 0xE7;
constexpr uint8_t CMD_READ_HEATER_REGISTER = 0x11;

// Answers the commands every model has (Sensirion SHT21 datasheet, Table 6). The heater
// control register commands (0x11/0x51) are only acknowledged when has_heater_register is set,
// as on the Si7021.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size > 0) {
      this->commands.push_back(data[0]);
      if ((data[0] == 0x11 || data[0] == 0x51) && !this->has_heater_register)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      if (out_size == 0) {
        this->last_command = data[0];
        return i2c::ERROR_OK;
      }
      if (data[0] == CMD_READ_USER_REGISTER) {
        out[0] = this->user_register;
      } else if (data[0] == CMD_READ_HEATER_REGISTER) {
        out[0] = this->heater_register;
      }
      return i2c::ERROR_OK;
    }
    // Measurement result: 0x6666 for temperature, 0x8000 for humidity.
    if (out_size >= 2) {
      out[0] = this->last_command == CMD_HUMIDITY ? 0x80 : 0x66;
      out[1] = this->last_command == CMD_HUMIDITY ? 0x00 : 0x66;
    }
    return i2c::ERROR_OK;
  }

  bool sent(uint8_t command) const {
    for (uint8_t c : this->commands) {
      if (c == command)
        return true;
    }
    return false;
  }

  bool has_heater_register{false};
  uint8_t user_register{0x02};  // OTP reload disabled, heater off
  uint8_t heater_register{0x00};
  uint8_t last_command{0};
  std::vector<uint8_t> commands;
};

class HTU21DHeaterTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->htu_.set_i2c_bus(&this->bus_);
    this->htu_.set_i2c_address(ADDRESS);
    this->htu_.set_temperature_sensor(&this->temperature_);
    this->htu_.set_humidity_sensor(&this->humidity_);
    this->htu_.set_heater_sensor(&this->heater_);
  }

  // update() reads temperature after 85 ms and humidity and the heater 50 ms later.
  void run_update_() {
    this->htu_.update();
    delay(90);  // NOLINT
    App.scheduler.call(millis());
    delay(55);  // NOLINT
    App.scheduler.call(millis());
  }

  FakeBus bus_;
  HTU21DComponent htu_;
  sensor::Sensor temperature_;
  sensor::Sensor humidity_;
  sensor::Sensor heater_;
};

}  // namespace

// The SHT21 has no heater control register (Table 6 lists no 0x11 command), only the heater
// enable bit in the user register (Table 8), so the heater state comes from that bit.
TEST_F(HTU21DHeaterTest, Sht21ReadsHeaterFromUserRegister) {
  this->htu_.set_sensor_model(HTU21D_SENSOR_MODEL_SHT21);
  this->bus_.user_register = 0x06;  // heater on
  this->run_update_();
  EXPECT_FALSE(this->bus_.sent(CMD_READ_HEATER_REGISTER));
  EXPECT_TRUE(this->bus_.sent(CMD_READ_USER_REGISTER));
  EXPECT_FLOAT_EQ(this->heater_.state, 1.0f);
  EXPECT_NEAR(this->humidity_.state, 56.5f, 0.01f);
  EXPECT_FALSE(this->htu_.status_has_warning());
}

TEST_F(HTU21DHeaterTest, Sht21HeaterOff) {
  this->htu_.set_sensor_model(HTU21D_SENSOR_MODEL_SHT21);
  this->run_update_();
  EXPECT_FALSE(this->bus_.sent(CMD_READ_HEATER_REGISTER));
  EXPECT_FLOAT_EQ(this->heater_.state, 0.0f);
  EXPECT_FALSE(this->htu_.status_has_warning());
}

TEST_F(HTU21DHeaterTest, Htu21dReadsHeaterFromUserRegister) {
  this->htu_.set_sensor_model(HTU21D_SENSOR_MODEL_HTU21D);
  this->bus_.user_register = 0x06;
  this->run_update_();
  EXPECT_FALSE(this->bus_.sent(CMD_READ_HEATER_REGISTER));
  EXPECT_FLOAT_EQ(this->heater_.state, 1.0f);
  EXPECT_FALSE(this->htu_.status_has_warning());
}

TEST_F(HTU21DHeaterTest, Si7021ReadsHeaterLevel) {
  this->htu_.set_sensor_model(HTU21D_SENSOR_MODEL_SI7021);
  this->bus_.has_heater_register = true;
  this->bus_.heater_register = 0x05;
  this->run_update_();
  EXPECT_TRUE(this->bus_.sent(CMD_READ_HEATER_REGISTER));
  EXPECT_FLOAT_EQ(this->heater_.state, 5.0f);
  EXPECT_NEAR(this->temperature_.state, 23.43f, 0.01f);
  EXPECT_FALSE(this->htu_.status_has_warning());
}

}  // namespace esphome::htu21d::testing
