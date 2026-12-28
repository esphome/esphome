#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/switch/homematicip_switch.h"
#include "esphome/components/logger/logger.h"

namespace esphome::homematicip::testing {

static constexpr uint32_t BOSCH_LIGHT_CONTROL = 355;
static constexpr uint32_t OTHER_TYPE = 288;
static constexpr uint8_t CHANNEL = 3;

struct FakeSwitch : public FakeDevice {
  explicit FakeSwitch(Radio &radio) : FakeDevice(radio, BOSCH_LIGHT_CONTROL) {}
  uint8_t state() const { return this->relay ? 0x42 : 0; }
  Bytes status() override { return {0x02, 0x80, 8, 3, this->state(), 4, this->state(), 5, 0, 6, 0}; }
  Bytes command(const Bytes &command, uint32_t /*now*/) override {
    EXPECT_TRUE(command == (Bytes{2, 4, 0}) || command == (Bytes{2, 4, 200}));
    if (this->ignored > 0) {
      this->ignored--;
    } else {
      this->relay = command[2] != 0;
    }
    return {0x01, 0x80, 4, 8, this->state()};
  }
  // Someone presses a button on the device, which it reports
  Bytes switch_by_hand(bool on) {
    this->relay = on;
    this->report();
    return to_packet(this->last);
  }

  bool relay{false};
  int ignored{0};
};

class HomematicIPTest : public AccessPointTest {
 public:
  // Sees what the switch gets. Only the size of the message is used later.
  bool on_status(const Status &status) {
    this->statuses_.push_back(status);
    return false;
  }

 protected:
  void create() override {
    this->radio_.devices = {&this->switch_};
    this->states_.clear();
    this->statuses_.clear();
    this->device_ = std::make_unique<Device>(DEVICE, BOSCH_LIGHT_CONTROL, CHANNEL);
    this->relay_ = this->make_relay_(this->device_.get());
    this->add_entity_(this->device_.get(), this);
    this->relay_->add_on_state_callback([this](bool state) { this->states_.push_back(state); });
  }
  template<size_t N = 0> std::unique_ptr<HomematicIPSwitch> make_relay_(Device *device) {
    this->hub_->register_device(device);
    auto relay = std::make_unique<HomematicIPSwitch>(device);
    this->add_entity_<N>(device, relay.get());
    return relay;
  }
  int lost_commands_() const {
    return std::ranges::count_if(
        this->statuses_, [](const Status &status) { return status.message.empty() && !status.command.empty(); });
  }
  // Before the answer, each status has the open command. After it, none has.
  void expect_one_answer_(uint8_t level) {
    const auto is_answer = [](const Status &status) { return status.is_answer && !status.command.empty(); };
    ASSERT_EQ(std::ranges::count_if(this->statuses_, is_answer), 1);
    const auto answer = std::ranges::find_if(this->statuses_, is_answer);
    EXPECT_NE(answer, this->statuses_.begin());
    EXPECT_EQ(answer->command[2], level);
    for (auto status = this->statuses_.begin(); status != this->statuses_.end(); ++status)
      EXPECT_EQ(status->command.empty(), status > answer);
  }
  void report_(const Bytes &status, uint32_t wait = 300) {
    Bytes message{0x05, this->switch_.sequence++};
    message.insert(message.end(), status.begin(), status.end());
    this->switch_.send(Content::CONTENT_APPLICATION, message, 0);
    this->run_(wait);
  }
  void pair_() { AccessPointTest::pair_(this->switch_); }

  FakeSwitch switch_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIPSwitch> relay_;
  std::unique_ptr<HomematicIPSwitch> other_relay_;
  std::vector<bool> states_;
  std::vector<Status> statuses_;
};

TEST_F(HomematicIPTest, PairsADeviceThatAsks) {
  this->pair_();
  EXPECT_EQ(this->switch_.network_key, NETWORK_KEY);
  EXPECT_EQ(this->switch_.address, DEVICE);
  EXPECT_EQ(this->switch_.access_point, ACCESS_POINT);
  EXPECT_GE(this->switch_.counter, 1800000000u);
  EXPECT_EQ(this->switch_.counter_requests, 1);
  EXPECT_EQ(this->switch_.repeated, 0);
  EXPECT_EQ(this->states_, std::vector<bool>{false});
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTest, SwitchesOnceAndPublishesWhenConfirmed) {
  this->pair_();
  this->relay_->control(true);
  EXPECT_FALSE(this->relay_->state);
  this->run_(500);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
  this->relay_->control(false);
  this->run_(6000);
  EXPECT_FALSE(this->switch_.relay);
  EXPECT_FALSE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST_F(HomematicIPTest, SendsALostFrameAgain) {
  this->pair_();
  for (const int lost : {1, 3}) {
    this->radio_.sent.clear();
    this->radio_.lose_from_access_point = lost;
    this->relay_->control(lost == 1);
    this->run_(2000);
    EXPECT_EQ(this->relay_->state, lost == 1);
    for (int i = 1; i <= lost; i++)
      EXPECT_EQ(this->radio_.sent[i], this->radio_.sent[0]);
  }
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST_F(HomematicIPTest, SwitchesWhenTheChannelIsFreeAgain) {
  this->pair_();
  this->radio_.jammed = true;
  this->relay_->control(true);
  this->run_(2000);
  this->radio_.jammed = false;
  this->run_(3000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
}

// The confirmation of the first command arrives after the second one was sent, which is lost
TEST_F(HomematicIPTest, ALateConfirmationDoesNotCountForAnotherCommand) {
  this->pair_();
  this->switch_.only_acknowledges = true;
  this->relay_->control(true);
  this->run_(60);
  const Bytes confirmation{0x05, this->switch_.last_number, 0x21, 0x80, 4, 8, 0x42};
  this->run_(2600);  // Until it is not expected any more
  this->switch_.only_acknowledges = false;
  this->relay_->control(false);
  this->radio_.lose_from_access_point = 1;
  this->run_(100);
  this->switch_.send(Content::CONTENT_APPLICATION, confirmation, 0);
  this->run_(5000);
  EXPECT_EQ(this->relay_->state, this->switch_.relay);
  EXPECT_FALSE(this->switch_.relay);
}

// As recorded: the answer to the first one was that the light is still on
TEST_F(HomematicIPTest, RepeatsACommandThatChangedNothing) {
  this->pair_();
  this->relay_->control(true);
  this->run_(1000);
  this->switch_.ignored = 1;
  this->relay_->control(false);
  this->run_(500);
  EXPECT_TRUE(this->relay_->state);
  this->run_(4000);
  EXPECT_FALSE(this->switch_.relay);
  EXPECT_FALSE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 3);
}

// The repeated command may not be the first one, which was on
TEST_F(HomematicIPTest, ANewCommandReplacesAnIgnoredOne) {
  this->pair_();
  this->switch_.ignored = 1;
  this->relay_->control(true);
  this->run_(60);
  this->relay_->control(false);
  this->run_(1000);  // Without waiting for the timeout
  EXPECT_EQ(this->switch_.commands, 2);
  this->run_(10000);
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_FALSE(this->switch_.relay);
  EXPECT_FALSE(this->relay_->state);
}

TEST_F(HomematicIPTest, ANewCommandDoesNotWaitForAnIgnoredOne) {
  this->pair_();
  this->relay_->control(true);
  this->run_(1000);
  this->switch_.ignored = 1;
  this->relay_->control(false);
  this->run_(500);
  EXPECT_TRUE(this->relay_->state);
  this->relay_->control(false);  // Someone tries again
  this->run_(500);
  EXPECT_FALSE(this->switch_.relay);
  this->run_(10000);
  EXPECT_EQ(this->switch_.commands, 3);
}

TEST_F(HomematicIPTest, GivesUpIfADeviceIgnoresEveryCommand) {
  this->pair_();
  this->statuses_.clear();
  this->switch_.ignored = 1000;
  this->relay_->control(true);
  this->run_(60000);
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_EQ(this->lost_commands_(), 1);
  // Later, this counts as switched by hand
  this->switch_.switch_by_hand(true);
  this->run_(1000);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
}

// The answers to its reports are successes, but not of the command
TEST_F(HomematicIPTest, GivesUpAlthoughTheDeviceReportsInBetween) {
  this->pair_();
  this->switch_.ignored = 100000;
  for (const uint32_t pause : {50, 100, 200, 400, 500, 1000}) {
    const int before = this->switch_.commands;
    this->relay_->control(true);
    for (int i = 0; i < 100; i++) {
      const int commands = this->switch_.commands;
      this->run_(500);
      if (this->switch_.commands == commands)
        continue;
      this->run_(pause);
      this->switch_.send(Content::CONTENT_APPLICATION, {0x85, this->switch_.sequence++, 0x02, 0x80, 8, 3, 0, 4, 0}, 0);
    }
    EXPECT_LE(this->switch_.commands - before, 2) << pause;
  }
}

// A shutter does this when it is told to measure how long it takes to move
TEST_F(HomematicIPTest, AsksForTheStateAfterAPlainConfirmation) {
  this->pair_();
  this->statuses_.clear();
  this->switch_.only_confirms = true;
  for (const bool on : {true, false}) {
    this->relay_->control(on);
    this->run_(1000);
    EXPECT_EQ(this->relay_->state, on);
  }
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_EQ(this->lost_commands_(), 0);
}

// Whichever of two entities sends the last command, neither takes it for a failure of its own
TEST_F(HomematicIPTest, TwoEntitiesCanControlOneDevice) {
  this->pair_();
  this->other_relay_ = std::make_unique<HomematicIPSwitch>(this->device_.get());
  this->add_entity_(this->device_.get(), this->other_relay_.get());
  for (uint32_t pause = 0; pause < 300; pause += 5) {
    const int commands = this->switch_.commands;
    this->relay_->control(true);
    this->run_(pause);
    this->other_relay_->control(false);
    this->run_(5000);
    EXPECT_FALSE(this->switch_.relay);
    EXPECT_FALSE(this->relay_->state);
    EXPECT_FALSE(this->other_relay_->state);
    EXPECT_LE(this->switch_.commands, commands + 2) << pause;
  }
  EXPECT_EQ(this->lost_commands_(), 0);
}

// As recorded, the command channel follows the relay, but another program in the device can use it
TEST_F(HomematicIPTest, TheChannelOfTheRelayCounts) {
  this->pair_();
  this->report_({0x02, 0x80, 8, 3, 0x42, 4, 0});
  EXPECT_TRUE(this->relay_->state);
  this->report_({0x02, 0x80, 8, 4, 0x42, 3, 0});
  EXPECT_FALSE(this->relay_->state);
  this->report_({0x02, 0x80, 8, 5, 0x42});  // Neither of the two
  this->report_({0x02, 0x80, 2, 3, 0x42});  // Of another type
  EXPECT_FALSE(this->relay_->state);
}

TEST_F(HomematicIPTest, OnlyTheLastCommandIsAnswered) {
  this->pair_();
  EXPECT_TRUE(this->statuses_.back().command.empty());
  this->statuses_.clear();
  this->radio_.lose_from_access_point = 2;
  this->relay_->control(true);
  this->run_(60);
  this->report_({0x02, 0x80, 8, 3, 0});  // From before the command arrives
  this->run_(1000);
  this->expect_one_answer_(200);
  // The first of two commands
  this->statuses_.clear();
  this->radio_.sent.clear();
  this->relay_->control(false);
  while (this->radio_.sent.empty())
    this->run_(1);
  this->relay_->control(true);
  this->run_(2000);
  this->expect_one_answer_(200);
}

TEST_F(HomematicIPTest, TellsOnceThatACommandIsLost) {
  this->pair_();
  this->statuses_.clear();
  this->radio_.loss = 1;
  this->relay_->control(true);
  this->run_(60000);
  EXPECT_EQ(this->lost_commands_(), 1);
  this->radio_.loss = 0;
  this->switch_.refuses = true;
  this->relay_->control(true);
  this->run_(3000);
  EXPECT_EQ(this->lost_commands_(), 2);
  // Not while another one is waiting
  this->relay_->control(true);
  this->run_(60);
  this->relay_->control(true);
  this->run_(3000);
  EXPECT_EQ(this->lost_commands_(), 3);
}

TEST_F(HomematicIPTest, TellsThatACommandIsDroppedWithoutACounter) {
  this->pair_();
  global_preferences->reset();
  this->clock_.timestamp = 0;
  this->restart_();
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_EQ(this->lost_commands_(), 1);
}

TEST_F(HomematicIPTest, ACommandDuringPairingFollowsAfterwards) {
  this->pair_();
  this->switch_.forget();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = this->radio_.now + 1;
  while (!this->switch_.paired)
    this->run_(1);
  this->relay_->control(true);
  this->run_(8000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
}

// Whether or not commands failed before
TEST_F(HomematicIPTest, NoCommandIsLostWhilePairing) {
  this->pair_();
  for (int before = 0; before < 2500; before += 100) {
    this->relay_->control(false);
    this->run_(60000);
    this->switch_.forget();
    this->hub_->pair(1, QR_CODE);
    this->switch_.next_request = 0;
    this->relay_->control(true);
    this->run_(before);
    this->switch_.next_request = this->radio_.now + 1;
    while (!this->switch_.paired)
      this->run_(1);
    this->relay_->control(true);
    this->run_(8000);
    EXPECT_TRUE(this->switch_.relay) << before << " ms after the first command";
  }
}

TEST_F(HomematicIPTest, AnAnswerToAnotherMessageDoesNotCount) {
  this->pair_();
  this->radio_.lose_from_access_point = 1;
  this->relay_->control(true);
  this->run_(60);
  this->switch_.send(Content::CONTENT_APPLICATION, {0x02, 0x77, 0}, 0);
  this->run_(100);
  EXPECT_FALSE(this->relay_->state);  // The command is still on its way
  this->run_(3000);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, TellsADeviceItsCounter) {
  this->pair_();
  this->switch_.send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0);
  const uint32_t counter = this->switch_.last.counter();
  this->radio_.sent.clear();
  this->run_(100);
  Frame reply;
  ASSERT_TRUE(reply.decode(this->radio_.sent[0]));
  ASSERT_FALSE(reply.is_acknowledgement());
  ASSERT_TRUE(reply.decrypt(NETWORK_KEY));
  EXPECT_EQ(reply.content(), Content::CONTENT_COUNTER);
  Bytes expected{0, 1, 0, 0, 0, 0};
  put_be32(&expected[2], counter);
  EXPECT_TRUE(std::ranges::equal(reply.payload(), expected));
}

TEST_F(HomematicIPTest, OnlyTheLastOfSeveralQuickCommandsCounts) {
  this->pair_();
  this->relay_->control(true);
  this->relay_->control(false);
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_EQ(this->switch_.commands, 1);
}

TEST_F(HomematicIPTest, RepliesWhenTheDeviceListens) {
  this->pair_();
  this->radio_.sent.clear();
  this->radio_.sent_at.clear();
  this->switch_.switch_by_hand(true);
  this->run_(1);
  const uint32_t end = this->radio_.busy_until;
  this->run_(100);
  ASSERT_FALSE(this->radio_.sent.empty());
  EXPECT_EQ(this->radio_.sent[0].size(), 6u);
  EXPECT_GE(this->radio_.sent_at[0] - end, 5u);
  EXPECT_LE(this->radio_.sent_at[0] - end, 13u);
}

struct SlowEntity {
  bool on_status(const Status & /*status*/) {
    delay(20);
    return false;
  }
};

// As when it logs a lot
TEST_F(HomematicIPTest, RepliesBeforeAnEntityTakesTooLong) {
  SlowEntity slow;
  this->add_entity_(this->device_.get(), &slow);
  this->pair_();
  this->radio_.sent.clear();
  this->radio_.sent_at.clear();
  this->switch_.switch_by_hand(true);
  this->run_(1);
  const uint32_t end = this->radio_.busy_until;
  this->run_(100);
  ASSERT_EQ(this->radio_.sent.size(), 1u);
  EXPECT_LE(this->radio_.sent_at[0] - end, 13u);
  EXPECT_TRUE(this->relay_->state);
}

TEST_F(HomematicIPTest, DoesNotReplyTooLate) {
  this->pair_();
  this->switch_.switch_by_hand(true);
  this->run_(1);
  this->radio_.jammed = true;
  this->run_(70);
  this->radio_.sent.clear();
  this->radio_.jammed = false;
  this->run_(10);
  for (const Bytes &packet : this->radio_.sent)
    EXPECT_NE(packet.size(), 6u);
}

// Other components can take longer than a device waits
TEST_F(HomematicIPTest, RepliesBeforeTheNextPassOfTheMainLoop) {
  this->pair_();
  this->radio_.sent.clear();
  this->switch_.switch_by_hand(true);
  for (int i = 0; i < 50; i++) {
    delay(1);
    this->radio_.now = millis();
    this->radio_.step();
  }
  EXPECT_EQ(this->radio_.sent.size(), 1u);
}

TEST_F(HomematicIPTest, WarnsWhenItCannotReply) {
  this->pair_();
  this->switch_.switch_by_hand(true);
  this->radio_.jammed = true;
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  this->run_(50);
  EXPECT_NE(::testing::internal::GetCapturedStdout().find("No reply sent in time"), std::string::npos);
  logger::global_logger->set_baud_rate(baud_rate);
}

TEST_F(HomematicIPTest, RecordedFramesSentAgainAreIgnored) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(500);
  this->switch_.switch_by_hand(false);
  this->run_(500);
  EXPECT_EQ(this->states_, (std::vector<bool>{false, true, false}));
  const size_t sent = this->radio_.sent.size();
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(500);
  EXPECT_EQ(this->states_.size(), 3u);
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

TEST_F(HomematicIPTest, RecordedFramesAreIgnoredAfterARestartToo) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(500);
  this->switch_.switch_by_hand(false);
  this->restart_();
  for (int i = 0; i < 3; i++) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(100);
  }
  this->run_(3000);
  EXPECT_EQ(this->states_, std::vector<bool>{false});
}

TEST_F(HomematicIPTest, ARecordedCounterProvesNothing) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(500);
  this->restart_();
  // Out of reach, so only the recordings are heard
  this->switch_.paired = false;
  this->switch_.next_request = 0;
  for (int i = 0; i < 20; i++) {  // Some collide with frames from the access point
    this->run_(130);
    this->radio_.waiting.emplace_back(0, i % 2 == 0 ? this->switch_.counter_reply : recorded);
  }
  EXPECT_TRUE(this->states_.empty());
}

TEST_F(HomematicIPTest, KnowsTheStateSoonAfterARestart) {
  this->pair_();
  this->relay_->control(true);
  this->run_(1000);
  const int commands = this->switch_.commands;
  this->states_.clear();
  this->restart_();
  this->run_(1000);
  EXPECT_EQ(this->states_, std::vector<bool>{true});
  EXPECT_EQ(this->switch_.commands, commands);
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTest, KnowsTheStateWhenTheDeviceIsBack) {
  this->pair_();
  this->switch_.paired = false;  // Out of reach
  this->switch_.next_request = 0;
  this->relay_->control(true);
  this->run_(30000);
  this->states_.clear();
  this->switch_.paired = true;
  this->switch_.switch_by_hand(true);
  this->run_(2000);
  EXPECT_EQ(this->states_, std::vector<bool>{true});
  EXPECT_EQ(this->switch_.commands, 0);
}

TEST_F(HomematicIPTest, ACounterIsNeverUsedAgainAfterARestart) {
  this->pair_();
  for (int i = 0; i < 100; i++) {
    this->relay_->control(i % 2 == 0);
    this->run_(1000);
  }
  this->clock_.timestamp = 0;  // So only the saved limit protects from it
  for (int i = 0; i < 5; i++) {
    this->restart_();
    this->relay_->control(i % 2 == 0);
    this->run_(1000);
    EXPECT_EQ(this->switch_.relay, i % 2 == 0);
  }
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTest, SendsNothingEncryptedIfTheCounterCannotBeSaved) {
  this->pair_();
  this->preferences_.fail();
  this->restart_();
  this->radio_.sent.clear();
  this->relay_->control(true);
  this->run_(5000);
  EXPECT_TRUE(this->radio_.sent.empty());
  EXPECT_FALSE(this->switch_.relay);
}

// Without wearing out the flash meanwhile
TEST_F(HomematicIPTest, TriesToSaveTheCounterAgainAfterAWhile) {
  this->pair_();
  this->preferences_.fail();
  this->restart_();
  this->relay_->control(true);
  this->run_(100);
  this->relay_->control(true);
  this->run_(100);
  this->preferences_.work_again();
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_FALSE(this->switch_.relay);
  this->run_(10000);
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, GivesUpWhenTheChannelStaysBusy) {
  this->pair_();
  this->radio_.jammed = true;
  this->relay_->control(true);
  this->run_(20000);
  this->radio_.jammed = false;
  this->run_(5000);
  EXPECT_FALSE(this->switch_.relay);
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, WorksAfterWeeksWithoutAFrame) {
  this->pair_();
  for (int day = 0; day < 25; day++) {
    delay(24 * 3600 * 1000);
    this->run_(1);
  }
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

// The limit of the counters is due to be saved in the last seconds before
TEST_F(HomematicIPTest, WorksUntilTheMillisecondsOverflow) {
  this->pair_();
  while (UINT32_MAX - millis() > 24 * 3600 * 1000) {
    delay(12 * 3600 * 1000);
    this->run_(1);
  }
  delay(UINT32_MAX - millis() - 9500);
  for (int i = 0; i < 60; i++) {  // Each reply uses a counter
    this->switch_.send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0);
    this->run_(100);
  }
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, PairsAgainWithAnEarlierClock) {
  this->pair_();
  this->clock_.timestamp -= 100000;
  this->switch_.forget();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = this->radio_.now + 1;
  this->run_(20000);
  ASSERT_TRUE(this->switch_.paired);
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, ADeviceNeverCountsFromACounterItUsed) {
  this->start_();
  this->run_(5000);
  delay(100000);  // Not paired at once
  this->pair_();
  for (int i = 0; i < 20; i++) {
    this->switch_.switch_by_hand(i % 2 == 0);
    this->run_(300);
  }
  const uint32_t used = this->switch_.last.counter();
  this->switch_.forget();
  this->restart_();
  this->clock_.timestamp -= 60;
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = this->radio_.now + 1;
  while (!this->switch_.paired)
    this->run_(1);
  EXPECT_GT(this->switch_.last.counter(), used);
}

// Each would be answered with a counter of its own, and the limit of the counters is saved to flash
TEST_F(HomematicIPTest, ReplaysDoNotUseUpCounters) {
  this->pair_();
  this->switch_.send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0);
  const Bytes recorded = to_packet(this->switch_.last);
  this->run_(500);
  this->restart_();
  this->switch_.paired = false;  // Out of reach
  this->switch_.next_request = this->switch_.send_again = 0;
  this->run_(5000);
  this->radio_.sent.clear();
  for (int i = 0; i < 15000; i++) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(40);
  }
  uint32_t first = UINT32_MAX, last = 0;
  for (const Bytes &packet : this->radio_.sent) {
    Frame frame;
    ASSERT_TRUE(frame.decode(packet));
    if (!frame.is_acknowledgement()) {
      first = std::min(first, frame.counter());
      last = std::max(last, frame.counter());
    }
  }
  EXPECT_GT(last, first);
  EXPECT_LT(last - first, 1100u);  // In an hour, however many are replayed
}

// The channel is busy whenever a reply is due, so none of them uses airtime
TEST_F(HomematicIPTest, RepliesThatAreNotSentDoNotUseUpCounters) {
  this->pair_();
  this->switch_.send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0);
  const Bytes recorded = to_packet(this->switch_.last);
  this->run_(500);
  this->restart_();
  this->switch_.paired = false;  // Out of reach
  this->switch_.next_request = this->switch_.send_again = 0;
  this->run_(10000);
  this->radio_.jammed = true;
  for (int i = 0; i < 80000; i++) {  // For an hour
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(45);
  }
  this->radio_.jammed = false;
  this->switch_.paired = true;
  this->run_(500);
  this->relay_->control(true);
  this->run_(5000);
  ASSERT_TRUE(this->switch_.relay);
  EXPECT_LT(this->switch_.other_counter, this->clock_.timestamp_now());  // Else a new board would use some again
}

// Anyone can send one, also when the frame is still waiting for the channel
TEST_F(HomematicIPTest, AnAcknowledgementOnlyCountsAfterTheFrame) {
  this->pair_();
  const Frame other = Frame::plain(ACCESS_POINT, DEVICE, Content::CONTENT_APPLICATION, Bytes{1});
  this->radio_.jammed = true;
  this->relay_->control(true);
  this->run_(10);
  this->radio_.waiting.emplace_back(0, to_packet(Frame::acknowledgement(other)));
  this->run_(50);
  this->radio_.jammed = false;
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, ACommandDuringTheLastTryOfAnotherIsCarriedOut) {
  this->pair_();
  for (int after = 0; after < 3000; after += 100) {
    this->relay_->control(false);
    this->run_(20000);
    ASSERT_FALSE(this->switch_.relay);
    this->radio_.loss = 1;
    this->relay_->control(false);
    this->run_(after);
    this->relay_->control(true);
    this->run_(150);
    this->radio_.loss = 0;
    this->run_(10000);
    EXPECT_TRUE(this->switch_.relay) << after << " ms after the other";
  }
}

// The command arrives, but nothing comes back until the access point has given up
TEST_F(HomematicIPTest, KnowsTheStateAfterAllRepliesWereLost) {
  this->pair_();
  this->radio_.lose_from_device = 1000;
  this->relay_->control(true);
  this->run_(10000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_FALSE(this->relay_->state);
  this->radio_.lose_from_device = 0;
  this->run_(5000);
  EXPECT_TRUE(this->relay_->state);
}

TEST_F(HomematicIPTest, KeepsToTheDutyCycleInAnyHour) {
  this->pair_();
  this->radio_.sent.clear();
  this->radio_.sent_at.clear();
  const uint32_t start = this->radio_.now;
  while (this->radio_.now - start < 9000000) {
    this->relay_->control(!this->switch_.relay);
    this->run_(200);
  }
  const auto airtime_us = [this](size_t i) { return (this->radio_.sent[i].size() + 15) * 800; };
  uint32_t in_hour = 0, most = 0, at_once = 0;
  for (size_t first = 0, last = 0; last < this->radio_.sent.size(); last++) {
    in_hour += airtime_us(last);
    while (this->radio_.sent_at[last] - this->radio_.sent_at[first] >= 3600000)
      in_hour -= airtime_us(first++);
    most = std::max(most, in_hour);
    if (this->radio_.sent_at[last] - start < 600000)
      at_once += airtime_us(last);
  }
  EXPECT_LE(most, 36000000u);
  EXPECT_GE(at_once, 30000000u);  // Many devices can need it at the same time
  // When there is airtime again, everything is as before
  this->switch_.plan.clear();
  this->run_(3600000);
  EXPECT_EQ(this->relay_->state, this->switch_.relay);
  const bool on = !this->switch_.relay;
  this->relay_->control(on);
  this->run_(1000);
  EXPECT_EQ(this->switch_.relay, on);
  EXPECT_EQ(this->relay_->state, on);
}

// Else a device repeats its message, and reacts late to its button meanwhile
TEST_F(HomematicIPTest, CommandsLeaveAirtimeForReplies) {
  this->pair_();
  for (int i = 0; i < 6000; i++) {
    this->relay_->control(i % 2 == 0);
    this->run_(300);
  }
  for (int i = 0; i < 60; i++) {
    this->radio_.sent.clear();
    this->switch_.switch_by_hand(i % 2 == 0);
    this->run_(100);
    ASSERT_FALSE(this->radio_.sent.empty()) << i;
    this->run_(10000);
  }
}

TEST_F(HomematicIPTest, RepliesLeaveAirtimeForCommands) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(false);
  this->run_(500);
  this->radio_.sent.clear();
  for (int i = 0; i < 5000; i++) {  // Each is acknowledged again, until 30 s are used up
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(60);
  }
  EXPECT_LT(this->radio_.sent.size(), 2000u);
  this->relay_->control(true);
  this->run_(500);
  EXPECT_TRUE(this->relay_->state);
}

TEST_F(HomematicIPTest, CannotPairADeviceWithAnotherLabelKey) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.label_key[0] ^= 1;
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
}

TEST_F(HomematicIPTest, PairsOnlyWithTheCodeAndInTime) {
  this->start_();
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, "XX01SG3014F711A000000000000002DLK00112233445566778899AABBCCDDEEFF");
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->switch_.next_request = 0;
  this->hub_->pair(1, QR_CODE);
  this->run_(5 * 60 * 1000 + 100);
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
}

TEST_F(HomematicIPTest, RefusesATextThatIsNoCode) {
  this->start_();
  this->switch_.next_request = 1;
  for (const char *code :
       {"", "3014F711A000000000000001", "XX01SG3014F711A00000000000000XDLK00112233445566778899AABBCCDDEEFF",
        "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEF"}) {
    this->hub_->pair(1, code);
    this->run_(11000);
    EXPECT_FALSE(this->switch_.paired) << code;
  }
}

TEST_F(HomematicIPTest, PairsADeviceAgainOnlyWithItsCode) {
  this->pair_();
  this->switch_.forget();
  this->switch_.next_request = this->radio_.now + 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, QR_CODE);
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

TEST_F(HomematicIPTest, ATypoDoesNotEndThePairing) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->hub_->pair(1, "XX01SG4014F711A0000000000000XXDLK00112233445566778899AABBCCDDEEFF");
  this->hub_->pair(1, "XX01SG3014F711A000000000000001DLK99112233445566778899AABBCCDDEEFX");
  this->hub_->pair(3, QR_CODE_2);  // Not in the configuration
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

TEST_F(HomematicIPTest, IsPairedAlthoughTheConfirmationIsLost) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  while (!this->switch_.paired)
    this->run_(1);
  this->radio_.lose_from_device = 100;
  this->run_(1500);
  this->switch_.send_again = 0;  // It gave up
  this->radio_.lose_from_device = 0;
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  this->switch_.switch_by_hand(true);
  this->run_(1000);
  EXPECT_NE(::testing::internal::GetCapturedStdout().find("Device 1: paired"), std::string::npos);
  logger::global_logger->set_baud_rate(baud_rate);
}

TEST_F(HomematicIPTest, ARecordedConfirmationDoesNotEndThePairing) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  while (!this->switch_.paired)
    this->run_(1);
  const Bytes confirmation = to_packet(this->switch_.last);
  this->run_(10000);
  this->switch_.forget();
  this->switch_.next_request = 0;
  this->restart_();
  this->run_(5000);
  this->hub_->pair(1, QR_CODE);
  this->radio_.waiting.emplace_back(0, confirmation);
  this->run_(500);
  this->switch_.next_request = this->radio_.now + 1;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

// The device confirms the first reply, and a second one is made meanwhile
TEST_F(HomematicIPTest, ARecordedRequestDoesNotKeepThePairingOpen) {
  this->start_();
  this->switch_.request_pairing(0);
  const Bytes request = this->radio_.waiting.back().second;
  this->run_(3000);
  this->hub_->pair(1, QR_CODE);
  this->radio_.waiting.emplace_back(0, request);
  while (!this->switch_.paired)
    this->run_(1);
  this->clock_.timestamp++;
  this->run_(30);
  this->radio_.waiting.emplace_back(0, request);
  this->run_(5000);
  this->radio_.sent.clear();
  this->radio_.waiting.emplace_back(0, request);
  this->run_(500);
  for (const Bytes &packet : this->radio_.sent) {
    Frame frame;
    ASSERT_TRUE(frame.decode(packet));
    EXPECT_TRUE(frame.is_acknowledgement() || frame.is_encrypted());  // No key
  }
}

TEST_F(HomematicIPTest, DoesNotPairAnotherModel) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.type = OTHER_TYPE;
  this->switch_.request_pairing(0);
  this->run_(1000);
  for (const Bytes &packet : this->radio_.sent) {
    Frame frame;
    ASSERT_TRUE(frame.decode(packet));
    EXPECT_NE(frame.destination(), UNPAIRED_ADDRESS);
  }
}

TEST_F(HomematicIPTest, SendsNothingEncryptedBeforeANewCounterIsCertain) {
  this->clock_.timestamp = 0;
  global_preferences->reset();
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  this->run_(3000);
  EXPECT_TRUE(this->radio_.sent.empty());
  this->clock_.timestamp = 1800000000;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

TEST_F(HomematicIPTest, ACommandIsNotCarriedOutLater) {
  this->start_();
  this->relay_->control(true);
  this->run_(10000);
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
  EXPECT_EQ(this->switch_.commands, 0);
}

TEST_F(HomematicIPTest, ACommandDoesNotWaitForTheTime) {
  this->pair_();
  global_preferences->reset();
  this->clock_.timestamp = 0;
  this->restart_();
  this->relay_->control(true);
  this->run_(20000);
  this->clock_.timestamp = 1800001000;
  this->run_(5000);
  EXPECT_EQ(this->switch_.commands, 0);
  EXPECT_EQ(this->states_, std::vector<bool>{false});  // But now the state is known
}

TEST_F(HomematicIPTest, IgnoresFramesWithAnotherKey) {
  this->pair_();
  this->switch_.network_key[0] ^= 1;
  this->switch_.switch_by_hand(true);
  const size_t sent = this->radio_.sent.size();
  this->run_(100);
  EXPECT_EQ(this->states_, std::vector<bool>{false});
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

TEST_F(HomematicIPTest, ARefusedCommandChangesNothing) {
  this->pair_();
  this->switch_.refuses = true;
  this->relay_->control(true);
  this->run_(10000);
  EXPECT_EQ(this->switch_.commands, 1);
  EXPECT_EQ(this->states_, std::vector<bool>{false});
  const size_t sent = this->radio_.sent.size();
  this->run_(60000);
  EXPECT_EQ(this->radio_.sent.size(), sent);  // It is not asked for its state forever
}

// The device counts its messages as well, so its numbers can be the same
TEST_F(HomematicIPTest, OnlyAnAnswerEndsACommand) {
  this->pair_();
  this->switch_.only_acknowledges = true;
  this->relay_->control(true);
  this->run_(100);
  this->switch_.sequence = this->switch_.last_number;
  this->report_({0x02, 0x80, 8, 3, 0x42});
  this->switch_.only_acknowledges = false;
  this->run_(8000);
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, ACommandThatIsNeverConfirmedIsDropped) {
  this->pair_();
  this->switch_.only_acknowledges = true;
  this->relay_->control(true);
  this->run_(60000);
  EXPECT_LE(this->switch_.commands, 2);
  const size_t sent = this->radio_.sent.size();
  this->run_(600000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  EXPECT_FALSE(this->relay_->state);
}

TEST_F(HomematicIPTest, AnswersMessagesThatAskForIt) {
  this->pair_();
  const uint8_t sequence = this->switch_.sequence++;
  this->switch_.send(Content::CONTENT_APPLICATION, {0xA3, sequence, 1, 0}, 0);  // What time is it?
  this->run_(500);
  EXPECT_EQ(this->switch_.answers, std::vector<uint8_t>{sequence});
}

// The device sends its message again, so there is no reason to doubt the connection
TEST_F(HomematicIPTest, ALostAnswerIsNoLostDevice) {
  this->pair_();
  const int before = this->switch_.counter_requests;
  this->switch_.send(Content::CONTENT_APPLICATION, {0xA3, this->switch_.sequence++, 1, 0}, 0);
  while (this->switch_.send_again != 0)
    this->run_(1);
  this->radio_.lose_from_access_point = 1000;
  this->run_(3000);
  EXPECT_TRUE(this->switch_.answers.empty());
  this->radio_.lose_from_access_point = 0;
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_EQ(this->switch_.counter_requests, before);
}

TEST_F(HomematicIPTest, IgnoresAStatusThatIsTooShort) {
  this->pair_();
  this->states_.clear();
  for (const Bytes &status : {Bytes{0x05, 9, 0x22}, Bytes{0x05, 9, 0x22, 0x80, 8}, Bytes{0x05, 9, 0x22, 0x80, 8, 3}}) {
    this->switch_.send(Content::CONTENT_APPLICATION, status, 0);
    this->run_(300);
  }
  EXPECT_TRUE(this->states_.empty());
}

TEST_F(HomematicIPTest, ANewBoardTakesOverTheDevice) {
  this->pair_();
  this->run_(60000);
  global_preferences->reset();
  this->restart_();
  this->relay_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
  this->expect_unique_counters_();
}

/// Two devices, of which the second one is only there when a test wants it to be.
class HomematicIPTwoDevicesTest : public HomematicIPTest {
 protected:
  void create() override {
    HomematicIPTest::create();
    this->switch_2_.label_key = LABEL_KEY_2;
    this->switch_2_.sgtin = SGTIN_2;
    this->switch_2_.type = OTHER_TYPE;
    this->device_2_ = std::make_unique<Device>(DEVICE_2, OTHER_TYPE, CHANNEL);
    this->relay_2_ = this->make_relay_<1>(this->device_2_.get());
  }

  FakeSwitch switch_2_{this->radio_};
  std::unique_ptr<Device> device_2_;
  std::unique_ptr<HomematicIPSwitch> relay_2_;
};

TEST_F(HomematicIPTwoDevicesTest, EachIsPairedAndSwitchedOnItsOwn) {
  this->radio_.devices.push_back(&this->switch_2_);
  this->start_();
  this->hub_->pair(255, QR_CODE_2);
  this->switch_.next_request = millis() + 1;
  this->switch_2_.next_request = millis() + 2000;
  this->run_(30000);
  EXPECT_FALSE(this->switch_.paired);
  ASSERT_TRUE(this->switch_2_.paired);
  EXPECT_EQ(this->switch_2_.address, DEVICE_2);
  this->hub_->pair(1, QR_CODE);
  this->run_(30000);
  ASSERT_TRUE(this->switch_.paired);
  EXPECT_EQ(this->switch_.address, DEVICE);

  this->relay_2_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_2_.relay);
  EXPECT_TRUE(this->relay_2_->state);
  EXPECT_FALSE(this->switch_.relay);
  EXPECT_FALSE(this->relay_->state);
  this->relay_->control(true);
  this->relay_2_->control(false);
  this->run_(2000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_FALSE(this->switch_2_.relay);
  EXPECT_FALSE(this->relay_2_->state);
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTwoDevicesTest, ReplaysDoNotUseUpTheAirtimeForCommands) {
  this->pair_();
  const Bytes recorded = to_packet(Frame::encrypted(DEVICE_2, ACCESS_POINT, Content::CONTENT_APPLICATION,
                                                    Bytes{5, 1, 0x22, 0x80, 8, 3, 0}, 5, NETWORK_KEY));
  for (int i = 0; i < 360; i++) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(3000);
    if (i % 10 == 0) {
      this->relay_->control(!this->switch_.relay);
      const bool on = !this->switch_.relay;
      this->run_(7000);
      EXPECT_EQ(this->switch_.relay, on) << "after " << i << " replays";
    }
  }
}

// Anyone can record a request to be paired, and send it while the code is entered
TEST_F(HomematicIPTwoDevicesTest, RecordedRequestsLeaveAirtimeForCommands) {
  this->pair_();
  this->hub_->pair(255, QR_CODE_2);
  for (int i = 0; i < 1000; i++) {
    this->switch_2_.request_pairing(0);
    this->run_(285);
  }
  this->relay_->control(true);
  this->run_(5000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTwoDevicesTest, OneOutOfReachDoesNotHoldUpTheOther) {
  this->pair_();
  for (int i = 0; i < 30; i++) {
    this->relay_2_->control(i % 2 == 0);
    if (i == 5)
      this->relay_->control(true);
    this->run_(1000);
    if (i == 10) {
      EXPECT_TRUE(this->switch_.relay);
    }
  }
  EXPECT_FALSE(this->relay_2_->state);
}

TEST_F(HomematicIPTwoDevicesTest, OneThatIgnoresACommandDoesNotHoldUpTheOther) {
  this->radio_.devices.push_back(&this->switch_2_);
  this->pair_();
  this->hub_->pair(255, QR_CODE_2);
  this->switch_2_.next_request = this->radio_.now + 1;
  this->run_(15000);
  ASSERT_TRUE(this->switch_2_.paired);
  this->switch_.ignored = 1;
  this->relay_->control(true);
  this->relay_2_->control(true);
  this->run_(1000);
  EXPECT_TRUE(this->switch_2_.relay);
  EXPECT_FALSE(this->switch_.relay);
  this->run_(3000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
}

TEST_F(HomematicIPTwoDevicesTest, TheFirstOneDoesNotHoldUpTheSecond) {
  this->radio_.devices.push_back(&this->switch_2_);
  this->start_();
  this->hub_->pair(255, QR_CODE_2);
  this->switch_2_.next_request = millis() + 1;
  this->run_(15000);
  ASSERT_TRUE(this->switch_2_.paired);
  for (int i = 0; i < 10; i++) {
    this->relay_->control(i % 2 == 0);  // Never paired
    this->relay_2_->control(i % 2 == 0);
    for (int wait = 0; wait < 30; wait++) {
      this->run_(100);
      this->relay_->control(i % 2 == 0);
    }
    EXPECT_EQ(this->switch_2_.relay, i % 2 == 0);
  }
}

class HomematicIPLossTest : public HomematicIPTest, public ::testing::WithParamInterface<unsigned> {};

TEST_P(HomematicIPLossTest, WorksWhenOneFrameInTenIsLost) {
  this->radio_.random.seed(GetParam());
  this->radio_.loss = 0.1;
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  this->run_(60000);
  ASSERT_TRUE(this->switch_.paired);
  for (const bool on : {true, false, true}) {
    this->relay_->control(on);
    this->run_(8000);
    EXPECT_EQ(this->switch_.relay, on);
    EXPECT_EQ(this->relay_->state, on);
  }
  this->expect_unique_counters_();
}

INSTANTIATE_TEST_SUITE_P(Seeds, HomematicIPLossTest, ::testing::Range(1u, 11u));

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
