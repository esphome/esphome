#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/climate/homematicip_climate.h"

namespace esphome::homematicip::testing {

struct FakeThermostat : public FakeDevice {
  explicit FakeThermostat(Radio &radio) : FakeDevice(radio, 397) { this->state_channel = 1; }
  Bytes status() override {
    const uint8_t reported = this->mode == 0xC0 ? 0xC9 : this->mode | this->target;
    Bytes status{0, 0x80, 1, 1, 0, 0xF2, 0x2E, 4, 1, reported, uint8_t(this->is_cooling ? 0x60 : 0), 0};
    if (!this->only_heats)
      status.insert(status.end(), {13, 1, this->is_cooling, 13, 8, 0});
    return status;
  }
  Bytes command(const Bytes &command) override {
    this->received.push_back(command);
    EXPECT_EQ(command[1], 1);
    if (this->ignored > 0) {
      this->ignored--;
      return this->status();
    }
    if (command[0] == 0x84) {
      EXPECT_EQ(command[2], 0);
      EXPECT_TRUE(command[3] == 0xC0 || command[3] == 0x80);
      this->is_cooling = command[3] == 0xC0;
    } else {
      EXPECT_EQ(command[0], 0x80);
      for (size_t i = 2; i < command.size(); i += 2) {
        EXPECT_TRUE(command[i] == 2 || command[i] == 4);
        (command[i] == 2 ? this->target : this->mode) = command[i + 1];
      }
    }
    return this->status();
  }
  // It forgets these, and starts with 17 degrees by its own program
  void lose_setting() {
    this->target = 34;
    this->mode = 0;
    this->is_cooling = false;
  }
  // As recorded
  void lose_power() {
    this->lose_setting();
    this->knows_counter = false;
    this->report(this->status(), 0x05, this->radio.now + 2000);
  }
  int ignored{0};
  uint8_t target{34};
  uint8_t mode{0};
  bool is_cooling{false};
  bool only_heats{false};
  std::vector<Bytes> received;
};

class ClimateTest : public AccessPointTest {
 public:
  bool on_status(const Status &status) {
    this->is_lost_ |= status.message.empty();
    return false;
  }

 protected:
  void create() override {
    this->radio_.devices = {&this->thermostat_};
    this->device_ = std::make_unique<Device>(DEVICE, 397, 1);
    this->hub_->register_device(this->device_.get());
    this->cancel_check_();
    this->climate_ = std::make_unique<HomematicIPClimate>(this->device_.get());
    this->climate_->setup();
    this->add_entity_(this->device_.get(), this->climate_.get());
  }
  void TearDown() override {
    AccessPointTest::TearDown();
    this->cancel_check_();
  }
  void cancel_check_() { App.scheduler.cancel_timeout(this->climate_.get(), uint32_t{0}); }
  void set_(float target) { this->climate_->make_call().set_target_temperature(target).perform(); }
  void set_(climate::ClimateMode mode) { this->climate_->make_call().set_mode(mode).perform(); }
  void set_(climate::ClimateMode mode, float target) {
    this->climate_->make_call().set_mode(mode).set_target_temperature(target).perform();
  }
  /// Afterwards, each further command has to wait. It is then set to this target or one degree more.
  void use_all_commands_(int count = 10, climate::ClimateMode mode = climate::CLIMATE_MODE_HEAT, float target = 20.0f) {
    this->set_(mode, target);
    // After lost answers, it can have to wait as well. It would then be sent later and count as one of the next ones.
    this->run_until_([this] { return !this->device_->has_waiting_command(); }, 5 * CommandLimit::COST_MS);
    this->wait_for_free_commands_();
    for (int i = 0; i < count; i++) {
      this->set_(target + (i + 1) % 2);
      this->run_(500);
    }
  }
  /// Always cools to 25 degrees or more, or heats to 20 or less.
  void set_any_(uint32_t random) {
    const bool cools = random % 2 == 0;
    this->set_(cools ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT, (cools ? 25 : 16) + random / 2 % 5);
  }
  bool is_right_() const {
    return this->thermostat_.mode != 0x40 || this->thermostat_.is_cooling == (this->thermostat_.target >= 50);
  }
  void recover_() {
    this->radio_.loss = 0;
    // It reports nothing by itself
    for (int i = 0; i < 3; i++) {
      delay(5 * 60 * 1000);
      this->run_(10000);
    }
  }
  /// From cooling to 28 degrees to heating to 20, until the first of the two commands arrived.
  void change_to_heating_() {
    this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
    this->run_(5000);
    ASSERT_TRUE(this->thermostat_.is_cooling);
    ASSERT_EQ(this->thermostat_.target, 56);
    this->set_(climate::CLIMATE_MODE_HEAT, 20.0f);
    this->run_until_([this] { return !this->thermostat_.is_cooling; });
  }
  void return_after_an_outage_() {
    this->radio_.loss = 1;
    this->run_(30000);
    this->radio_.loss = 0;
    this->thermostat_.report(this->thermostat_.status());
    this->run_(30000);
  }
  void report_(const Bytes &values) {
    Bytes message{0x85, this->thermostat_.sequence++, 0, 0x80};
    message.insert(message.end(), values.begin(), values.end());
    this->thermostat_.send(Content::CONTENT_APPLICATION, message, 0);
    this->run_(500);
  }

  FakeThermostat thermostat_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIPClimate> climate_;
  bool is_lost_{false};
};

TEST_F(ClimateTest, ReportsAndSetsTheTemperature) {
  this->pair_(this->thermostat_);
  EXPECT_FLOAT_EQ(this->climate_->current_temperature, 24.2f);
  EXPECT_FLOAT_EQ(this->climate_->current_humidity, 46);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 17);
  EXPECT_EQ(this->thermostat_.commands, 0);  // Nothing was set yet, so there is nothing to restore
  this->set_(21.5f);
  this->run_(500);
  EXPECT_EQ(this->thermostat_.target, 43);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 21.5f);
  this->run_(10000);
  EXPECT_EQ(this->thermostat_.commands, 1);
  // Only from 5 to 30 degrees, in steps of a half
  const std::pair<float, int> targets[] = {{4.0f, 10}, {5.5f, 11}, {40.0f, 60}, {29.5f, 59}, {21.2f, 42}, {21.3f, 43}};
  for (const auto &[wanted, sent] : targets) {
    this->set_(wanted);
    this->run_(3000);
    EXPECT_EQ(this->thermostat_.target, sent) << wanted;
  }
}

TEST_F(ClimateTest, OffersWhatTheThermostatCanDo) {
  const auto traits = this->climate_->get_traits();
  EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), 5);
  EXPECT_FLOAT_EQ(traits.get_visual_max_temperature(), 30);
  EXPECT_FLOAT_EQ(traits.get_visual_target_temperature_step(), 0.5f);
  EXPECT_FLOAT_EQ(traits.get_visual_current_temperature_step(), 0.1f);
  for (const uint32_t flag : {climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE, climate::CLIMATE_SUPPORTS_CURRENT_HUMIDITY,
                              climate::CLIMATE_SUPPORTS_ACTION})
    EXPECT_TRUE(traits.has_feature_flags(flag)) << flag;
  EXPECT_TRUE(traits.supports_mode(climate::CLIMATE_MODE_OFF));
  EXPECT_TRUE(traits.supports_mode(climate::CLIMATE_MODE_HEAT));
  EXPECT_TRUE(traits.supports_mode(climate::CLIMATE_MODE_COOL));
  EXPECT_FALSE(traits.supports_mode(climate::CLIMATE_MODE_AUTO));
}

TEST_F(ClimateTest, SendsTheRecordedCommands) {
  this->pair_(this->thermostat_);
  this->set_(21.5f);
  this->run_(2000);
  this->set_(climate::CLIMATE_MODE_OFF);
  this->run_(2000);
  this->set_(climate::CLIMATE_MODE_COOL);
  this->run_(2000);
  this->set_(climate::CLIMATE_MODE_HEAT);
  this->run_(2000);
  const Bytes manual{0x80, 1, 2, 43, 4, 0x40};
  const Bytes off{0x80, 1, 4, 0xC0};
  const Bytes cool{0x84, 1, 0, 0xC0};
  const Bytes heat{0x84, 1, 0, 0x80};
  EXPECT_EQ(this->thermostat_.received, (std::vector<Bytes>{manual, off, off, cool, manual, off, heat, manual}));
}

// Only what is published reaches Home Assistant and on_state
TEST_F(ClimateTest, PublishesEveryReport) {
  static int published;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  published = 0;
  this->climate_->add_on_state_callback([](climate::Climate & /*entity*/) { published++; });
  this->start_();
  this->run_(5000);
  EXPECT_FALSE(this->climate_->has_state());  // It is not paired yet, so Home Assistant shows no state
  this->pair_(this->thermostat_);
  EXPECT_TRUE(this->climate_->has_state());
  const int before = published;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(1000);
  EXPECT_EQ(published, before + 1);
}

TEST_F(ClimateTest, UnderstandsRecordedMessages) {
  this->pair_(this->thermostat_);
  this->report_({1, 1, 0, 0xDB, 0x33, 4, 1, 0x6E, 0x20, 0, 13, 1, 0, 13, 8, 1});
  EXPECT_FLOAT_EQ(this->climate_->current_temperature, 21.9f);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 23);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(this->climate_->action, climate::CLIMATE_ACTION_HEATING);
  this->report_({1, 1, 0, 0xE9, 0x2B, 4, 1, 0x6C, 0x80, 0, 13, 1, 1, 13, 8, 0});
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(this->climate_->action, climate::CLIMATE_ACTION_IDLE);
  this->report_({1, 1, 0, 0xE9, 0x2B, 4, 1, 0x6B, 0x60, 0, 13, 1, 1, 13, 8, 1});
  EXPECT_EQ(this->climate_->action, climate::CLIMATE_ACTION_COOLING);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 21.5f);
  this->report_({1, 1, 0, 0xE9, 0x2B, 4, 1, 0xC9, 0, 0, 13, 1, 0, 13, 8, 0});
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(this->climate_->action, climate::CLIMATE_ACTION_OFF);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 21.5f);
  EXPECT_EQ(this->thermostat_.commands, 0);
}

// As recorded. The report after a turn has a second flag, but replies do not.
TEST_F(ClimateTest, TurningTheDialDoesNotChangeTheMode) {
  this->pair_(this->thermostat_);
  this->set_(23.0f);
  this->run_(5000);
  this->thermostat_.target = 42;
  this->report_({1, 1, 0, 0xEB, 0x28, 4, 1, 0x6A, 0, 0, 13, 1, 2, 13, 8, 0});
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 21);
  this->report_({1, 1, 0, 0xEB, 0x28, 4, 1, 0x6A, 0, 0, 13, 1, 2, 13, 8, 2});
  EXPECT_EQ(this->climate_->action, climate::CLIMATE_ACTION_IDLE);
  this->set_(22.0f);
  this->run_(5000);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_FALSE(this->thermostat_.is_cooling);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_(5000);
  this->thermostat_.target = 54;
  this->report_({1, 1, 0, 0xED, 0x2A, 4, 1, 0x76, 0x60, 0, 13, 1, 3, 13, 8, 0});
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 27);
}

TEST_F(ClimateTest, SwitchesBetweenTheModes) {
  this->pair_(this->thermostat_);
  this->set_(22.0f);
  this->run_(1000);
  this->set_(climate::CLIMATE_MODE_COOL);
  this->run_(1000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 44);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_COOL);
  this->set_(climate::CLIMATE_MODE_OFF);
  this->run_(1000);
  EXPECT_EQ(this->thermostat_.mode, 0xC0);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_OFF);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 22);
  // Two commands, as it still cools
  this->set_(climate::CLIMATE_MODE_HEAT);
  this->run_(2000);
  EXPECT_FALSE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 44);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
  this->set_(climate::CLIMATE_MODE_OFF);
  this->run_(1000);
  this->set_(climate::CLIMATE_MODE_COOL);
  this->run_(2000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_COOL);
}

TEST_F(ClimateTest, StaysOffWhenTheTemperatureIsSet) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_OFF);
  this->run_(1000);
  this->set_(24.0f);
  this->run_(1000);
  EXPECT_EQ(this->thermostat_.mode, 0xC0);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 24);
  this->set_(climate::CLIMATE_MODE_HEAT);
  this->run_(1000);
  EXPECT_EQ(this->thermostat_.target, 48);
}

TEST_F(ClimateTest, SetsEverythingAgainAfterAPowerFailure) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 25);
  this->run_(3000);
  this->thermostat_.lose_power();
  this->run_(15000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 50);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  // The access point as well
  this->thermostat_.lose_power();
  this->restart_(1);
  this->run_(20000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 50);
}

TEST_F(ClimateTest, KeepsWhatIsSetAtTheThermostat) {
  this->pair_(this->thermostat_);
  this->set_(22.0f);
  this->run_(3000);
  this->thermostat_.target = 38;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(3000);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 19);
  this->thermostat_.lose_power();
  this->run_(15000);
  EXPECT_EQ(this->thermostat_.target, 38);
}

TEST_F(ClimateTest, KeepsAModeThatIsSetAtTheThermostat) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_(5000);
  this->thermostat_.is_cooling = false;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(5000);
  EXPECT_FALSE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
}

TEST_F(ClimateTest, StaysAtTheOldTemperatureIfTheCommandIsLost) {
  this->pair_(this->thermostat_);
  this->set_(22.0f);
  this->run_(3000);
  this->radio_.loss = 1;
  this->set_(25.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(5000);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 22);
  EXPECT_EQ(this->thermostat_.target, 44);
}

// The report is from before the commands arrive. The second one was made for the mode of that moment.
TEST_F(ClimateTest, TheLastModeCountsWhateverHappensInBetween) {
  this->pair_(this->thermostat_);
  this->set_(22.0f);
  this->run_(3000);
  for (const int lost : {0, 1, 2}) {
    for (uint32_t gap = 0; gap < 200; gap += 5) {
      this->radio_.lose_from_access_point = lost;
      this->set_(climate::CLIMATE_MODE_COOL);
      this->run_(120);
      this->set_(climate::CLIMATE_MODE_HEAT);
      this->run_(gap);
      if (this->thermostat_.send_again == 0)
        this->thermostat_.report(this->thermostat_.status());
      this->run_(100000);
      ASSERT_FALSE(this->thermostat_.is_cooling) << lost << " lost, " << gap << " ms";
      ASSERT_EQ(this->thermostat_.target, 44);
      ASSERT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
    }
  }
}

TEST_F(ClimateTest, TheLastOfManySettingsCounts) {
  this->pair_(this->thermostat_);
  std::mt19937 random{3};  // NOLINT(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed) reproducible
  this->add_entity_(this->device_.get(), this);
  int checked = 0;
  for (int run = 0; run < 150; run++) {
    this->is_lost_ = false;
    delay(5 * 60 * 1000);  // Otherwise the airtime would be used up
    this->radio_.loss = (run % 3) * 0.1;
    float target = this->climate_->target_temperature;
    climate::ClimateMode mode = this->climate_->mode;
    for (uint32_t i = 0; i < 4; i++) {
      if (random() % 2 == 0) {
        this->set_(target = 10 + random() % 30 / 2.0f);
      } else {
        const climate::ClimateMode modes[] = {climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT,
                                              climate::CLIMATE_MODE_COOL};
        this->set_(mode = modes[random() % 3]);
      }
      this->run_(random() % 400);
      if (random() % 3 == 0 && this->thermostat_.send_again == 0)
        this->thermostat_.report(this->thermostat_.status());
    }
    this->run_(20000);
    this->radio_.loss = 0;
    this->thermostat_.report(this->thermostat_.status());
    this->run_(3000);
    ASSERT_EQ(this->thermostat_.mode == 0xC0, this->climate_->mode == climate::CLIMATE_MODE_OFF) << run;
    if (this->is_lost_)
      continue;
    checked++;
    ASSERT_EQ(this->climate_->mode, mode) << run;
    ASSERT_FLOAT_EQ(this->climate_->target_temperature, target) << run;
    if (mode != climate::CLIMATE_MODE_OFF) {
      ASSERT_EQ(this->thermostat_.is_cooling, mode == climate::CLIMATE_MODE_COOL) << run;
      ASSERT_EQ(this->thermostat_.target, target * 2) << run;
    }
  }
  entities[0].pop_back();
  EXPECT_GT(checked, 100);
}

// Its three commands only count as one
TEST_F(ClimateTest, AChangeOfTheModeIsNotLimitedHalfway) {
  this->pair_(this->thermostat_);
  for (int i = 0; i < 9; i++) {
    this->set_(20.0f + i % 2);
    this->run_(500);
  }
  EXPECT_EQ(this->thermostat_.commands, 9);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_(1000);
  EXPECT_EQ(this->thermostat_.commands, 12);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 52);
  // The next one has to wait. Neither a report nor a failed question ends that.
  this->set_(climate::CLIMATE_MODE_HEAT, 21.0f);
  this->run_(1000);
  EXPECT_EQ(this->thermostat_.commands, 12);
  this->thermostat_.report(this->thermostat_.status());
  this->run_(1000);
  this->thermostat_.only_acknowledges = true;
  this->device_->request_status();
  this->run_(10000);
  this->thermostat_.only_acknowledges = false;
  this->run_(30000);
  EXPECT_EQ(this->thermostat_.commands, 15);
  EXPECT_FALSE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 42);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
}

TEST_F(ClimateTest, ATargetThatWaitsDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->thermostat_);
  for (const bool by_hand : {true, false}) {
    this->use_all_commands_();
    this->thermostat_.received.clear();
    this->set_(24.0f);
    this->run_(500);
    if (by_hand)
      this->thermostat_.target = 36;
    this->thermostat_.report(this->thermostat_.status());
    this->run_(60000);
    EXPECT_EQ(this->thermostat_.received.size(), by_hand ? 0u : 1u);
    EXPECT_EQ(this->thermostat_.target, by_hand ? 36 : 48);
    EXPECT_FLOAT_EQ(this->climate_->target_temperature, by_hand ? 18 : 24);
  }
}

// What it reports meanwhile must not get around the limit
TEST_F(ClimateTest, AReportDoesNotSendACommandThatWaits) {
  this->pair_(this->thermostat_);
  this->use_all_commands_();
  this->thermostat_.received.clear();
  this->set_(22.0f);
  this->run_(500);
  this->thermostat_.is_cooling = true;
  this->thermostat_.mode = 0;  // It follows its own program, so nobody set this
  this->thermostat_.report(this->thermostat_.status());
  this->run_(3000);
  EXPECT_TRUE(this->thermostat_.received.empty());
  this->run_(40000);
  EXPECT_FALSE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 44);
}

TEST_F(ClimateTest, ATargetThatWaitedIsGoneWhenSomeoneTurnsItOff) {
  this->pair_(this->thermostat_);
  this->use_all_commands_();
  this->set_(24.0f);
  this->run_(500);
  this->thermostat_.mode = 0xC0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(60000);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_OFF);
  this->set_(climate::CLIMATE_MODE_HEAT);
  this->run_(40000);
  EXPECT_EQ(this->thermostat_.target, 40);
}

TEST_F(ClimateTest, AModeThatWaitsDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->thermostat_);
  for (const int modes : {1, 2}) {
    for (const bool is_off : {false, true}) {
      this->use_all_commands_();
      this->thermostat_.received.clear();
      for (int i = 0; i < modes; i++) {
        this->set_(climate::CLIMATE_MODE_COOL, 26.0f + i);
        this->run_(500);
      }
      const uint8_t mode = is_off ? 0xC0 : 0x40;
      this->thermostat_.mode = mode;
      this->thermostat_.target = is_off ? 0 : 36;
      for (int i = 0; i < 2; i++) {  // Nothing of the change is left at the next one
        this->thermostat_.report(this->thermostat_.status());
        this->run_(60000);
      }
      EXPECT_TRUE(this->thermostat_.received.empty());
      EXPECT_EQ(this->thermostat_.mode, mode);
      EXPECT_FALSE(this->thermostat_.is_cooling);
      EXPECT_EQ(this->climate_->mode, is_off ? climate::CLIMATE_MODE_OFF : climate::CLIMATE_MODE_HEAT);
    }
  }
}

// The first command may have arrived, so it is not off by hand
TEST_F(ClimateTest, AChangeThatHasBegunGoesOnAfterNewerOnesHadToWait) {
  this->pair_(this->thermostat_);
  for (const int newer : {1, 2}) {
    for (const uint32_t wait : {0, 100, 200, 400, 2000}) {  // Until it reports that it is off
      SCOPED_TRACE(::testing::Message() << newer << " after " << wait);
      this->use_all_commands_(9);
      this->thermostat_.received.clear();
      this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
      this->run_until_([this] { return !this->thermostat_.received.empty(); });
      this->radio_.lose_from_device = 1;  // The answer
      for (int i = 1; i <= newer; i++)
        this->set_(climate::CLIMATE_MODE_COOL, 26.0f + i);
      this->run_(wait);
      ASSERT_EQ(this->thermostat_.mode, 0xC0);
      this->thermostat_.report(this->thermostat_.status());
      this->run_(60000);
      EXPECT_TRUE(this->thermostat_.is_cooling);
      EXPECT_EQ(this->thermostat_.mode, 0x40);
      EXPECT_EQ(this->thermostat_.target, 52 + 2 * newer);
    }
  }
}

// As from an automation that turns it off first. A report can then show this command while the change waits.
TEST_F(ClimateTest, ACommandBeforeAChangeIsNotByHand) {
  this->pair_(this->thermostat_);
  for (const bool is_off : {false, true}) {
    for (const int lost : {0, 1, 3}) {  // Answers
      for (const uint32_t gap : {0, 20, 40, 60, 80, 100, 300}) {
        for (const uint32_t wait : {0, 500, 3000}) {
          SCOPED_TRACE(::testing::Message() << is_off << " lost " << lost << " after " << gap << " and " << wait);
          this->use_all_commands_(9);
          if (is_off) {
            this->set_(climate::CLIMATE_MODE_OFF);
          } else {
            this->set_(23.0f);
          }
          this->radio_.lose_from_device = lost;
          this->run_(gap);
          this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
          this->run_(wait);
          this->thermostat_.report(this->thermostat_.status());  // Such as for another temperature
          this->run_(60000);
          EXPECT_TRUE(this->thermostat_.is_cooling);
          EXPECT_EQ(this->thermostat_.mode, 0x40);
          EXPECT_EQ(this->thermostat_.target, 52);
        }
      }
    }
  }
}

TEST_F(ClimateTest, ATargetBeforeATargetIsNotByHand) {
  this->pair_(this->thermostat_);
  for (const int lost : {0, 1, 3}) {  // Answers
    for (const uint32_t gap : {0, 20, 40, 60, 80, 100, 300}) {
      for (const uint32_t wait : {0, 500, 3000}) {
        SCOPED_TRACE(::testing::Message() << "lost " << lost << " after " << gap << " and " << wait);
        this->use_all_commands_(9);
        this->set_(23.0f);
        this->radio_.lose_from_device = lost;
        this->run_(gap);
        this->set_(24.0f);
        this->run_(wait);
        this->thermostat_.report(this->thermostat_.status());
        this->run_(60000);
        EXPECT_EQ(this->thermostat_.target, 48);
      }
    }
  }
}

// The second setting came before the first one was confirmed
TEST_F(ClimateTest, ASettingThatWaitsAfterAQuickOneDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->thermostat_);
  for (const bool cools : {false, true}) {
    for (const uint32_t gap : {5, 20, 40, 60, 80, 100, 300}) {
      SCOPED_TRACE(::testing::Message() << cools << " after " << gap);
      this->use_all_commands_(9);
      this->set_(23.0f);
      this->run_(gap);
      this->set_(cools ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT, 26.0f);
      this->run_(5000);
      EXPECT_EQ(this->thermostat_.target, 46);
      this->thermostat_.target = 36;
      this->thermostat_.report(this->thermostat_.status());
      this->run_(60000);
      EXPECT_EQ(this->thermostat_.target, 36);
      EXPECT_FALSE(this->thermostat_.is_cooling);
    }
  }
}

// It followed its own program after a power failure
TEST_F(ClimateTest, ASettingThatTheHubWantsToRestoreDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->thermostat_);
  for (const bool cools : {false, true}) {
    SCOPED_TRACE(cools);
    this->use_all_commands_(10, cools ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT, cools ? 26.0f : 20.0f);
    this->thermostat_.lose_setting();
    this->thermostat_.report(this->thermostat_.status());
    this->run_(3000);
    this->thermostat_.mode = 0x40;
    this->thermostat_.target = 36;
    this->thermostat_.report(this->thermostat_.status());
    this->run_(90000);
    EXPECT_EQ(this->thermostat_.target, 36);
    EXPECT_FALSE(this->thermostat_.is_cooling);
  }
}

// The hub sets it again when it follows its own program. A report can show that while a newer setting waits.
TEST_F(ClimateTest, ASettingThatTheHubRestoredIsNotByHand) {
  this->pair_(this->thermostat_);
  for (const bool cools : {true, false}) {
    for (const int lost : {0, 1, 3}) {  // Answers
      for (const uint32_t gap : {1, 20, 60, 100, 300}) {
        SCOPED_TRACE(::testing::Message() << cools << " lost " << lost << " after " << gap);
        this->use_all_commands_(9);
        this->thermostat_.received.clear();
        this->thermostat_.lose_setting();
        this->thermostat_.report(this->thermostat_.status());
        this->run_until_([this] { return !this->thermostat_.received.empty(); });
        this->radio_.lose_from_device = lost;
        this->run_(gap);
        this->set_(cools ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT, cools ? 26.0f : 25.0f);
        this->run_(300);
        this->radio_.lose_from_device = 0;
        this->thermostat_.report(this->thermostat_.status());
        this->run_(90000);
        EXPECT_EQ(this->thermostat_.is_cooling, cools);
        EXPECT_EQ(this->thermostat_.target, cools ? 52 : 50);
      }
    }
  }
}

// The hub gave up, but the target arrived
TEST_F(ClimateTest, ATargetWhoseAnswersWereLostIsNotByHand) {
  this->pair_(this->thermostat_);
  for (const bool cools : {true, false}) {
    for (const uint32_t outage : {6000, 12000, 20000}) {
      SCOPED_TRACE(::testing::Message() << cools << " after " << outage);
      this->use_all_commands_(9);
      this->thermostat_.received.clear();
      this->set_(23.0f);
      this->run_until_([this] { return !this->thermostat_.received.empty(); });
      this->radio_.loss = 1;
      this->run_(outage);
      this->set_(cools ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT, cools ? 26.0f : 25.0f);
      this->run_(100);
      this->radio_.loss = 0;
      this->thermostat_.report(this->thermostat_.status());
      this->run_(120000);
      EXPECT_EQ(this->thermostat_.is_cooling, cools);
      EXPECT_EQ(this->thermostat_.target, cools ? 52 : 50);
    }
  }
}

// It is off halfway then, and the command to go back may have to wait
TEST_F(ClimateTest, DoesNotHeatToTheTargetForCoolingIfSomeoneTurnsItOnAfterAFailedChange) {
  this->pair_(this->thermostat_);
  for (const bool refuses : {false, true}) {
    SCOPED_TRACE(refuses);
    this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
    this->use_all_commands_(10, climate::CLIMATE_MODE_COOL, 27.0f);
    this->run_(30000);  // One is free again
    this->thermostat_.received.clear();
    this->set_(climate::CLIMATE_MODE_HEAT, 20.0f);
    this->run_until_([this] { return this->thermostat_.received.size() == 2; }, 60000);
    this->thermostat_.refuses = refuses;
    this->thermostat_.ignored = refuses ? 0 : 100;
    this->run_(4000);
    this->thermostat_.refuses = false;
    this->thermostat_.ignored = 0;
    ASSERT_EQ(this->thermostat_.mode, 0xC0);
    this->thermostat_.report(this->thermostat_.status());  // So the hub wants to go back
    this->run_(1000);
    ASSERT_EQ(this->thermostat_.mode, 0xC0);
    this->thermostat_.mode = 0x40;
    this->thermostat_.report(this->thermostat_.status());
    this->run_(2 * 60 * 1000);
    EXPECT_TRUE(this->is_right_());
  }
}

// The thermostat missed the answer to its report, and sends it again after a newer command
TEST_F(ClimateTest, AnOldReportIsNotByHand) {
  this->pair_(this->thermostat_);
  Bytes old{0x85, 77};
  const Bytes status = this->thermostat_.status();
  old.insert(old.end(), status.begin(), status.end());
  old[11] = 0x40 | 40;
  this->set_(20.0f);
  this->run_(500);
  this->thermostat_.send(Content::CONTENT_APPLICATION, old, 0);
  this->run_(500);
  for (int i = 0; i < 9; i++) {
    this->set_(20.5f + i % 2);
    this->run_(500);
  }
  this->set_(24.0f);
  this->run_(500);
  this->thermostat_.send(Content::CONTENT_APPLICATION, old, 0);
  this->run_(60000);
  EXPECT_EQ(this->thermostat_.target, 48);
}

// A new mode and its target are two commands. With only the first, it would heat to the target for cooling.
TEST_F(ClimateTest, NeverHeatsToTheTargetForCoolingIfAnAnswerIsLost) {
  this->pair_(this->thermostat_);
  for (uint32_t gap = 250; gap <= 6000; gap += 250) {
    delay(20 * 60 * 1000);
    this->change_to_heating_();
    this->radio_.loss = 1;
    this->run_(gap);
    this->radio_.loss = 0;
    this->run_(30000);
    this->thermostat_.report(this->thermostat_.status());
    this->run_(5000);
    EXPECT_TRUE(this->thermostat_.is_cooling || this->thermostat_.target == 40) << gap;
  }
}

TEST_F(ClimateTest, NeverHeatsToTheTargetForCoolingIfANewerOneIsLost) {
  this->pair_(this->thermostat_);
  this->change_to_heating_();
  this->set_(21.0f);
  this->radio_.loss = 1;
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(60000);
  EXPECT_TRUE(this->thermostat_.is_cooling || this->thermostat_.target == 42);
}

// Only the first of the two commands arrives
TEST_F(ClimateTest, NeverCoolsToTheTargetOfItsOwnProgram) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_until_([this] { return this->thermostat_.is_cooling; });
  this->return_after_an_outage_();
  EXPECT_TRUE(!this->thermostat_.is_cooling || this->thermostat_.target == 52);
}

TEST_F(ClimateTest, NeverHeatsToATargetForCoolingThatWasJustSet) {
  this->pair_(this->thermostat_);
  for (const uint32_t gap : {0, 60}) {  // Before and after the answer to the first command
    this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
    this->run_(5000);
    this->set_(25.0f);
    this->run_until_([this] { return this->thermostat_.target == 50; });
    this->set_(climate::CLIMATE_MODE_HEAT, 20.0f);
    this->run_until_([this] { return !this->thermostat_.is_cooling; });
    this->run_(gap);
    this->return_after_an_outage_();
    EXPECT_TRUE(this->thermostat_.is_cooling || this->thermostat_.target == 40) << gap;
    delay(7 * 60 * 1000);  // Until no command has to wait
  }
}

// Someone turns the wheel just before the new mode arrives
TEST_F(ClimateTest, NeverHeatsToATargetForCoolingThatWasJustSetByHand) {
  this->pair_(this->thermostat_);
  for (const bool is_reported : {true, false}) {
    this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
    this->run_(5000);
    this->radio_.lose_from_access_point = 1;
    this->set_(climate::CLIMATE_MODE_HEAT, 20.0f);
    this->run_(100);
    this->thermostat_.target = 54;
    if (is_reported)
      this->thermostat_.report(this->thermostat_.status());
    this->run_until_([this] { return !this->thermostat_.is_cooling; });
    if (!is_reported)
      this->run_(60);  // The answer to the first command shows it
    this->return_after_an_outage_();
    EXPECT_TRUE(this->thermostat_.is_cooling || this->thermostat_.target == 40) << is_reported;
  }
}

// It starts with heating, which the hub does not know yet
TEST_F(ClimateTest, NeverHeatsToATargetForCoolingAfterAPowerFailure) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
  this->run_(5000);
  this->thermostat_.lose_setting();
  this->thermostat_.knows_counter = false;
  this->set_(27.0f);
  this->run_until_([this] { return this->thermostat_.target == 54; });
  ASSERT_FALSE(this->thermostat_.is_cooling);
  this->return_after_an_outage_();
  EXPECT_TRUE(this->thermostat_.is_cooling);
}

TEST_F(ClimateTest, RemembersALostSettingUntilTheThermostatHasTheOldOneAgain) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
  this->run_(5000);
  this->radio_.loss = 1;
  this->set_(26.0f);  // An earlier lost one does not matter
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.lose_setting();
  this->set_(27.0f);
  this->run_until_([this] { return this->thermostat_.target == 54; });
  ASSERT_FALSE(this->thermostat_.is_cooling);
  this->radio_.loss = 1;
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.ignored = 4;  // The first try to return to the old one fails too
  this->thermostat_.report(this->thermostat_.status());
  this->run_(30000);
  this->thermostat_.ignored = 0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(30000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 56);
}

// It must not look like the rest of the change, or of a setting that was lost
TEST_F(ClimateTest, KeepsWhatIsSetAtTheThermostatAfterAChangeOfTheMode) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
  this->run_(5000);
  this->thermostat_.mode = 0xC0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(10000);
  EXPECT_EQ(this->thermostat_.mode, 0xC0);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_OFF);

  this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
  this->run_(5000);
  this->radio_.loss = 1;
  this->set_(26.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(5000);
  this->thermostat_.is_cooling = false;
  this->thermostat_.target = 52;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(10000);
  EXPECT_FALSE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 52);
}

// It would start automations
TEST_F(ClimateTest, DoesNotShowThatItIsOffDuringAChange) {
  static bool was_off;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  was_off = false;
  this->climate_->add_on_state_callback(
      [](climate::Climate &entity) { was_off |= entity.mode == climate::CLIMATE_MODE_OFF; });
  // Its own report can come at any moment
  for (int gap = 0; gap < 600; gap += 10) {
    delay(10 * 60 * 1000);
    const climate::ClimateMode mode = gap % 20 == 0 ? climate::CLIMATE_MODE_COOL : climate::CLIMATE_MODE_HEAT;
    this->set_(mode);
    this->run_until_([this] { return this->thermostat_.mode == 0xC0; });
    this->run_(gap);
    if (this->thermostat_.send_again == 0)
      this->thermostat_.report(this->thermostat_.status());
    this->run_(5000);
    EXPECT_EQ(this->climate_->mode, mode) << gap;
    EXPECT_FALSE(was_off) << gap;
  }
}

// It says that the thermostat is off, but the command has turned it on since
TEST_F(ClimateTest, AReportFromBeforeACommandDoesNotShowItsResult) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_OFF);
  this->run_(5000);
  this->set_(climate::CLIMATE_MODE_HEAT, 18.0f);
  this->radio_.lose_from_device = 1000;
  this->run_until_([this] { return this->thermostat_.target == 36; });
  this->run_(50);
  this->radio_.lose_from_device = 0;
  this->thermostat_.send(
      Content::CONTENT_APPLICATION,
      {0x85, this->thermostat_.sequence++, 0, 0x80, 1, 1, 0, 0xF2, 0x2E, 4, 1, 0xC9, 0, 0, 13, 1, 0, 13, 8, 0}, 0);
  this->run_(50);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  for (int ms = 0; ms < 5000; ms++) {
    this->run_(1);
    ASSERT_TRUE(this->is_right_()) << ms;
  }
  EXPECT_TRUE(this->thermostat_.is_cooling);
}

TEST_F(ClimateTest, NeverCoolsToTheTargetForHeatingAfterARestart) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->restart_();
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_until_([this] { return this->thermostat_.is_cooling; });
  this->return_after_an_outage_();
  EXPECT_TRUE(!this->thermostat_.is_cooling || this->thermostat_.target == 52);
}

TEST_F(ClimateTest, DoesNotSendTheTargetOfALostSettingLater) {
  this->pair_(this->thermostat_);
  this->change_to_heating_();
  this->run_until_([this] { return this->climate_->mode == climate::CLIMATE_MODE_HEAT; });
  this->set_(climate::CLIMATE_MODE_COOL, 27.0f);
  this->run_until_([this] { return this->thermostat_.is_cooling; });
  this->return_after_an_outage_();
  EXPECT_FALSE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 40);
}

TEST_F(ClimateTest, SendsTheTargetAfterARestartBetweenTheTwoCommands) {
  this->pair_(this->thermostat_);
  this->change_to_heating_();
  this->restart_(1);
  this->run_(30000);
  EXPECT_EQ(this->thermostat_.target, 40);
}

TEST_F(ClimateTest, KeepsAChangeByHandHoursAfterTheTargetWasLost) {
  this->pair_(this->thermostat_);
  this->change_to_heating_();
  this->run_(60);
  this->radio_.loss = 1;
  this->run_(30000);
  delay(12 * 60 * 60 * 1000);
  this->thermostat_.target = 46;
  this->thermostat_.mode = 0x40;
  this->radio_.loss = 0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(30000);
  EXPECT_EQ(this->thermostat_.target, 46);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 23);
}

TEST_F(ClimateTest, StillCoolsAfterAStatusWithoutThat) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL);
  this->run_(5000);
  this->report_({1, 1, 0, 0xF2, 0x2E, 4, 1, 0x74, 0x60, 0});
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_COOL);
  this->thermostat_.lose_power();
  this->run_(20000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
}

// Whatever is lost, and whenever the board restarts
TEST_F(ClimateTest, NeverHasTheTargetOfTheOtherMode) {
  this->pair_(this->thermostat_);
  std::mt19937 random{5};  // NOLINT(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed) reproducible
  int changes = 0;
  for (int run = 0; run < 1500; run++) {
    delay(10 * 60 * 1000);  // Otherwise the airtime would be used up
    const bool was_cooling = this->thermostat_.is_cooling;
    for (uint32_t i = 0; i < 3; i++) {
      this->radio_.loss = random() % 4 * 0.3;
      switch (random() % 6) {
        case 0:
          this->restart_(random() % 300);
          break;
        case 1:
          this->set_(climate::CLIMATE_MODE_OFF);
          break;
        case 2:
          this->thermostat_.target += random() % 2;  // By hand
          break;
        default:
          this->set_any_(random());
      }
      for (uint32_t ms = random() % 1500; ms > 0; ms--) {
        this->run_(1);
        ASSERT_TRUE(this->is_right_()) << run;
      }
    }
    this->recover_();
    ASSERT_TRUE(this->is_right_()) << run;
    ASSERT_EQ(this->climate_->mode == climate::CLIMATE_MODE_OFF, this->thermostat_.mode == 0xC0) << run;
    changes += was_cooling != this->thermostat_.is_cooling;
  }
  EXPECT_GT(changes, 300);
}

// It starts with heating again, which the hub does not know when it sends the target
TEST_F(ClimateTest, DoesNotKeepTheTargetOfTheOtherModeAfterAPowerFailure) {
  this->pair_(this->thermostat_);
  std::mt19937 random{6};  // NOLINT(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed) reproducible
  for (int run = 0; run < 1500; run++) {
    delay(10 * 60 * 1000);
    this->set_any_(random());
    this->run_(5000);
    this->radio_.loss = random() % 4 * 0.3;
    this->thermostat_.lose_power();
    this->run_(random() % 3000);
    this->set_any_(random());
    this->run_(random() % 1500);
    this->radio_.loss = random() % 4 * 0.3;
    this->run_(random() % 1500);
    this->recover_();
    ASSERT_TRUE(this->is_right_()) << run;
    ASSERT_EQ(this->thermostat_.mode, 0x40) << run;
  }
}

// The thermostat reports nothing by itself
TEST_F(ClimateTest, ShowsASettingWhoseAnswersWereLost) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->radio_.lose_from_device = 1000;
  this->set_(25.0f);
  this->run_(8000);
  this->radio_.lose_from_device = 0;
  this->thermostat_.send_again = 0;
  ASSERT_EQ(this->thermostat_.target, 50);
  ASSERT_FLOAT_EQ(this->climate_->target_temperature, 20);
  this->run_(30000);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 25);
  EXPECT_EQ(this->thermostat_.target, 50);
}

TEST_F(ClimateTest, ReturnsFromAnInterruptedChangeByItself) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  for (const uint32_t outage : {5000, 40000, 60 * 60 * 1000}) {
    this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
    this->run_until_([this] { return this->thermostat_.mode == 0xC0; });
    this->radio_.loss = 1;
    for (uint32_t ms = 0; ms < outage; ms += 5000) {
      this->run_(4000);
      delay(1000);
    }
    EXPECT_EQ(this->thermostat_.mode, 0xC0) << outage;
    this->radio_.loss = 0;
    this->thermostat_.send_again = 0;  // It gives up after some seconds
    delay(15 * 60 * 1000);
    this->run_(10000);
    EXPECT_EQ(this->thermostat_.mode, 0x40) << outage;
    EXPECT_FALSE(this->thermostat_.is_cooling) << outage;
    EXPECT_EQ(this->thermostat_.target, 40) << outage;
    EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT) << outage;
  }
}

TEST_F(ClimateTest, KnowsTheStateSoonAfterAStartWithoutReception) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->radio_.loss = 1;
  this->restart_();
  this->run_(30000);
  EXPECT_FALSE(this->climate_->has_state());
  this->radio_.loss = 0;
  this->run_(60000);
  EXPECT_TRUE(this->climate_->has_state());
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 20);
}

// Only a few frames in an hour, and none if there is nothing to find out
TEST_F(ClimateTest, DoesNotAskTooOften) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  size_t sent = this->radio_.sent.size();
  for (int i = 0; i < 60; i++) {
    delay(55000);
    this->run_(5000);
  }
  EXPECT_EQ(this->radio_.sent.size(), sent);
  this->radio_.loss = 1;
  this->set_(25.0f);
  for (int i = 0; i < 180; i++) {
    if (i == 120)
      sent = this->radio_.sent.size();
    delay(50000);
    this->run_(10000);
  }
  EXPECT_LE(this->radio_.sent.size() - sent, 40u);
}

TEST_F(ClimateTest, DoesNotAskMoreOftenIfAnAutomationRepeatsASetting) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->radio_.loss = 1;
  const size_t sent = this->radio_.sent.size();
  for (int i = 0; i < 60; i++) {
    if (i % 5 == 0)
      this->set_(25.0f);
    delay(50000);
    this->run_(10000);
  }
  EXPECT_LE(this->radio_.sent.size() - sent, 160u);
}

// Often, several are in the configuration before they are paired one after the other. The hub hears from them then.
TEST_F(ClimateTest, DoesNotAskAThermostatThatIsNotPairedYet) {
  this->start_();
  this->run_(10000);
  const size_t sent = this->radio_.sent.size();
  for (int i = 0; i < 60; i++) {
    delay(50000);
    this->run_(10000);
  }
  EXPECT_EQ(this->radio_.sent.size(), sent);
  this->pair_(this->thermostat_);
  EXPECT_TRUE(this->climate_->has_state());
}

// It says that it is off, but someone has turned it on since
TEST_F(ClimateTest, AnOldReportAfterALostCommandDoesNotShowThatItIsOff) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_until_([this] { return this->thermostat_.is_cooling; });
  Bytes report = this->thermostat_.status();
  report.insert(report.begin(), {0x85, this->thermostat_.sequence++});
  this->radio_.waiting.clear();  // The answer is lost
  this->radio_.loss = 1;
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.mode = 0x40;
  this->thermostat_.target = 54;
  this->thermostat_.received.clear();
  const int requests = this->thermostat_.counter_requests;
  this->thermostat_.send(Content::CONTENT_APPLICATION, report, 0);
  this->run_until_([this, requests] { return this->thermostat_.counter_requests > requests; });
  this->thermostat_.send(Content::CONTENT_APPLICATION, report, this->radio_.now + 80);
  this->run_until_([this] { return !this->thermostat_.received.empty(); });
  EXPECT_EQ(this->thermostat_.received.front(), (Bytes{0x80, 1, 4, 0xC0}));
}

TEST_F(ClimateTest, ANewSettingHasAllItsAttemptsAlsoWhileAnotherOneFails) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(3000);
  this->radio_.lose_from_access_point = 4;
  this->set_(21.0f);
  this->run_(100);
  this->set_(22.0f);
  this->thermostat_.ignored = 1;
  this->run_(10000);
  EXPECT_EQ(this->thermostat_.ignored, 0);
  EXPECT_EQ(this->thermostat_.target, 44);
}

TEST_F(ClimateTest, SendsAnIgnoredSettingAgain) {
  this->pair_(this->thermostat_);
  this->thermostat_.ignored = 1;
  this->set_(23.0f);
  this->run_(5000);
  EXPECT_EQ(this->thermostat_.target, 46);
  EXPECT_EQ(this->thermostat_.commands, 2);
  this->thermostat_.ignored = 1000;
  this->set_(25.0f);
  this->run_(60000);
  EXPECT_EQ(this->thermostat_.commands, 4);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 23);
}

TEST_F(ClimateTest, SendsNothingIfTheCallIsNotValid) {
  this->pair_(this->thermostat_);
  this->run_(1000);
  const int commands = this->thermostat_.commands;
  this->set_(NAN);
  this->set_(climate::CLIMATE_MODE_DRY);
  this->run_(5000);
  EXPECT_EQ(this->thermostat_.commands, commands);
}

// Its own program has the wanted temperature by chance, but would change it again
TEST_F(ClimateTest, ItsOwnProgramIsNoConfirmation) {
  this->pair_(this->thermostat_);
  this->thermostat_.ignored = 1;
  this->set_(17.0f);
  this->run_(5000);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
}

// The target is the same as in its own program
TEST_F(ClimateTest, CoolsAgainAfterAPowerFailure) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL);
  this->run_(2000);
  this->set_(17.0f);
  this->run_(2000);
  this->thermostat_.lose_power();
  this->thermostat_.commands = 0;
  this->run_(10000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.commands, 3);
}

TEST_F(ClimateTest, SendsSettingsAlsoWhenACommandIsIgnored) {
  this->pair_(this->thermostat_);
  Setting valve_type{this->device_.get(), 8, 1, 25, 1};
  this->thermostat_.ignored = 2;
  this->set_(22.0f);
  valve_type.set(1);
  this->run_(20000);
  EXPECT_EQ((this->thermostat_.memory[{8, 1, 25}]), 1);
}

TEST_F(ClimateTest, ReadsNegativeTemperatures) {
  this->pair_(this->thermostat_);
  this->report_({1, 1, 0xFF, 0xF1, 0x2E, 4, 1, 0x6E, 0, 0, 13, 1, 0, 13, 8, 0});
  EXPECT_FLOAT_EQ(this->climate_->current_temperature, -1.5f);
}

TEST_F(ClimateTest, GoesOnAfterAnIncompleteAnswer) {
  this->pair_(this->thermostat_);
  this->thermostat_.only_confirms = true;
  this->set_(22.0f);
  this->run_(3000);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 22);
  this->thermostat_.target = 38;
  this->report_({1, 1, 0, 0xF2, 0x2E});  // Nothing else
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 22);
  this->report_({4, 1, 0x66, 0, 0});
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 22);
  this->thermostat_.report(this->thermostat_.status());
  this->run_(1000);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 19);
  this->thermostat_.lose_power();
  this->run_(15000);
  EXPECT_EQ(this->thermostat_.target, 38);
}

TEST_F(ClimateTest, WorksWithoutCoolingAndAnOutput) {
  this->thermostat_.only_heats = true;
  this->pair_(this->thermostat_);
  this->set_(22.0f);
  this->run_(3000);
  EXPECT_EQ(this->thermostat_.target, 44);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 22);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(this->climate_->action, climate::CLIMATE_ACTION_IDLE);
}

TEST_F(ClimateTest, KeepsWhatIsSetAtTheThermostatAfterALostCommand) {
  this->pair_(this->thermostat_);
  this->radio_.loss = 1;
  this->set_(25.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.mode = 0x40;
  this->thermostat_.target = 38;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(5000);
  this->thermostat_.lose_power();
  this->run_(15000);
  EXPECT_EQ(this->thermostat_.target, 38);
}

TEST_F(ClimateTest, DoesNotSendALostSettingLater) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(3000);
  this->radio_.loss = 1;
  this->set_(28.0f);
  this->run_(30000);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 20);
  this->radio_.loss = 0;
  this->set_(climate::CLIMATE_MODE_HEAT);
  this->run_(3000);
  EXPECT_EQ(this->thermostat_.target, 40);
  this->thermostat_.lose_power();
  this->run_(15000);
  EXPECT_EQ(this->thermostat_.target, 40);
}

// Some answers have a second part, which says nothing about the command
TEST_F(ClimateTest, SendsAnIgnoredSettingAgainAfterAnAnswerWithTwoParts) {
  this->pair_(this->thermostat_);
  this->thermostat_.ignored = 1;
  this->set_(23.0f);
  this->run_until_([this] { return this->thermostat_.commands != 0; });
  this->run_(100);
  this->thermostat_.send(Content::CONTENT_APPLICATION,
                         {0x05, this->thermostat_.last_number, 0x22, 0x80, 2, 8, 0, 9, 0, 10, 0}, 0);
  this->run_(5000);
  EXPECT_EQ(this->thermostat_.target, 46);
  EXPECT_EQ(this->thermostat_.commands, 2);
}

// Its own program must not become the setting, whatever is lost on the way
TEST_F(ClimateTest, ReturnsToTheSettingAfterAPowerFailureWithBadReception) {
  this->pair_(this->thermostat_);
  int restored = 0;
  for (int run = 0; run < 200; run++) {
    delay(10 * 60 * 1000);  // Otherwise the airtime would be used up
    const climate::ClimateMode mode = run % 2 == 0 ? climate::CLIMATE_MODE_OFF : climate::CLIMATE_MODE_COOL;
    this->set_(mode, 25);
    this->run_(5000);
    ASSERT_EQ(this->climate_->mode, mode) << run;
    if (run % 3 == 0) {
      this->thermostat_.ignored = 2;
    } else {
      this->radio_.loss = 0.3;
    }
    this->thermostat_.lose_power();
    this->run_(30000);
    this->radio_.loss = 0;
    for (int report = 0; report < 3; report++) {
      this->thermostat_.report(this->thermostat_.status());
      this->run_(10000);
    }
    ASSERT_EQ(this->climate_->mode, mode) << run;
    ASSERT_EQ(this->thermostat_.mode == 0xC0, mode == climate::CLIMATE_MODE_OFF) << run;
    if (mode == climate::CLIMATE_MODE_COOL) {
      ASSERT_TRUE(this->thermostat_.is_cooling) << run;
      ASSERT_EQ(this->thermostat_.target, 50) << run;
    }
    restored++;
  }
  EXPECT_EQ(restored, 200);
}

// It would look as if someone had changed it at the thermostat
TEST_F(ClimateTest, AReportDoesNotReplaceASettingThatHasToWait) {
  this->pair_(this->thermostat_);
  for (const bool is_report : {true, false}) {
    this->set_(climate::CLIMATE_MODE_HEAT);
    this->run_(10 * 60 * 1000);
    ASSERT_FALSE(this->thermostat_.is_cooling);
    for (int i = 0; i < 10; i++) {
      this->set_(20.0f + i / 2.0f);
      this->run_(i < 9 || is_report ? 500 : 20);  // Else the answer to the one before comes
    }
    this->set_(climate::CLIMATE_MODE_COOL);
    this->run_(1000);
    if (is_report)
      this->thermostat_.report(this->thermostat_.status());
    this->run_(100000);
    EXPECT_TRUE(this->thermostat_.is_cooling);
    EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_COOL);
  }
}

// Nothing was ever set at the thermostat, so there is nothing to return to
TEST_F(ClimateTest, DoesNotSendALostFirstSettingLater) {
  this->pair_(this->thermostat_);
  this->radio_.loss = 1;
  this->set_(28.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 17);
  this->run_(60 * 60 * 1000);
  this->thermostat_.report(this->thermostat_.status());
  this->run_(5000);
  EXPECT_NE(this->thermostat_.target, 56);
}

TEST_F(ClimateTest, DoesNotSendALostSettingLaterAfterARestart) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  // The thermostat has no power while the hub restarts
  this->radio_.loss = 1;
  this->restart_();
  this->run_(30000);
  this->set_(28.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  this->run_(60 * 60 * 1000);
  this->thermostat_.lose_power();
  this->run_(10000);
  EXPECT_EQ(this->thermostat_.target, 40);
}

TEST_F(ClimateTest, AnAutomationCanSetItBeforeTheSetup) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(15000);
  this->radio_.forget_listeners();
  this->hub_ = std::make_unique<HomematicIP>(&this->radio_, &this->clock_, ACCESS_POINT, NETWORK_KEY);
  entities[0].clear();
  this->device_ = std::make_unique<Device>(DEVICE, 397, 1);
  this->hub_->register_device(this->device_.get());
  this->climate_ = std::make_unique<HomematicIPClimate>(this->device_.get());
  this->add_entity_(this->device_.get(), this->climate_.get());
  this->set_(25.0f);  // on_boot
  this->start_();
  this->climate_->setup();
  const int before = this->thermostat_.commands;
  this->run_(15000);
  EXPECT_EQ(this->thermostat_.target, 50);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 25);
  EXPECT_EQ(this->thermostat_.commands - before, 2);  // Off first, as it could still cool
  this->thermostat_.lose_power();
  this->restart_(1);
  this->run_(20000);
  EXPECT_EQ(this->thermostat_.target, 50);
}

TEST_F(ClimateTest, ReturnsToTheOldModeIfTheNewOneIsLostHalfway) {
  this->pair_(this->thermostat_);
  this->change_to_heating_();
  this->run_(60);
  this->radio_.loss = 1;
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(60000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 56);
}

TEST_F(ClimateTest, DoesNotInsistWithAThermostatThatNeverObeys) {
  this->pair_(this->thermostat_);
  this->thermostat_.ignored = 1000000;
  this->set_(22.0f);
  this->run_(30000);
  const int before = this->thermostat_.commands;
  for (int i = 0; i < 20; i++) {
    this->thermostat_.report(this->thermostat_.status());
    this->run_(3 * 60 * 1000);
  }
  EXPECT_LE(this->thermostat_.commands - before, 0);
}

// Each of them can fail once, not only one of all
TEST_F(ClimateTest, EveryCommandOfAChangeIsSentAgain) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->thermostat_.ignored = 1;
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_until_([this] { return this->thermostat_.mode == 0xC0; });
  this->thermostat_.ignored = 1;
  this->run_(10000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 52);
}

// The entity shows 26 degrees, and only the mode is changed
TEST_F(ClimateTest, ANewModeKeepsTheShownTemperature) {
  this->thermostat_.target = 52;
  this->pair_(this->thermostat_);
  ASSERT_FLOAT_EQ(this->climate_->target_temperature, 26);
  this->set_(climate::CLIMATE_MODE_COOL);
  this->run_(5000);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 26);
}

TEST_F(ClimateTest, AFirstTemperatureKeepsTheModeOfItsProgram) {
  this->thermostat_.is_cooling = true;
  this->pair_(this->thermostat_);
  ASSERT_EQ(this->climate_->mode, climate::CLIMATE_MODE_COOL);
  this->set_(24.0f);
  this->run_(5000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 48);
}

// It reports no target then
TEST_F(ClimateTest, AThermostatThatWasOffGetsATarget) {
  this->thermostat_.mode = 0xC0;
  this->pair_(this->thermostat_);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_OFF);
  this->set_(climate::CLIMATE_MODE_HEAT);
  this->run_(5000);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 40);
}

// Else the house heats after a power failure
TEST_F(ClimateTest, StaysOffAfterAPowerFailureOfBoth) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_OFF, 24);
  this->run_(3000);
  this->thermostat_.lose_power();
  this->restart_(1);
  this->run_(20000);
  EXPECT_EQ(this->thermostat_.mode, 0xC0);
  EXPECT_EQ(this->climate_->mode, climate::CLIMATE_MODE_OFF);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 24);
}

// The hub saves that there is none, which must not look like a thermostat that is off
TEST_F(ClimateTest, ALostFirstSettingDoesNotTurnItOffAfterARestart) {
  this->pair_(this->thermostat_);
  this->radio_.loss = 1;
  this->set_(28.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  this->restart_();
  this->run_(20000);
  EXPECT_EQ(this->thermostat_.mode, 0);
  EXPECT_EQ(this->thermostat_.commands, 0);
}

TEST_F(ClimateTest, ReturnsToTheSettingBeforeALostOneAfterARestart) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->radio_.loss = 1;
  this->set_(28.0f);
  this->run_(30000);
  this->restart_();
  this->thermostat_.lose_power();
  this->radio_.loss = 0;
  this->run_(20000);
  EXPECT_EQ(this->thermostat_.target, 40);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
}

TEST_F(ClimateTest, KeepsWhatIsSetAtTheThermostatWhileTheHubHasNoPower) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(15000);
  this->thermostat_.target = 46;
  this->restart_(1);
  this->run_(10000);
  EXPECT_EQ(this->thermostat_.target, 46);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 23);
}

// Someone turns the wheel right after the setting was sent again
TEST_F(ClimateTest, KeepsWhatIsSetAtTheThermostatAfterAPowerFailure) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->thermostat_.lose_power();
  this->run_until_([this] { return this->thermostat_.mode == 0x40; });
  this->run_(500);
  this->thermostat_.target = 46;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(10000);
  EXPECT_EQ(this->thermostat_.target, 46);
  EXPECT_FLOAT_EQ(this->climate_->target_temperature, 23);
}

TEST_F(ClimateTest, SetsEverythingAgainAfterAReset) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 25);
  this->run_(3000);
  this->thermostat_.forget();
  this->thermostat_.lose_setting();
  this->pair_(this->thermostat_);
  this->run_(10000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 50);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
}

TEST_F(ClimateTest, DoesNotSendALostSettingLaterAfterANewMode) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_(5000);
  ASSERT_EQ(this->thermostat_.target, 52);
  this->radio_.loss = 1;
  this->set_(28.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.lose_power();
  this->run_(15000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 52);
}

TEST_F(ClimateTest, DoesNotSendALostModeLater) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->radio_.loss = 1;
  this->set_(climate::CLIMATE_MODE_COOL, 25);
  this->run_(30000);
  this->run_(60 * 60 * 1000);
  this->radio_.loss = 0;
  this->thermostat_.lose_power();
  this->run_(15000);
  EXPECT_FALSE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 40);
}

// The hub brings the setting back over "off", and must know that after a restart
TEST_F(ClimateTest, CoolsAgainAfterAPowerFailureIfTheHubRestartsMeanwhile) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_(5000);
  this->thermostat_.lose_power();
  this->run_until_([this] { return this->thermostat_.mode == 0xC0; });
  this->restart_(1);
  this->run_(10000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 52);
}

// There is nothing to return to
TEST_F(ClimateTest, AFirstSettingThatWasLostHalfwayCountsAfterARestart) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_until_([this] { return this->thermostat_.mode == 0xC0; });
  this->radio_.loss = 1;
  this->run_(30000);
  this->restart_(1);
  this->radio_.loss = 0;
  this->run_(10000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 52);
}

// Its own program has the same target
TEST_F(ClimateTest, DoesNotSendALostFirstModeLater) {
  this->pair_(this->thermostat_);
  for (const bool restarts : {false, true}) {
    this->radio_.loss = 1;
    this->set_(climate::CLIMATE_MODE_COOL);
    this->run_(30000);
    if (restarts)
      this->restart_(1);
    delay(60 * 60 * 1000);
    this->radio_.loss = 0;
    this->thermostat_.report(this->thermostat_.status());
    this->run_(5000);
    EXPECT_EQ(this->thermostat_.commands, 0) << restarts;
    // Neither when someone turns it off by hand
    this->thermostat_.mode = 0xC0;
    this->thermostat_.report(this->thermostat_.status());
    this->run_(5000);
    EXPECT_EQ(this->thermostat_.commands, 0) << restarts;
    this->thermostat_.lose_setting();
    host::host_preferences->reset();
    this->restart_();
    this->run_(5000);
  }
}

// It is cooling, and the hub never sent the target for that
TEST_F(ClimateTest, KeepsATargetThatWasSetAtTheThermostatInsteadOfALostOne) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_(5000);
  this->radio_.loss = 1;
  this->set_(climate::CLIMATE_MODE_HEAT, 22.0f);
  this->run_(30000);
  this->radio_.loss = 0;
  this->thermostat_.target = 44;
  this->thermostat_.report(this->thermostat_.status());
  this->run_(5000);
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 44);
}

// It was sent before the thermostat was turned off, but arrives after that
TEST_F(ClimateTest, AnOldReportDoesNotEndAChange) {
  this->pair_(this->thermostat_);
  this->set_(22.0f);
  this->run_(5000);
  this->set_(climate::CLIMATE_MODE_COOL);
  this->run_until_([this] { return this->thermostat_.mode == 0xC0; });
  this->radio_.waiting.clear();  // The answer is lost
  this->set_(climate::CLIMATE_MODE_HEAT);
  this->thermostat_.send(Content::CONTENT_APPLICATION,
                         {0x05, this->thermostat_.sequence++, 0, 0x80, 1, 1, 0, 0xF2, 0x2E, 4, 1, 0x6C, 0, 0}, 0);
  this->run_(60);
  this->return_after_an_outage_();
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 44);
}

// The hub thinks that it is off. It would cool to the target for heating if the connection is lost before the new one.
TEST_F(ClimateTest, TurnsItOffAlsoIfSomeoneTurnedItOnMeanwhile) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_OFF);
  this->run_(5000);
  this->thermostat_.mode = 0x40;
  this->thermostat_.target = 40;
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  for (int ms = 0; ms < 5000; ms++) {
    this->run_(1);
    ASSERT_TRUE(this->is_right_()) << ms;
  }
  EXPECT_EQ(this->thermostat_.target, 52);
}

// It may have lost its power as well, or someone changed the mode meanwhile
TEST_F(ClimateTest, NeverHeatsToATargetForCoolingAtTheStart) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_COOL, 28.0f);
  this->run_(15000);
  this->thermostat_.lose_setting();
  this->restart_(1);
  this->set_(27.0f);
  for (int ms = 0; ms < 5000; ms++) {
    this->run_(1);
    ASSERT_TRUE(this->is_right_()) << ms;
  }
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.target, 54);
}

// It says that the thermostat is off, but the last command has turned it on since
TEST_F(ClimateTest, AnOldReportThatItIsOffDoesNotShortenAChange) {
  this->pair_(this->thermostat_);
  this->set_(climate::CLIMATE_MODE_OFF);
  this->run_(5000);
  this->set_(climate::CLIMATE_MODE_HEAT, 18.0f);
  this->run_until_([this] { return this->thermostat_.target == 36; });
  this->radio_.waiting.clear();  // The answer is lost
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->thermostat_.send(Content::CONTENT_APPLICATION,
                         {0x05, this->thermostat_.sequence++, 0, 0x80, 1, 1, 0, 0xF2, 0x2E, 4, 1, 0xC9, 0, 0}, 0);
  for (int ms = 0; ms < 10000; ms++) {
    this->run_(1);
    ASSERT_TRUE(this->is_right_()) << ms;
  }
  EXPECT_EQ(this->thermostat_.target, 52);
}

TEST_F(ClimateTest, ItsOwnReportsDoNotStartAChangeAgain) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  const int before = this->thermostat_.commands;
  this->set_(climate::CLIMATE_MODE_COOL);
  for (int seen = before, i = 0; i < 100; i++) {
    this->run_(100);
    if (this->thermostat_.commands != seen && this->thermostat_.send_again == 0)
      this->thermostat_.report(this->thermostat_.status());
    seen = this->thermostat_.commands;
  }
  EXPECT_TRUE(this->thermostat_.is_cooling);
  EXPECT_EQ(this->thermostat_.commands - before, 3);
}

// It says that the thermostat heats, but the last command has changed that since
TEST_F(ClimateTest, AnOldReportDoesNotShowWhetherItCools) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_until_([this] { return this->thermostat_.is_cooling; });
  this->radio_.waiting.clear();  // The answer is lost
  this->thermostat_.send(
      Content::CONTENT_APPLICATION,
      {0x05, this->thermostat_.sequence++, 0, 0x80, 1, 1, 0, 0xF2, 0x2E, 4, 1, 0xC9, 0, 0, 13, 1, 0, 13, 8, 0}, 0);
  this->run_(60);
  this->set_(climate::CLIMATE_MODE_HEAT, 18.0f);
  for (int ms = 0; ms < 10000; ms++) {
    this->run_(1);
    ASSERT_TRUE(this->is_right_()) << ms;
  }
  EXPECT_EQ(this->thermostat_.target, 36);
}

// It sends its report again until it gets an answer, also after the connection was lost
TEST_F(ClimateTest, ARepeatedOldReportDoesNotEndALostChange) {
  this->pair_(this->thermostat_);
  this->set_(20.0f);
  this->run_(5000);
  Bytes report = this->thermostat_.status();
  report.insert(report.begin(), {0x85, this->thermostat_.sequence++});
  this->set_(climate::CLIMATE_MODE_COOL, 26.0f);
  this->run_until_([this] { return this->thermostat_.mode == 0xC0; });
  this->radio_.waiting.clear();  // The answer is lost
  this->radio_.loss = 1;
  this->run_(30000);
  this->radio_.loss = 0;
  const int requests = this->thermostat_.counter_requests;
  this->thermostat_.send(Content::CONTENT_APPLICATION, report, 0);
  this->run_until_([this, requests] { return this->thermostat_.counter_requests > requests; });
  this->thermostat_.send(Content::CONTENT_APPLICATION, report, this->radio_.now + 80);
  this->run_(30000);
  EXPECT_EQ(this->thermostat_.mode, 0x40);
  EXPECT_EQ(this->thermostat_.target, 40);
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
