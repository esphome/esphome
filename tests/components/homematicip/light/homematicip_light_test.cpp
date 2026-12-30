#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/light/homematicip_light.h"

namespace esphome::homematicip::testing {

class LightTest : public AccessPointTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->lamp_};
    this->device_ = std::make_unique<Device>(DEVICE, BOSCH_LIGHT_CONTROL, 3);
    this->hub_->register_device(this->device_.get());
    this->light_ = std::make_unique<HomematicIPLight>(this->device_.get());
    this->add_entity_(this->device_.get(), this->light_.get());
    this->state_ = std::make_unique<light::LightState>(this->light_.get());
    if (this->is_called_early_)
      this->turn_(true);
    this->state_->setup();
  }
  void loop_entities() override { this->state_->loop(); }
  void turn_(bool is_on) { this->state_->make_call().set_state(is_on).perform(); }
  bool is_on_() { return this->state_->remote_values.is_on(); }

  FakeSwitch lamp_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIPLight> light_;
  std::unique_ptr<light::LightState> state_;
  bool is_called_early_{false};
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
  this->lamp_.switch_by_hand(true);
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
  for (int i = 0; i < 5000; i++) {
    this->run_(1);
    ASSERT_TRUE(this->is_on_());  // Also between the two
  }
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_EQ(this->lamp_.commands, 2);
}

// The answer shows the timer, so it confirms the command. A lamp that is on already shows only that without it.
TEST_F(LightTest, TurnsOnForSomeTimeAndRepeatsATimeThatWasIgnored) {
  this->pair_(this->lamp_);
  this->device_->turn_on_for(5000);
  this->run_(1000);
  EXPECT_EQ(this->lamp_.last_command, (Bytes{2, 4, 200, 0x00, 0xA0, 0x06, 0x40}));
  EXPECT_TRUE(this->is_on_());
  this->run_(10000);
  EXPECT_FALSE(this->lamp_.relay);
  EXPECT_FALSE(this->is_on_());
  EXPECT_EQ(this->lamp_.commands, 1);
  this->turn_(true);
  this->run_(3000);
  this->lamp_.ignored = 1;
  this->device_->turn_on_for(5000);
  this->run_(4000);
  EXPECT_EQ(this->lamp_.state(), 0xC2);
  EXPECT_EQ(this->lamp_.commands, 4);
  this->run_(10000);
  EXPECT_FALSE(this->is_on_());
  EXPECT_EQ(this->lamp_.commands, 4);
}

TEST_F(LightTest, IgnoresTheOldStateWhileACommandIsOnItsWay) {
  this->pair_(this->lamp_);
  this->turn_(true);
  this->lamp_.report(this->lamp_.status());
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
    this->lamp_.switch_by_hand(on);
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

TEST_F(LightTest, FlashesAlsoALampThatIsOn) {
  this->pair_(this->lamp_);
  for (const bool is_on : {false, true}) {
    this->turn_(is_on);
    this->run_(5000);
    this->state_->make_call().set_state(!is_on).set_flash_length(2000).perform();
    this->run_(1000);
    EXPECT_EQ(this->lamp_.relay, !is_on);
    this->run_(5000);
    EXPECT_EQ(this->lamp_.relay, is_on);
    EXPECT_EQ(this->is_on_(), is_on);
  }
  EXPECT_EQ(this->lamp_.commands, 6);
}

// From on_boot with a high priority. The state at the start replaces it.
TEST_F(LightTest, ACallBeforeTheSetupDoesNotSwitchTheRelay) {
  this->pair_(this->lamp_);
  this->lamp_.relay = true;
  this->is_called_early_ = true;
  this->restart_();
  this->run_(10000);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
  EXPECT_EQ(this->lamp_.commands, 0);
}

TEST_F(LightTest, ReturnsToWhatWasReportedAfterTheLostCommand) {
  this->pair_(this->lamp_);
  this->turn_(true);
  this->run_(3000);
  this->radio_.lose_from_access_point = 1000;
  this->turn_(true);
  this->run_(50);
  this->lamp_.switch_by_hand(false);
  this->run_(10000);
  EXPECT_FALSE(this->is_on_());
}

TEST_F(LightTest, IsAnOnOffLight) {
  const auto modes = this->state_->get_traits().get_supported_color_modes();
  EXPECT_EQ(modes.get_mask(), light::ColorModeMask({light::ColorMode::ON_OFF}).get_mask());
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
