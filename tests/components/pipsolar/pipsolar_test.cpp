#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "esphome/components/pipsolar/pipsolar.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome::pipsolar::testing {

namespace {

class MockUARTComponent : public uart::UARTComponent {
 public:
  std::vector<uint8_t> rx;
  std::vector<uint8_t> tx;

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    std::copy(this->rx.begin(), this->rx.begin() + len, data);
    this->rx.erase(this->rx.begin(), this->rx.begin() + len);
    return true;
  }
  size_t available() override { return this->rx.size(); }

  MOCK_METHOD(bool, peek_byte, (uint8_t *data), (override));
  MOCK_METHOD(uart::UARTFlushResult, flush, (), (override));
  MOCK_METHOD(void, check_logger_conflict, (), (override));
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

// Payload plus the inverter's CRC (bytes 0x28, 0x0D and 0x0A bumped by one) and CR
std::vector<uint8_t> frame(const std::string &payload, bool corrupt_crc = false) {
  std::vector<uint8_t> out(payload.begin(), payload.end());
  uint16_t crc = crc16be(out.data(), out.size());
  uint8_t hi = crc >> 8, lo = crc & 0xFF;
  for (uint8_t *b : {&hi, &lo}) {
    if (*b == 0x28 || *b == 0x0D || *b == 0x0A)
      (*b)++;
  }
  if (corrupt_crc)
    lo ^= 0x01;
  out.insert(out.end(), {hi, lo, 0x0D});
  return out;
}

// A PI17 answer: "^D", the three digit count of what follows the header, the payload, CRC and CR
std::vector<uint8_t> pi17_frame(const std::string &payload) {
  char header[6];
  snprintf(header, sizeof(header), "^D%03u", static_cast<unsigned>(payload.size() + 3));
  return frame(header + payload);
}

std::vector<uint8_t> bytes(const std::string &text) { return {text.begin(), text.end()}; }

class PipsolarTest : public ::testing::Test {
 protected:
  explicit PipsolarTest(Protocol protocol = PROTOCOL_PI30) : sut_(protocol) {}

  void SetUp() override { this->sut_.set_uart_parent(&this->uart_); }

  // Runs one poll of the single enabled command and decodes the answer
  void poll_(const std::vector<uint8_t> &answer) {
    this->sut_.setup();
    this->sut_.update();
    this->sut_.loop();  // sends the poll
    this->uart_.rx.insert(this->uart_.rx.end(), answer.begin(), answer.end());
    this->sut_.loop();  // reads the answer
    this->sut_.loop();  // checks the CRC
    this->sut_.loop();  // decodes
  }

  MockUARTComponent uart_;
  Pipsolar sut_;
};

constexpr const char *QPIRI_PREFIX = "(230.0 21.7 230.0 50.0 21.7 5000 4000 48.0 46.0 42.0 56.4 54.0 1 10 010 ";
constexpr const char *QPIRI_GOOD_TAIL = "1 2 1 9 01 0 0 54.0 0 1";
// Ends just before the fan offset field
constexpr const char *QPIGS_PREFIX =
    "(230.0 50.0 230.0 50.0 0161 0105 003 397 52.70 000 100 0035 0000 000.0 00.00 00000 00010101";

class PipsolarQpiriTest : public PipsolarTest {
 protected:
  void SetUp() override {
    PipsolarTest::SetUp();
    this->sut_.set_battery_type(&this->battery_type_);
    this->sut_.set_input_voltage_range(&this->input_voltage_range_);
    this->sut_.set_output_source_priority(&this->output_source_priority_);
    this->sut_.set_pv_ok_condition_for_parallel(&this->pv_ok_condition_for_parallel_);
    this->sut_.set_pv_power_balance(&this->pv_power_balance_);
  }

  // The four QPIRI fields that used to publish INT_MIN when missing
  void expect_optional_fields_nan_() {
    EXPECT_THAT(this->input_voltage_range_.state, ::testing::IsNan());
    EXPECT_THAT(this->output_source_priority_.state, ::testing::IsNan());
    EXPECT_THAT(this->pv_ok_condition_for_parallel_.state, ::testing::IsNan());
    EXPECT_THAT(this->pv_power_balance_.state, ::testing::IsNan());
  }

  sensor::Sensor battery_type_;
  sensor::Sensor input_voltage_range_;
  sensor::Sensor output_source_priority_;
  sensor::Sensor pv_ok_condition_for_parallel_;
  sensor::Sensor pv_power_balance_;
};

class PipsolarQpigsTest : public PipsolarTest {
 protected:
  void SetUp() override {
    PipsolarTest::SetUp();
    this->sut_.set_battery_voltage_offset_for_fans_on(&this->offset_);
  }

  sensor::Sensor offset_;
};

class PipsolarPi17Test : public PipsolarTest {
 protected:
  PipsolarPi17Test() : PipsolarTest(PROTOCOL_PI17) {}
};

class PipsolarPi17GsTest : public PipsolarPi17Test {
 protected:
  void SetUp() override {
    PipsolarTest::SetUp();
    this->sut_.set_pv_voltage1(&this->pv_voltage1_);
    this->sut_.set_pv_current2(&this->pv_current2_);
    this->sut_.set_grid_frequency(&this->grid_frequency_);
    this->sut_.set_inverter_heat_sink_temperature(&this->heat_sink_temperature_);
    this->sut_.set_component_max_temp(&this->component_max_temp_);
  }

  sensor::Sensor pv_voltage1_;
  sensor::Sensor pv_current2_;
  sensor::Sensor grid_frequency_;
  sensor::Sensor heat_sink_temperature_;
  sensor::Sensor component_max_temp_;
};

class PipsolarPi17PsTest : public PipsolarPi17Test {
 protected:
  void SetUp() override {
    PipsolarTest::SetUp();
    this->sut_.set_pv_power1(&this->pv_power1_);
    this->sut_.set_ac_input_total_active_power(&this->ac_input_total_active_power_);
  }

  sensor::Sensor pv_power1_;
  sensor::Sensor ac_input_total_active_power_;
};

class PipsolarPi17EtTest : public PipsolarPi17Test {
 protected:
  void SetUp() override {
    PipsolarTest::SetUp();
    this->sut_.set_total_pv_generated_energy(&this->energy_);
  }

  sensor::Sensor energy_;
};

// Fields 1-4 PV, 11 grid frequency, 22 heat sink and 23 component temperature
constexpr const char *GS_GOOD = "3501,3402,0512,0498,0,0,0,0,0,0,4998,0,0,0,0,0,0,0,0,0,0,0041,0052,000";

class PipsolarQpiwsTest : public PipsolarTest {
 protected:
  void SetUp() override {
    PipsolarTest::SetUp();
    this->sut_.set_fault_code(&this->fault_code_);
  }

  binary_sensor::BinarySensor fault_code_;
};

}  // namespace

TEST_F(PipsolarQpiriTest, IntegerFieldsPublishValues) {
  this->poll_(frame(std::string(QPIRI_PREFIX) + QPIRI_GOOD_TAIL));
  EXPECT_FLOAT_EQ(this->battery_type_.state, 1.0f);
  EXPECT_FLOAT_EQ(this->input_voltage_range_.state, 1.0f);
  EXPECT_FLOAT_EQ(this->output_source_priority_.state, 2.0f);
  EXPECT_FLOAT_EQ(this->pv_ok_condition_for_parallel_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->pv_power_balance_.state, 1.0f);
}

TEST_F(PipsolarQpiriTest, UnparseableFieldsPublishNan) {
  this->poll_(frame(std::string(QPIRI_PREFIX) + "x x 1 9 01 0 0 54.0 x x"));
  EXPECT_FLOAT_EQ(this->battery_type_.state, 1.0f);
  this->expect_optional_fields_nan_();
}

// A failed poll decodes an empty answer, so every field is missing
TEST_F(PipsolarQpiriTest, FailedPollPublishesNan) {
  this->poll_(frame(std::string(QPIRI_PREFIX) + QPIRI_GOOD_TAIL, true));
  EXPECT_THAT(this->battery_type_.state, ::testing::IsNan());
  this->expect_optional_fields_nan_();
}

TEST_F(PipsolarQpigsTest, FanOffsetPublishesValue) {
  this->poll_(frame(std::string(QPIGS_PREFIX) + " 03 00 00000 010"));
  EXPECT_FLOAT_EQ(this->offset_.state, 0.3f);
}

TEST_F(PipsolarQpigsTest, MissingFanOffsetPublishesNan) {
  this->poll_(frame(QPIGS_PREFIX));
  EXPECT_THAT(this->offset_.state, ::testing::IsNan());
}

TEST_F(PipsolarQpiwsTest, FaultCodePublishesOn) {
  this->poll_(frame("(0000000000000000000000000000000050000"));
  EXPECT_TRUE(this->fault_code_.has_state());
  EXPECT_TRUE(this->fault_code_.state);
}

TEST_F(PipsolarQpiwsTest, ZeroFaultCodePublishesOff) {
  this->poll_(frame("(0000000000000000000000000000000000000"));
  EXPECT_TRUE(this->fault_code_.has_state());
  EXPECT_FALSE(this->fault_code_.state);
}

TEST_F(PipsolarQpiwsTest, MissingFaultCodePublishesUnknown) {
  this->poll_(frame("(0000000000000000000000000000000"));
  EXPECT_FALSE(this->fault_code_.has_state());
}

TEST_F(PipsolarQpiwsTest, UnparseableFaultCodePublishesUnknown) {
  this->poll_(frame("(0000000000000000000000000000000xx0000"));
  EXPECT_FALSE(this->fault_code_.has_state());
}

TEST_F(PipsolarPi17GsTest, PollIsSentWithoutCrc) {
  this->sut_.setup();
  this->sut_.update();
  this->sut_.loop();
  EXPECT_EQ(this->uart_.tx, bytes("^P003GS\r"));
}

TEST_F(PipsolarPi17GsTest, FieldsPublishScaledValues) {
  this->poll_(pi17_frame(GS_GOOD));
  EXPECT_FLOAT_EQ(this->pv_voltage1_.state, 350.1f);
  EXPECT_FLOAT_EQ(this->pv_current2_.state, 4.98f);
  EXPECT_FLOAT_EQ(this->grid_frequency_.state, 49.98f);
  EXPECT_FLOAT_EQ(this->heat_sink_temperature_.state, 41.0f);
  EXPECT_FLOAT_EQ(this->component_max_temp_.state, 52.0f);
}

TEST_F(PipsolarPi17GsTest, ShortAnswerPublishesNanForMissingFields) {
  this->poll_(pi17_frame("3501,3402"));
  EXPECT_FLOAT_EQ(this->pv_voltage1_.state, 350.1f);
  EXPECT_THAT(this->pv_current2_.state, ::testing::IsNan());
  EXPECT_THAT(this->component_max_temp_.state, ::testing::IsNan());
}

TEST_F(PipsolarPi17GsTest, NakPublishesNan) {
  this->poll_(frame("^0"));
  EXPECT_TRUE(this->pv_voltage1_.has_state());
  EXPECT_THAT(this->pv_voltage1_.state, ::testing::IsNan());
}

// A refused query waits for the next update
TEST_F(PipsolarPi17GsTest, NakIsNotRetriedBeforeNextUpdate) {
  this->poll_(frame("^0"));
  this->uart_.tx.clear();
  this->sut_.loop();
  EXPECT_TRUE(this->uart_.tx.empty());
  this->sut_.update();
  this->sut_.loop();
  EXPECT_EQ(this->uart_.tx, bytes("^P003GS\r"));
}

// The header promises more bytes than arrived
TEST_F(PipsolarPi17GsTest, WrongLengthPublishesNan) {
  this->poll_(frame(std::string("^D099") + GS_GOOD));
  EXPECT_TRUE(this->pv_voltage1_.has_state());
  EXPECT_THAT(this->pv_voltage1_.state, ::testing::IsNan());
}

TEST_F(PipsolarPi17PsTest, FieldsPublishValues) {
  this->poll_(pi17_frame("01500,01400,,00000,00000,00000,02500,1"));
  EXPECT_FLOAT_EQ(this->pv_power1_.state, 1500.0f);
  EXPECT_FLOAT_EQ(this->ac_input_total_active_power_.state, 2500.0f);
}

// Answers captured from an inverter at night, headers included
TEST_F(PipsolarPi17GsTest, CapturedAnswerDecodes) {
  this->poll_(
      frame("^D1100000,0000,0000,0000,0493,070,+00000,2316,2318,2320,4997,0000,0000,0000,0000,0000,0000,0000,,,,"
            "032,033,000,0"));
  EXPECT_FLOAT_EQ(this->pv_voltage1_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->grid_frequency_.state, 49.97f);
  EXPECT_FLOAT_EQ(this->heat_sink_temperature_.state, 32.0f);
  EXPECT_FLOAT_EQ(this->component_max_temp_.state, 33.0f);
}

// The third field is reserved and arrives empty; the fields after it must not shift
TEST_F(PipsolarPi17PsTest, EmptyReservedFieldDoesNotShiftLaterFields) {
  this->poll_(frame("^D10100000,00000,,+00001,+00002,+00003,+00006,0000,0000,0000,00000,0000,0000,0000,00000,000,0,0,0,"
                    "0,0,0"));
  EXPECT_FLOAT_EQ(this->pv_power1_.state, 0.0f);
  EXPECT_FLOAT_EQ(this->ac_input_total_active_power_.state, 6.0f);
}

TEST_F(PipsolarPi17EtTest, EnergyPublishesWattHours) {
  this->poll_(pi17_frame("00012345"));
  EXPECT_FLOAT_EQ(this->energy_.state, 12345000.0f);
}

// A sleeping inverter answers 0
TEST_F(PipsolarPi17EtTest, ZeroIsNotPublished) {
  this->poll_(pi17_frame("00000000"));
  EXPECT_FALSE(this->energy_.has_state());
}

TEST_F(PipsolarPi17Test, BmsInfoIsSentWithCrcAndNeedsNoAnswer) {
  this->sut_.setup();
  this->sut_.send_bms_info(52.2f, 78.0f, 56.0f, 54.0f, 45.0f, 42.0f, 100.0f, false, true, false);
  this->sut_.loop();
  std::string command = "^D054BMS0522,078,0,0000,0,0,0560,0540,0420,1,0,0450,1000";
  ASSERT_EQ(command.size() + 3, 5u + 54u);
  EXPECT_EQ(this->uart_.tx, frame(command));

  // no answer is awaited, so the next command goes out on the next loop
  this->uart_.tx.clear();
  this->sut_.send_energy_meter_info(250.0f, 10000.0f);
  this->sut_.loop();
  EXPECT_EQ(this->uart_.tx, bytes("^S026EMINFO00000,10000,1,00250\r"));
}

// The raw CRC of this frame is 65 0D: the CR inside it would end the frame early
TEST_F(PipsolarPi17Test, BmsInfoCrcSkipsReservedBytes) {
  this->sut_.setup();
  this->sut_.send_bms_info(52.2f, 18.0f, 56.0f, 54.0f, 45.0f, 42.0f, 100.0f, false, false, false);
  this->sut_.loop();
  std::string command = "^D054BMS0522,018,0,0000,0,0,0560,0540,0420,0,0,0450,1000";
  ASSERT_EQ(crc16be(bytes(command).data(), command.size()), 0x650D);
  EXPECT_EQ(this->uart_.tx, frame(command));
}

TEST_F(PipsolarPi17Test, EnergyMeterInfoWaitsForAck) {
  this->sut_.setup();
  this->sut_.send_energy_meter_info(-250.4f, 10000.0f);
  this->sut_.loop();
  this->sut_.send_energy_meter_info(10.0f, 10000.0f);
  EXPECT_EQ(this->uart_.tx, bytes("^S026EMINFO00000,10000,0,00250\r"));

  // the second command waits for the answer to the first
  this->uart_.tx.clear();
  this->sut_.loop();
  EXPECT_TRUE(this->uart_.tx.empty());
  std::vector<uint8_t> ack = frame("^1");
  this->uart_.rx.insert(this->uart_.rx.end(), ack.begin(), ack.end());
  this->sut_.loop();  // reads the answer
  this->sut_.loop();  // checks it
  this->sut_.loop();  // sends the next command
  EXPECT_EQ(this->uart_.tx, bytes("^S026EMINFO00000,10000,1,00010\r"));
}

TEST_F(PipsolarPi17Test, NewEnergyMeterInfoReplacesWaitingOne) {
  this->sut_.setup();
  this->sut_.send_energy_meter_info(100.0f, 10000.0f);
  this->sut_.loop();  // the first one is sent and awaits its answer
  this->sut_.send_energy_meter_info(200.0f, 10000.0f);
  this->sut_.send_energy_meter_info(300.0f, 10000.0f);
  this->uart_.tx.clear();
  std::vector<uint8_t> ack = frame("^1");
  this->uart_.rx.insert(this->uart_.rx.end(), ack.begin(), ack.end());
  this->sut_.loop();  // reads the answer
  this->sut_.loop();  // checks it
  this->sut_.loop();  // sends the next command
  EXPECT_EQ(this->uart_.tx, bytes("^S026EMINFO00000,10000,1,00300\r"));

  // nothing else is left in the queue
  this->uart_.tx.clear();
  this->uart_.rx.insert(this->uart_.rx.end(), ack.begin(), ack.end());
  for (int i = 0; i < 4; i++)
    this->sut_.loop();
  EXPECT_TRUE(this->uart_.tx.empty());
}

TEST_F(PipsolarPi17Test, MissingAckTimesOutQuickly) {
  this->sut_.setup();
  this->sut_.send_energy_meter_info(100.0f, 10000.0f);
  {
    LoopBlockingGuard clock{nullptr, nullptr, 1000};
    this->sut_.loop();
  }
  this->sut_.send_energy_meter_info(200.0f, 10000.0f);
  this->uart_.tx.clear();
  {
    LoopBlockingGuard clock{nullptr, nullptr, 1900};
    this->sut_.loop();
  }
  EXPECT_TRUE(this->uart_.tx.empty());
  {
    LoopBlockingGuard clock{nullptr, nullptr, 2100};
    this->sut_.loop();  // gives up on the first command
    this->sut_.loop();  // sends the next one
  }
  EXPECT_EQ(this->uart_.tx, bytes("^S026EMINFO00000,10000,1,00200\r"));
}

TEST_F(PipsolarPi17GsTest, MissingAnswerTimesOutQuickly) {
  this->sut_.setup();
  this->sut_.update();
  {
    LoopBlockingGuard clock{nullptr, nullptr, 1000};
    this->sut_.loop();  // sends the poll
  }
  {
    LoopBlockingGuard clock{nullptr, nullptr, 2100};
    this->sut_.loop();  // gives up on it
  }
  EXPECT_TRUE(this->pv_voltage1_.has_state());
  EXPECT_THAT(this->pv_voltage1_.state, ::testing::IsNan());
}

TEST_F(PipsolarPi17Test, InvalidValuesAreNotSent) {
  this->sut_.setup();
  this->sut_.send_bms_info(52.2f, 78.0f, 56.0f, 54.0f, 45.0f, INFINITY, 100.0f, false, false, false);
  this->sut_.send_bms_info(52.2f, 78.0f, 56.0f, 54.0f, -45.0f, 42.0f, 100.0f, false, false, false);
  this->sut_.send_bms_info(NAN, 78.0f, 56.0f, 54.0f, 45.0f, 42.0f, 100.0f, false, false, false);
  this->sut_.send_energy_meter_info(INFINITY, 10000.0f);
  this->sut_.send_energy_meter_info(100.0f, -1.0f);
  this->sut_.loop();
  EXPECT_TRUE(this->uart_.tx.empty());
}

TEST_F(PipsolarTest, Pi17CommandsAreIgnoredOnPi30) {
  this->sut_.setup();
  this->sut_.send_energy_meter_info(250.0f, 10000.0f);
  this->sut_.loop();
  EXPECT_TRUE(this->uart_.tx.empty());
}

}  // namespace esphome::pipsolar::testing
