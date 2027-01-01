#ifdef USE_HOST
#include "../fake_device.h"

#include <cmath>

#include "esphome/components/homematicip/sensor/homematicip_sensor.h"
#include "esphome/components/homematicip/switch/homematicip_switch.h"

namespace esphome::homematicip::testing {

static float read(const Bytes &value, uint8_t first_bit, uint8_t bits, bool is_signed, float step, float offset = 0,
                  uint8_t exponent_bits = 0) {
  sensor::Sensor sensor;
  sensor.state = -1;
  EXPECT_FALSE(publish_number(&sensor, value, first_bit, bits, exponent_bits, is_signed, step, offset));
  return sensor.state;
}

// As recorded, with the numbers of the table in __init__.py
TEST(HomematicIPSensor, ReadsTheNumbers) {
  const Bytes meter{0, 1, 0x1B, 0x0E, 0x3F, 0, 0xA7, 0x8C, 0x0F, 0xFE};
  EXPECT_FLOAT_EQ(read(meter, 0, 24, false, 0.1f), 28.3f);
  EXPECT_FLOAT_EQ(read(meter, 26, 14, false, 0.01f, 0, 2), 36.47f);
  EXPECT_FLOAT_EQ(read(meter, 40, 16, false, 0.001f), 0.167f);
  EXPECT_FLOAT_EQ(read(meter, 56, 12, false, 0.1f), 224);
  EXPECT_FLOAT_EQ(read(meter, 68, 12, true, 0.01f, 50), 49.98f);
  EXPECT_FLOAT_EQ(read({0, 1, 0x35, 0, 0, 0, 0, 0x8D, 0x40, 2}, 68, 12, true, 0.01f, 50), 50.02f);
  EXPECT_FLOAT_EQ(read({0x19}, 0, 8, false, 0.1f), 2.5f);  // A battery
}

TEST(HomematicIPSensor, ReadsAHighPower) {
  const auto power = [](uint16_t number) {
    return read({static_cast<uint8_t>(number >> 8), static_cast<uint8_t>(number)}, 2, 14, false, 0.01f, 0, 2);
  };
  EXPECT_FLOAT_EQ(power(16381), 163.81f);
  EXPECT_FLOAT_EQ(power(0x5F93), 808.3f);  // As recorded with a toaster that took 3.664 A at 220.6 V
  EXPECT_FLOAT_EQ(power(1 << 14 | 2000), 200);
  EXPECT_FLOAT_EQ(power(2 << 14 | 3680), 3680);
}

TEST(HomematicIPSensor, KnowsWhatIsUnknown) {
  const Bytes meter{0, 0, 0, 0, 0x6C, 0, 0x43, 0x8B, 0x78, 0};  // As recorded after a power failure
  EXPECT_TRUE(std::isnan(read(meter, 68, 12, true, 0.01f, 50)));
  EXPECT_FLOAT_EQ(read(meter, 56, 12, false, 0.1f), 223.1f);
  EXPECT_FLOAT_EQ(read({0x80, 0x10}, 0, 12, true, 1), -2047);
  EXPECT_FLOAT_EQ(read({0x7F, 0xD0}, 0, 12, true, 1), 2045);
  EXPECT_TRUE(std::isnan(read({0x7F, 0xE0}, 0, 12, true, 1)));
  EXPECT_FLOAT_EQ(read({0xFF, 0xFD}, 0, 16, false, 1), 65533);
  EXPECT_TRUE(std::isnan(read({0xFF, 0xFE}, 0, 16, false, 1)));
  EXPECT_TRUE(std::isnan(read({0xFF, 0xFF}, 2, 14, false, 0.01f, 0, 2)));
}

TEST(HomematicIPSensor, PublishesNothingWithoutAValue) {
  EXPECT_FLOAT_EQ(read({}, 0, 8, false, 1), -1);
  EXPECT_FLOAT_EQ(read({1, 2}, 0, 24, false, 1), -1);
}

struct FakeMeter : public FakeDevice {
  explicit FakeMeter(Radio &radio) : FakeDevice(radio, BOSCH_LIGHT_CONTROL) {}
  Bytes status() override { return {0x02, 0x80, 8, 3, 0, 4, 0}; }
  Bytes channel_status(uint8_t channel) override {
    this->asked.push_back(channel);
    return channel == 7 ? Bytes{0x00, 0x80, 9, 7, 0, 0, 0, 0x0E, 0x3F, 0, 0xA7, 0x8C, 0x0F, 0xFE} : this->status();
  }
  Bytes command(const Bytes & /*command*/) override { return this->status(); }
  std::vector<uint8_t> asked;
};

static float signal;    // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool connected;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class MeterTest : public AccessPointTest {
 public:
  bool on_status(const Status &status) {
    return publish_number(&this->power_, status.find(9, 7), 26, 14, 2, false, 0.01f, 0);
  }

 protected:
  void create() override {
    this->radio_.devices = {&this->meter_};
    this->device_ = std::make_unique<Device>(DEVICE, BOSCH_LIGHT_CONTROL, 3);
    this->device_->add_status_channel(7);
    this->device_->set_contact_publisher([](bool is_connected, float rssi) {
      connected = is_connected;
      signal = rssi;
    });
    this->hub_->register_device(this->device_.get());
    this->power_.state = NAN;
    this->add_entity_(this->device_.get(), this);
  }
  void lose_contact_() {
    this->radio_.loss = 1;
    this->device_->send_next_step({2, 4, 200});  // Unlike a command, it is not limited
    this->run_(10000);
    this->radio_.loss = 0;
  }

  FakeMeter meter_{this->radio_};
  std::unique_ptr<Device> device_;
  std::vector<std::unique_ptr<Device>> gone_;
  sensor::Sensor power_;
};

TEST_F(MeterTest, AsksForEachChannelOnceAfterARestart) {
  this->pair_(this->meter_);
  this->restart_();
  this->meter_.asked.clear();
  this->run_(10000);
  EXPECT_EQ(this->meter_.asked, (Bytes{3, 7}));
  EXPECT_FLOAT_EQ(this->power_.state, 36.47f);
}

TEST_F(MeterTest, KnowsAllValuesWithABadConnection) {
  this->pair_(this->meter_);
  this->radio_.loss = 0.1;
  int known = 0;
  for (int i = 0; i < 50; i++) {
    this->restart_();
    this->run_(30000);
    known += !std::isnan(this->power_.state);
  }
  EXPECT_GE(known, 48);  // Both attempts can fail
}

// They may have changed in the meantime
TEST_F(MeterTest, AsksForAllChannelsWhenTheDeviceIsBack) {
  this->pair_(this->meter_);
  this->lose_contact_();
  this->meter_.asked.clear();
  this->meter_.report(this->meter_.status());
  this->run_(10000);
  EXPECT_EQ(this->meter_.asked, (Bytes{3, 7}));
}

TEST_F(MeterTest, DoesNotAskASilentDeviceForever) {
  this->pair_(this->meter_);
  this->meter_.only_acknowledges = true;
  this->restart_();
  this->run_(10000);
  const size_t sent = this->radio_.sent.size();
  this->run_(10 * 60 * 1000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

// Only a failed request for the status ends that for the other channels too
TEST_F(MeterTest, AsksAlsoIfTheDeviceReportsWhileItsCounterIsAskedInVain) {
  this->pair_(this->meter_);
  this->radio_.lose_from_access_point = 8;  // All requests for its counter
  this->restart_(0);
  this->run_until_([this] { return this->radio_.lose_from_access_point == 0 && !this->radio_.is_busy(); });
  this->meter_.asked.clear();
  this->meter_.report(this->meter_.status());  // Before the last one has failed
  this->run_(10000);
  EXPECT_EQ(this->meter_.asked, (Bytes{3, 7}));
}

TEST_F(MeterTest, AsksForAllChannelsAgainIfTheFirstRequestIsLost) {
  this->pair_(this->meter_);
  this->restart_();
  this->meter_.asked.clear();
  signal = NAN;
  this->run_until_([] { return !std::isnan(signal); });  // Now the hub knows the counter
  this->radio_.lose_from_access_point = 4;
  this->run_(10000);
  EXPECT_EQ(this->meter_.asked, (Bytes{3, 7}));
}

TEST_F(MeterTest, ACommandDuringTheLastFailedStatusRequestIsSent) {
  this->pair_(this->meter_);
  this->meter_.only_acknowledges = true;
  this->restart_();
  this->run_(4000);  // The second request waits for its answer
  this->meter_.only_acknowledges = false;
  this->device_->send_command({2, 4, 200});
  this->run_(5000);
  EXPECT_EQ(this->meter_.commands, 1);
}

TEST_F(MeterTest, AsksForTheMeterAfterAnIgnoredCommand) {
  this->pair_(this->meter_);
  // Either the answer or the status after it shows that the lamp is still off
  for (const bool only_confirms : {false, true}) {
    this->meter_.only_confirms = only_confirms;
    this->restart_();
    HomematicIPSwitch relay{this->device_.get()};
    this->add_entity_(this->device_.get(), &relay);
    relay.turn_on();
    this->run_(15000);
    EXPECT_FLOAT_EQ(this->power_.state, 36.47f) << only_confirms;
  }
}

TEST_F(MeterTest, AsksForAllChannelsWhenThereIsAirtimeAgain) {
  this->pair_(this->meter_);
  do {
    this->device_->send_next_step({2, 4, 200});  // Unlike a command, it is not limited
    this->run_(250);
  } while (this->radio_.now - this->radio_.sent_at.back() < 1000);
  this->meter_.asked.clear();
  delay(70 * 60 * 1000);
  this->run_(3000);
  EXPECT_EQ(this->meter_.asked, (Bytes{3, 7}));
}

// Anyone could have sent its first message
TEST_F(MeterTest, ShowsNoSignalBeforeTheDeviceIsCertain) {
  this->pair_(this->meter_);
  this->restart_();
  signal = NAN;
  this->radio_.lose_from_access_point = 1000;
  this->meter_.report(this->meter_.status());
  this->run_(1000);
  EXPECT_TRUE(std::isnan(signal));
}

TEST_F(MeterTest, ShowsTheSignalOfADeviceThatDoesNotObey) {
  this->pair_(this->meter_);
  this->meter_.only_acknowledges = true;
  this->device_->send_command({2, 4, 200});
  this->run_(10000);
  EXPECT_FLOAT_EQ(signal, -60);
}

TEST_F(MeterTest, ShowsTheSignalWhileTheDeviceReplies) {
  this->pair_(this->meter_);
  EXPECT_FLOAT_EQ(signal, -60);
  this->lose_contact_();
  EXPECT_TRUE(std::isnan(signal));
  this->meter_.report(this->meter_.status());
  this->run_(1000);
  EXPECT_FLOAT_EQ(signal, -60);
}

// A UART or UDP interface does not measure the signal strength
TEST_F(MeterTest, ShowsADeviceAsConnectedWithoutASignalStrength) {
  this->radio_.rssi = NAN;
  this->pair_(this->meter_);
  EXPECT_TRUE(connected);
  EXPECT_TRUE(std::isnan(signal));
  this->lose_contact_();
  EXPECT_FALSE(connected);
  this->meter_.report(this->meter_.status());
  this->run_(1000);
  EXPECT_TRUE(connected);
}

TEST_F(MeterTest, NoticesThatASilentDeviceIsGone) {
  this->pair_(this->meter_);
  this->radio_.loss = 1;
  delay(110 * 60 * 1000);
  this->run_(10000);
  EXPECT_FLOAT_EQ(signal, -60);
  delay(10 * 60 * 1000);
  this->run_(10000);
  EXPECT_TRUE(std::isnan(signal));
}

// Although an automation that got stuck replaces each command before it is given up
TEST_F(MeterTest, NoticesThatADeviceIsGoneWithCommandsAllTheTime) {
  this->pair_(this->meter_);
  this->radio_.loss = 1;
  for (uint8_t i = 0; i < 100; i++) {
    this->device_->send_command({2, 4, static_cast<uint8_t>(i % 2 * 200)});
    this->run_(100);
  }
  EXPECT_TRUE(std::isnan(signal));
}

// One failed try is not enough for that
TEST_F(MeterTest, StaysConnectedWhileACommandHasToWait) {
  this->pair_(this->meter_);
  for (uint8_t i = 0; i < 12; i++) {
    this->device_->send_command({2, 4, static_cast<uint8_t>(i % 2 * 200)});
    this->run_(500);
  }
  this->radio_.lose_from_access_point = 4;
  this->device_->request_status();
  this->run_until_([this] { return this->radio_.lose_from_access_point == 0; });
  this->run_(300);
  EXPECT_FALSE(std::isnan(signal));
  EXPECT_TRUE(connected);
}

TEST_F(MeterTest, KeepsTheSignalOfASilentDeviceThatReplies) {
  this->pair_(this->meter_);
  this->meter_.asked.clear();
  delay(2 * 60 * 60 * 1000);
  signal = NAN;
  this->run_(10000);
  EXPECT_FLOAT_EQ(signal, -60);
  EXPECT_EQ(this->meter_.asked, (Bytes{3, 7}));
}

TEST_F(MeterTest, DoesNotAskADeviceThatReports) {
  this->pair_(this->meter_);
  this->meter_.asked.clear();
  for (int i = 0; i < 10; i++) {
    delay(108 * 60 * 1000);
    this->meter_.report(this->meter_.status());
    this->run_(10000);
  }
  EXPECT_TRUE(this->meter_.asked.empty());
}

TEST_F(MeterTest, DoesNotAskADeviceWithoutASensor) {
  this->pair_(this->meter_);
  this->device_->set_contact_publisher(nullptr);
  this->meter_.asked.clear();
  delay(3 * 60 * 60 * 1000);
  this->run_(10000);
  EXPECT_TRUE(this->meter_.asked.empty());
  this->lose_contact_();
  this->meter_.look_for_routers(NETWORK_KEY);
  this->run_(10000);
  EXPECT_TRUE(this->meter_.asked.empty());
}

TEST_F(MeterTest, AsksADeviceThatIsGoneOnlyEveryTwoHours) {
  this->pair_(this->meter_);
  this->lose_contact_();
  this->radio_.loss = 1;
  delay(2 * 60 * 60 * 1000);
  this->run_(10000);
  const size_t sent = this->radio_.sent.size();
  this->run_(60 * 60 * 1000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  this->radio_.loss = 0;
  delay(60 * 60 * 1000);
  this->run_(10000);
  EXPECT_FLOAT_EQ(signal, -60);
}

TEST_F(MeterTest, DevicesThatAreGoneDoNotHoldUpACommand) {
  this->pair_(this->meter_);
  for (uint32_t i = 2; i < 10; i++) {
    this->gone_.push_back(std::make_unique<Device>(ACCESS_POINT + i, BOSCH_LIGHT_CONTROL, 3));
    this->gone_.back()->set_contact_publisher([](bool /*connected*/, float /*rssi*/) {});
    this->hub_->register_device(this->gone_.back().get());
  }
  this->run_(30000);
  delay(2 * 60 * 60 * 1000);
  const size_t sent = this->radio_.sent.size();
  this->run_until_([this, sent] { return this->radio_.sent.size() > sent; });
  this->device_->send_command({2, 4, 200});
  this->run_(1500);
  EXPECT_EQ(this->meter_.commands, 1);
}

TEST_F(MeterTest, FindsADeviceThatIsBack) {
  this->pair_(this->meter_);
  this->meter_.look_for_routers(NETWORK_KEY);
  const size_t sent = this->radio_.sent.size();
  this->run_(1000);
  EXPECT_EQ(this->radio_.sent.size(), sent);  // The hub knows that the device is there
  this->lose_contact_();
  EXPECT_TRUE(std::isnan(signal));
  this->meter_.look_for_routers(LABEL_KEY);  // Someone else with its address
  this->run_(1000);
  EXPECT_TRUE(std::isnan(signal));
  this->meter_.look_for_routers(NETWORK_KEY);
  this->run_(1000);
  EXPECT_FLOAT_EQ(signal, -60);
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
