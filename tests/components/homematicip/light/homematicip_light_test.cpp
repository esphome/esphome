#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/light/homematicip_light.h"

namespace esphome::homematicip::testing {

struct FakeLamp : public FakeDevice {
  explicit FakeLamp(Radio &radio) : FakeDevice(radio, 355) {}
  uint8_t state() const { return this->relay ? 0x42 : 0; }
  Bytes status() override { return {0x02, 0x80, 8, 3, this->state(), 4, this->state()}; }
  Bytes command(const Bytes &command) override {
    if (this->ignored > 0) {
      this->ignored--;
    } else {
      this->relay = command[2] != 0;
    }
    return {0x01, 0x80, 4, 8, this->state()};
  }
  void report() { FakeDevice::report(this->status()); }
  bool relay{false};
  int ignored{0};
};

class LightTest : public AccessPointTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->lamp_};
    this->device_ = std::make_unique<Device>(DEVICE, 355, 3);
    this->hub_->register_device(this->device_.get());
    this->light_ = std::make_unique<HomematicIPLight>(this->device_.get());
    this->add_entity_(this->device_.get(), this->light_.get());
    this->state_ = std::make_unique<light::LightState>(this->light_.get());
    this->state_->setup();
  }
  void loop_entities() override { this->state_->loop(); }
  void turn_(bool is_on) { this->state_->make_call().set_state(is_on).perform(); }
  bool is_on_() { return this->state_->remote_values.is_on(); }

  FakeLamp lamp_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIPLight> light_;
  std::unique_ptr<light::LightState> state_;
};

TEST_F(LightTest, SwitchesTheRelay) {
  this->pair_(this->lamp_);
  EXPECT_FALSE(this->is_on_());
  this->turn_(true);
  this->run_(1000);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
  this->turn_(false);
  this->run_(10000);
  EXPECT_FALSE(this->lamp_.relay);
  EXPECT_EQ(this->lamp_.commands, 2);
}

TEST_F(LightTest, FollowsTheRelayAndDoesNotSwitchItAfterARestart) {
  this->pair_(this->lamp_);
  this->lamp_.relay = true;
  this->lamp_.report();
  this->run_(500);
  EXPECT_TRUE(this->is_on_());
  this->restart_();
  this->run_(10000);
  EXPECT_TRUE(this->is_on_());
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_EQ(this->lamp_.commands, 0);
}

TEST_F(LightTest, ReturnsToTheStateOfTheRelayIfACommandIsLost) {
  this->pair_(this->lamp_);
  this->radio_.loss = 1;
  this->turn_(true);
  this->run_(500);
  EXPECT_TRUE(this->is_on_());  // Not known to be lost yet
  this->run_(30000);
  EXPECT_FALSE(this->is_on_());
  this->radio_.loss = 0;
  this->run_(30000);
  EXPECT_FALSE(this->lamp_.relay);
}

TEST_F(LightTest, ReturnsToOnIfTurningOffIsLost) {
  this->pair_(this->lamp_);
  this->turn_(true);
  this->run_(3000);
  this->radio_.loss = 1;
  this->turn_(false);
  this->run_(30000);
  EXPECT_TRUE(this->is_on_());
}

TEST_F(LightTest, ReturnsToTheStateOfTheRelayIfACommandIsRefused) {
  this->pair_(this->lamp_);
  this->lamp_.refuses = true;
  this->turn_(true);
  this->run_(3000);
  EXPECT_FALSE(this->is_on_());
}

TEST_F(LightTest, RepeatsACommandThatChangedNothing) {
  this->pair_(this->lamp_);
  this->lamp_.ignored = 1;
  this->turn_(true);
  this->run_(5000);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
  EXPECT_EQ(this->lamp_.commands, 2);
}

TEST_F(LightTest, IgnoresTheOldStateWhileACommandIsOnItsWay) {
  this->pair_(this->lamp_);
  this->turn_(true);
  this->lamp_.report();
  for (int i = 0; i < 1000; i++) {
    this->run_(1);
    ASSERT_TRUE(this->is_on_());
  }
  EXPECT_TRUE(this->lamp_.relay);
}

TEST_F(LightTest, TheLastOfSeveralCommandsCounts) {
  this->pair_(this->lamp_);
  for (const uint32_t pause : {5, 40, 100, 160, 300}) {
    for (const bool last : {false, true, false}) {
      this->turn_(!last);
      this->run_(pause);
      this->turn_(last);
      this->run_(3000);
      EXPECT_EQ(this->lamp_.relay, last) << pause;
      EXPECT_EQ(this->is_on_(), last) << pause;
      this->run_(60000);
    }
  }
}

TEST_F(LightTest, SwitchesALampWhoseStateIsNotKnown) {
  this->pair_(this->lamp_);
  this->restart_();
  this->radio_.jammed = true;
  this->run_(20000);
  this->radio_.jammed = false;
  this->turn_(true);
  this->run_(1000);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
}

TEST_F(LightTest, CarriesOutACommandOfTheFirstMoment) {
  this->pair_(this->lamp_);
  this->run_(10000);
  this->radio_.forget_listeners();
  this->create_();
  this->turn_(true);
  this->start_();
  this->run_(3000);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
}

// The lamp was switched on by hand, but its report never arrived
TEST_F(LightTest, SwitchesALampOffThatSeemsToBeOff) {
  this->pair_(this->lamp_);
  this->lamp_.relay = true;
  this->turn_(false);
  this->run_(1000);
  EXPECT_FALSE(this->lamp_.relay);
}

// At any moment while the first command is on its way or answered
TEST_F(LightTest, NoCommandIsLostToAnAnswer) {
  this->pair_(this->lamp_);
  for (uint32_t pause = 0; pause < 200; pause++) {
    this->turn_(true);
    this->run_(pause);
    this->turn_(false);
    this->run_(2000);
    ASSERT_FALSE(this->lamp_.relay) << pause;
    ASSERT_FALSE(this->is_on_()) << pause;
    this->run_(60000);
  }
}

TEST_F(LightTest, FollowsTheRelayAfterALostCommand) {
  this->pair_(this->lamp_);
  this->radio_.loss = 1;
  this->turn_(true);
  this->run_(30000);
  this->radio_.loss = 0;
  for (const bool on : {true, false}) {
    this->lamp_.relay = on;
    this->lamp_.report();
    this->run_(3000);
    EXPECT_EQ(this->is_on_(), on);
  }
}

// The lamp was never heard, so nobody knows better
TEST_F(LightTest, IsOffAfterALostCommandToAnUnknownLamp) {
  this->start_();
  this->run_(5000);
  this->turn_(true);
  this->run_(500);
  EXPECT_TRUE(this->is_on_());
  this->run_(30000);
  EXPECT_FALSE(this->is_on_());
}

TEST_F(LightTest, SwitchesAlsoWithoutPublishing) {
  this->pair_(this->lamp_);
  for (const bool state : {true, false}) {
    this->state_->make_call().set_state(state).set_publish(false).perform();
    this->run_(1000);
    EXPECT_EQ(this->lamp_.relay, state);
  }
  EXPECT_EQ(this->lamp_.commands, 2);
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
