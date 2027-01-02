#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/light/homematicip_light.h"
#include "esphome/components/homematicip/switch/homematicip_switch.h"
#include "esphome/components/logger/logger.h"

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
  // Returns how often the log says this meanwhile
  static int count_in_log_(const std::string &text, const std::function<void()> &run) {
    const uint32_t baud_rate = logger::global_logger->get_baud_rate();
    logger::global_logger->set_baud_rate(115200);
    ::testing::internal::CaptureStdout();
    run();
    const std::string log = ::testing::internal::GetCapturedStdout();
    logger::global_logger->set_baud_rate(baud_rate);
    int count = 0;
    for (size_t at = log.find(text); at != std::string::npos; at = log.find(text, at + 1))
      count++;
    return count;
  }
  // It is off then
  void use_up_commands_(int count = 10) {
    this->radio_.is_polite = true;  // Else a report can be lost
    this->wait_for_free_commands_();
    this->lamp_.commands = 0;
    for (int i = count; i-- > 0;) {
      this->turn_(i % 2 != 0);
      this->run_(500);
      EXPECT_EQ(this->lamp_.commands, count - i);
    }
    EXPECT_FALSE(this->lamp_.relay);
  }

  FakeSwitch lamp_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<Device> shutter_;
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

// By an automation that got stuck
TEST_F(LightTest, SendsOnlyTheLastOfTooManyCommands) {
  this->pair_(this->lamp_);
  for (int round = 0; round < 2; round++) {
    this->use_up_commands_();
    const int warnings = count_in_log_("too many commands", [this] {
      for (int i = 0; i < 241; i++) {  // For two minutes
        this->turn_(i % 2 == 0);
        this->run_(500);
        EXPECT_EQ(this->is_on_(), i % 2 == 0);
      }
    });
    EXPECT_EQ(warnings, 1);
    EXPECT_GE(this->lamp_.commands, 13);
    EXPECT_LE(this->lamp_.commands, 14);
    this->run_(31000);
    EXPECT_TRUE(this->lamp_.relay);
    EXPECT_TRUE(this->is_on_());
  }
}

// It was turned on, but the answer was lost. A report then shows that while the next command waits.
TEST_F(LightTest, ACommandBeforeTheOneThatWaitsIsNotByHand) {
  this->pair_(this->lamp_);
  for (const int lost : {0, 1, 3}) {  // Answers
    for (const uint32_t gap : {20, 40, 60, 80, 100, 300}) {
      for (const uint32_t wait : {1, 500, 2000}) {
        SCOPED_TRACE(::testing::Message() << "lost " << lost << " after " << gap << " and " << wait);
        this->use_up_commands_(9);
        this->turn_(true);
        this->radio_.lose_from_device = lost;
        this->run_(gap);
        this->turn_(false);
        this->run_(wait);
        this->radio_.lose_from_device = 0;
        this->lamp_.report(this->lamp_.status());
        this->run_(60000);
        EXPECT_FALSE(this->lamp_.relay);
      }
    }
  }
}

// The second command came before the first one was confirmed
TEST_F(LightTest, ACommandThatWaitsAfterAQuickOneDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->lamp_);
  for (const uint32_t gap : {5, 20, 40, 60, 80, 100, 300}) {
    SCOPED_TRACE(gap);
    this->use_up_commands_(9);
    this->turn_(true);
    this->run_(gap);
    this->turn_(false);
    this->run_(5000);
    ASSERT_TRUE(this->lamp_.relay);
    this->lamp_.switch_by_hand(false);
    this->run_(2000);
    this->lamp_.switch_by_hand(true);
    this->run_(60000);
    EXPECT_TRUE(this->lamp_.relay);
  }
}

// The last one wins, also if someone uses the button of the lamp while a command waits
TEST_F(LightTest, ACommandThatWaitsDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->lamp_);
  for (const bool is_wanted : {true, false}) {
    this->use_up_commands_();
    this->turn_(is_wanted);
    this->run_(500);
    this->lamp_.switch_by_hand(true);
    this->run_(500);
    EXPECT_TRUE(this->is_on_()) << is_wanted;
    this->run_(3000);
    this->lamp_.switch_by_hand(false);
    this->run_(60000);
    EXPECT_FALSE(this->lamp_.relay) << is_wanted;
    EXPECT_FALSE(this->is_on_()) << is_wanted;
    EXPECT_EQ(this->lamp_.commands, 10) << is_wanted;
  }
}

// The hub still waits for an answer, so it did not look at the command yet
TEST_F(LightTest, ByHandDropsACommandThatJustCame) {
  this->pair_(this->lamp_);
  this->use_up_commands_();
  this->radio_.lose_from_access_point = 1;
  this->device_->request_status();
  this->run_(20);
  this->turn_(false);
  this->lamp_.switch_by_hand(true);
  this->run_(60000);
  EXPECT_EQ(this->lamp_.commands, 10);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
}

// The switch gets each report first, and its automation reacts at once
TEST_F(LightTest, ByHandDropsTheCommandForBothEntitiesButNotANewOne) {
  this->pair_(this->lamp_);
  HomematicIPSwitch relay{this->device_.get()};
  entities[0].insert(entities[0].begin(), [&relay](const Status &status) { return relay.on_status(status); });
  bool is_automated = false;
  relay.add_on_state_callback([&](bool state) {
    if (is_automated && state)
      relay.control(false);
  });
  for (const bool automated : {false, true}) {
    this->use_up_commands_();
    this->turn_(false);
    this->run_(500);
    is_automated = automated;
    this->lamp_.switch_by_hand(true);
    this->run_(500);
    EXPECT_EQ(this->is_on_(), !automated);
    this->run_(40000);
    EXPECT_EQ(this->lamp_.relay, !automated);
    EXPECT_EQ(this->is_on_(), !automated);
    is_automated = false;
  }
  entities[0].erase(entities[0].begin());
}

// People walk to the lamp when the command did not arrive
TEST_F(LightTest, ACommandThatWaitsDoesNotUndoWhatSomeoneDidByHandAfterAnOutage) {
  this->pair_(this->lamp_);
  this->radio_.loss = 1;
  for (int i = 0; i < 7; i++) {
    this->turn_(i % 2 == 0);
    this->run_(10000);
  }
  this->turn_(false);
  this->run_(500);
  this->radio_.loss = 0;
  this->lamp_.commands = 0;
  this->lamp_.switch_by_hand(true);
  this->run_(60000);
  EXPECT_EQ(this->lamp_.commands, 0);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
}

TEST_F(LightTest, ACommandStillWaitsWhenATimerIsOver) {
  this->pair_(this->lamp_);
  this->use_up_commands_();
  this->run_(31000);  // One is free again
  this->device_->turn_on_for(2000);
  this->run_(500);
  ASSERT_TRUE(this->lamp_.relay);
  this->turn_(true);
  this->run_(7000);
  ASSERT_FALSE(this->lamp_.relay);
  this->run_(31000);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
}

// Each command takes much more airtime than one for a lamp that replies
TEST_F(LightTest, ALampWithoutPowerDoesNotUseUpTheAirtime) {
  this->pair_(this->lamp_);
  this->lamp_.paired = false;
  this->radio_.sent.clear();
  for (int i = 0; i < 120; i++) {  // For an hour
    this->turn_(i % 2 == 0);
    this->run_(30000);
  }
  EXPECT_LT(this->radio_.sent_us(), 12000000u);
}

TEST_F(LightTest, ALampThatHasPowerAgainGetsTheNextCommandAtOnce) {
  this->pair_(this->lamp_);
  this->lamp_.paired = false;
  for (int i = 0; i < 20; i++) {
    this->turn_(i % 2 == 0);
    this->run_(10000);
  }
  this->run_(120000);
  this->turn_(true);  // So that the next one would have to wait
  this->run_(3000);
  this->lamp_.paired = true;
  this->lamp_.report(this->lamp_.status());
  this->run_(1000);
  this->turn_(true);
  this->run_(500);
  EXPECT_TRUE(this->lamp_.relay);
  this->turn_(false);
  this->run_(5000);
  EXPECT_TRUE(this->lamp_.relay);  // Only that one was free
}

// Each reply to a question for the counter would free another command
TEST_F(LightTest, ALampThatOnlyAcknowledgesGetsNoMoreCommands) {
  this->pair_(this->lamp_);
  this->lamp_.only_acknowledges = true;
  this->radio_.sent.clear();
  for (int i = 0; i < 1200; i++) {  // For 20 minutes
    this->turn_(i % 2 == 0);
    this->run_(1000);
  }
  EXPECT_LT(this->radio_.sent_us(), 10000000u);
}

TEST_F(LightTest, ABusyChannelTakesNoAirtime) {
  this->pair_(this->lamp_);
  this->radio_.jammed = true;
  for (int i = 0; i < 8; i++) {
    this->turn_(i % 2 == 0);
    this->run_(5000);
  }
  this->radio_.jammed = false;
  this->turn_(true);
  this->run_(500);
  EXPECT_TRUE(this->lamp_.relay);
}

TEST_F(LightTest, ShowsACommandThatHasToWait) {
  this->pair_(this->lamp_);
  this->use_up_commands_();
  this->turn_(true);
  this->run_(500);
  this->lamp_.report(this->lamp_.status());  // Nobody used its button, so it still waits
  this->run_(500);
  EXPECT_FALSE(this->lamp_.relay);
  EXPECT_TRUE(this->is_on_());
  this->run_(30000);
  EXPECT_TRUE(this->lamp_.relay);
}

// Although the answer to the one before comes, which was interrupted by the stop of a shutter
TEST_F(LightTest, ShowsACommandThatHasToWaitAfterALateAnswer) {
  this->pair_(this->lamp_);
  this->shutter_ = std::make_unique<Device>(DEVICE_2, 354, 3);
  this->hub_->register_device(this->shutter_.get());
  for (const uint32_t pause : {100, 165}) {  // Before and after the hub interrupts it
    this->use_up_commands_();
    this->run_(31000);  // One is free again
    this->radio_.lose_from_device = 1;
    this->turn_(true);
    this->run_(20);
    this->shutter_->send_command({COMMAND_STOP, 4});
    this->run_(pause);
    this->turn_(false);
    this->run_(10000);
    EXPECT_TRUE(this->lamp_.relay) << pause;
    EXPECT_FALSE(this->is_on_()) << pause;
    this->run_(30000);
    EXPECT_FALSE(this->lamp_.relay) << pause;
  }
}

// The lamp does not hear the hub, but each report of it makes the hub ask a question
TEST_F(LightTest, ACommandDoesNotWaitLongAfterManyUnansweredQuestions) {
  this->pair_(this->lamp_);
  this->use_up_commands_();
  this->radio_.lose_from_access_point = 100000;
  this->turn_(false);  // Has to wait, so the lamp is limited now
  for (int i = 0; i < 50; i++) {
    this->lamp_.report(this->lamp_.status(), 0x85);
    this->run_(15000);
  }
  this->radio_.lose_from_access_point = 0;
  this->lamp_.report(this->lamp_.status(), 0x85);
  this->run_(5000);
  this->turn_(true);
  this->run_(125000);
  EXPECT_TRUE(this->lamp_.relay);
}

// Whether that was on its way, ignored or lost
TEST_F(LightTest, NeverSendsACommandThatWasReplaced) {
  this->pair_(this->lamp_);
  for (const uint32_t pause : {20, 500, 1500, 5000}) {
    for (const bool is_lost : {false, true}) {
      this->use_up_commands_();
      this->run_(31000);  // One is free again
      this->lamp_.ignored = !is_lost;
      this->radio_.lose_from_access_point = is_lost ? 6 : 0;
      this->turn_(true);
      this->run_(pause);
      const bool was_on = this->lamp_.relay;
      this->turn_(false);
      this->run_(100000);
      EXPECT_LE(this->lamp_.commands, pause < 2500 ? 12 : 13) << pause;
      EXPECT_FALSE(this->lamp_.relay) << pause;
      EXPECT_FALSE(this->is_on_()) << pause;
      EXPECT_FALSE(was_on && pause < 1000) << pause;
    }
  }
}

// The log tells this once for each command, not all the time while another one waits
TEST_F(LightTest, TellsThatTheAirtimeIsUsedUp) {
  this->pair_(this->lamp_);
  for (int commands = 0; commands < 4; commands++) {  // So that either a command or a question is the last one
    delay(70 * 60 * 1000);
    this->use_up_commands_();
    const auto send = [this](uint32_t wait) {
      this->device_->send_next_step({2, 4, 200});  // Not limited
      this->run_(wait);
    };
    for (int i = 0; i < commands; i++)
      send(300);
    const int warnings = count_in_log_("command dropped", [this, &send] {
      do {
        send(20);
        this->turn_(false);
        this->device_->request_status();
        this->run_(300);
      } while (this->radio_.now - this->radio_.sent_at.back() < 1000);
    });
    EXPECT_GE(warnings, 1) << commands;
    EXPECT_LE(warnings, 10) << commands;
  }
}

TEST_F(LightTest, ATimeThatHasToWaitStaysComplete) {
  this->pair_(this->lamp_);
  this->use_up_commands_();
  this->device_->turn_on_for(5000);
  this->run_(1000);
  EXPECT_FALSE(this->lamp_.relay);
  this->run_until_([this] { return this->lamp_.relay; }, 31000);
  this->run_(4000);
  EXPECT_TRUE(this->lamp_.relay);
  this->run_(2000);
  EXPECT_FALSE(this->lamp_.relay);
  EXPECT_EQ(this->lamp_.commands, 11);
}

TEST_F(LightTest, QuestionsAreNoCommands) {
  this->pair_(this->lamp_);
  for (int i = 0; i < 50; i++) {
    this->device_->request_status();
    this->run_(300);
  }
  this->turn_(true);
  this->run_(500);
  EXPECT_TRUE(this->lamp_.relay);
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

TEST_F(LightTest, FollowsItsButtonAfterADroppedCommand) {
  this->pair_(this->lamp_);
  for (const int after : {20, 300}) {  // 300: the hub has gone on since the answer
    SCOPED_TRACE(after);
    this->radio_.is_polite = true;
    this->wait_for_free_commands_();
    for (int i = 0; i < 9; i++) {
      this->turn_(i % 2 != 0);
      this->run_(500);
    }
    this->turn_(true);
    this->run_(15);
    this->turn_(false);  // Waits
    this->run_until_([this] { return this->lamp_.relay && this->lamp_.send_again == 0; });
    this->run_(after);
    this->lamp_.switch_by_hand(false);
    this->run_(3000);
    ASSERT_FALSE(this->device_->has_waiting_command());
    EXPECT_FALSE(this->is_on_());
    this->lamp_.switch_by_hand(true);  // Later
    this->run_(3000);
    EXPECT_TRUE(this->is_on_());
    this->turn_(false);
    this->run_(60000);
  }
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
