#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/switch/homematicip_switch.h"

namespace esphome::homematicip::testing {

static constexpr uint16_t OTHER_TYPE = 288;
static constexpr uint8_t CHANNEL = 3;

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
    this->device_ = std::make_unique<Device>(DEVICE, this->switch_.type, this->switch_.state_channel);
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
  // The flags, the signal strength and the values. Those of type 8 are on (0x42) or off (0).
  void report_(const Bytes &status, uint32_t wait = 300) {
    this->switch_.report(status);
    this->run_(wait);
  }
  void control_(bool on, uint32_t wait = 1000) {
    this->relay_->control(on);
    this->run_(wait);
  }
  // As a step after another command, which is not limited
  void control_at_once_(bool on, uint32_t wait) {
    this->device_->send_next_step({COMMAND_SET_LEVEL, this->device_->command_channel(), on ? LEVEL_ON : uint8_t{0}});
    this->run_(wait);
  }
  void pair_() { AccessPointTest::pair_(this->switch_); }
  // After a reset by hand
  void pair_again_() {
    this->switch_.forget();
    this->hub_->pair(1, QR_CODE);
    this->switch_.next_request = this->radio_.now + 1;
    this->run_until_([this] { return this->switch_.paired; });
  }
  // Without its code
  bool can_pair_again_() {
    this->switch_.forget();
    this->switch_.next_request = this->radio_.now + 1;
    this->run_(15000);
    return this->switch_.paired;
  }
  // Someone recorded a frame and sends it again and again
  void replay_(const Bytes &recorded, int times, uint32_t pause) {
    for (int i = 0; i < times; i++) {
      this->radio_.waiting.emplace_back(0, recorded);
      this->run_(pause);
    }
  }
  void out_of_reach_() {
    this->switch_.paired = false;
    this->switch_.next_request = 0;
  }
  // The hub noticed that it was gone, so it has to prove first that its frames are no recordings
  void come_back_() {
    this->out_of_reach_();
    this->control_(true, 20000);
    this->switch_.paired = true;
  }

  FakeSwitch switch_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIPSwitch> relay_;
  std::unique_ptr<HomematicIPSwitch> other_relay_;
  std::vector<bool> states_;
  std::vector<Status> statuses_;
};

// The reply waits a little, and must not go to a device whose code is not the selected one any more
TEST_F(HomematicIPTest, ANewCodeCancelsTheReplyForTheLastOne) {
  this->start_();
  this->run_(5000);  // Until the status requests at the start are over
  this->hub_->pair(1, QR_CODE);
  this->switch_.request_pairing();
  this->run_(100);  // Received, and the reply waits
  this->hub_->pair(1, QR_CODE_2);
  this->run_(1000);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, QR_CODE);  // Still possible
  this->switch_.request_pairing();
  this->run_(1000);
  EXPECT_TRUE(this->switch_.paired);
}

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
  EXPECT_FALSE(this->can_pair_again_());
}

TEST_F(HomematicIPTest, PairsOnlyTheRightDeviceAndInTime) {
  this->start_();
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, QR_CODE_2);
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, QR_CODE);
  this->switch_.type = OTHER_TYPE;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->switch_.type = BOSCH_LIGHT_CONTROL;
  this->switch_.next_request = 0;
  this->run_(5 * 60 * 1000);
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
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
  this->run_until_([this] { return this->switch_.paired; });
  this->radio_.lose_from_device = 100;
  this->run_(1500);
  this->switch_.send_again = 0;  // It gave up
  this->radio_.lose_from_device = 0;
  this->switch_.switch_by_hand(true);
  this->run_(1000);
  EXPECT_FALSE(this->can_pair_again_());
}

TEST_F(HomematicIPTest, ARecordedConfirmationDoesNotEndThePairing) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  this->run_until_([this] { return this->switch_.paired; });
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
  this->run_(3000);
  this->hub_->pair(1, QR_CODE);
  this->switch_.request_pairing();
  const Bytes request = this->radio_.waiting.back().second;
  this->run_until_([this] { return this->switch_.paired; });
  this->clock_.timestamp += 1000;  // So the second one contains a higher counter
  this->run_(30);
  this->radio_.waiting.emplace_back(0, request);
  this->run_(5000);
  EXPECT_FALSE(this->can_pair_again_());
}

// Only a device that sleeps has to prove at once that its message is new
TEST_F(HomematicIPTest, AcknowledgesTheFirstReportAfterARestart) {
  this->pair_();
  this->restart_();
  this->run_(5000);
  this->radio_.loss = 1;
  this->control_(true, 10000);
  this->radio_.loss = 0;
  this->radio_.sent.clear();
  this->switch_.report(this->switch_.status());
  this->run_(60);
  ASSERT_FALSE(this->radio_.sent.empty());
  Frame reply;
  ASSERT_TRUE(reply.decode(this->radio_.sent[0]));
  EXPECT_TRUE(reply.is_acknowledgement());
}

// Whether or not commands failed before
TEST_F(HomematicIPTest, NoCommandIsLostWhilePairing) {
  this->pair_();
  for (int before = 0; before < 2500; before += 100) {
    this->control_(false);
    this->wait_for_free_commands_();
    this->switch_.forget();
    this->hub_->pair(1, QR_CODE);
    this->switch_.next_request = 0;
    this->control_(true, before);
    this->switch_.next_request = this->radio_.now + 1;
    this->run_until_([this] { return this->switch_.paired; });
    this->control_(true, 250);
    this->radio_.lose_from_access_point = 4;  // One try may still fail
    this->run_(8000);
    EXPECT_TRUE(this->switch_.relay) << before << " ms after the first command";
  }
}

// Also with an earlier clock
TEST_F(HomematicIPTest, ADeviceNeverCountsFromACounterItUsed) {
  this->pair_();
  for (int i = 0; i < 20; i++) {
    this->switch_.switch_by_hand(i % 2 == 0);
    this->run_(300);
  }
  const uint32_t used = this->switch_.last.counter();
  this->clock_.timestamp -= 100000;
  this->pair_again_();
  EXPECT_GT(this->switch_.last.counter(), used);
  this->run_(5000);
  this->control_(true);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, SwitchesOnceAndPublishesWhenConfirmed) {
  this->pair_();
  this->relay_->control(true);
  EXPECT_FALSE(this->relay_->state);
  this->run_(500);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
  this->control_(false, 6000);
  EXPECT_FALSE(this->switch_.relay);
  EXPECT_FALSE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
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

TEST_F(HomematicIPTest, SendsALostFrameAgain) {
  this->pair_();
  for (const int lost : {1, 3}) {
    this->radio_.sent.clear();
    this->radio_.lose_from_access_point = lost;
    this->control_(lost == 1, 2000);
    EXPECT_EQ(this->relay_->state, lost == 1);
    ASSERT_GT(this->radio_.sent.size(), size_t(lost));
    for (int i = 1; i <= lost; i++)
      EXPECT_EQ(this->radio_.sent[i], this->radio_.sent[0]);
  }
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST_F(HomematicIPTest, WaitsForAFreeChannelButNotForever) {
  this->pair_();
  this->radio_.jammed = true;
  this->control_(true, 2000);
  this->radio_.jammed = false;
  this->run_(3000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
  this->radio_.jammed = true;
  this->control_(false, 20000);
  this->radio_.jammed = false;
  this->run_(5000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, OnlyTheLastOfSeveralQuickCommandsCounts) {
  this->pair_();
  this->relay_->control(true);
  this->relay_->control(false);
  this->control_(true);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_EQ(this->switch_.commands, 1);
}

TEST_F(HomematicIPTest, OnlyTheLastCommandIsAnswered) {
  this->pair_();
  EXPECT_TRUE(this->statuses_.back().command.empty());
  this->statuses_.clear();
  this->radio_.lose_from_access_point = 2;
  this->control_(true, 60);
  this->report_({0x02, 0x80, 8, 3, 0});  // From before the command arrives
  this->run_(1000);
  this->expect_one_answer_(200);
  // The first of two commands
  this->statuses_.clear();
  this->radio_.sent.clear();
  this->relay_->control(false);
  this->run_until_([this] { return !this->radio_.sent.empty(); });
  this->control_(true, 2000);
  this->expect_one_answer_(200);
}

// As with an automation that switches it off again
TEST_F(HomematicIPTest, ACommandCanFollowFromTheAnswerToAnother) {
  this->pair_();
  this->relay_->add_on_state_callback([this](bool state) {
    if (state)
      this->relay_->control(false);
  });
  this->control_(true);
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_FALSE(this->relay_->state);
}

TEST_F(HomematicIPTest, ACommandDuringTheLastTryOfAnotherIsCarriedOut) {
  this->pair_();
  for (int after = 0; after < 3000; after += 100) {
    this->control_(false);
    this->wait_for_free_commands_();
    ASSERT_FALSE(this->switch_.relay);
    this->radio_.loss = 1;
    this->control_(false, after);
    this->control_(true, 150);
    this->radio_.loss = 0;
    this->run_(10000);
    EXPECT_TRUE(this->switch_.relay) << after << " ms after the other";
  }
}

// Anyone can send one, also when the frame is still waiting for the channel
TEST_F(HomematicIPTest, AnAcknowledgementOnlyCountsAfterTheFrame) {
  this->pair_();
  const Frame other = Frame::plain(ACCESS_POINT, DEVICE, Content::CONTENT_APPLICATION, Bytes{1});
  this->radio_.jammed = true;
  this->control_(true, 10);
  this->radio_.waiting.emplace_back(0, to_packet(Frame::acknowledgement(other)));
  this->run_(50);
  this->radio_.jammed = false;
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

// Whichever of two entities sends the last command, neither takes it for a failure of its own
TEST_F(HomematicIPTest, TwoEntitiesCanControlOneDevice) {
  this->pair_();
  this->other_relay_ = std::make_unique<HomematicIPSwitch>(this->device_.get());
  this->add_entity_(this->device_.get(), this->other_relay_.get());
  for (uint32_t pause = 0; pause < 300; pause += 5) {
    const int commands = this->switch_.commands;
    this->control_(true, pause);
    this->other_relay_->control(false);
    this->run_(5000);
    EXPECT_FALSE(this->switch_.relay);
    EXPECT_FALSE(this->relay_->state);
    EXPECT_FALSE(this->other_relay_->state);
    EXPECT_LE(this->switch_.commands, commands + 2) << pause;
    this->wait_for_free_commands_();
  }
  EXPECT_EQ(this->lost_commands_(), 0);
}

TEST_F(HomematicIPTest, AnAnswerToAnotherMessageDoesNotCount) {
  this->pair_();
  this->radio_.lose_from_access_point = 1;
  this->control_(true, 60);
  this->switch_.send(Content::CONTENT_APPLICATION, {0x02, this->switch_.last_number, 0}, 0);  // To the one before
  this->run_(100);
  EXPECT_FALSE(this->relay_->state);  // The command is still on its way
  this->run_(3000);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_TRUE(this->switch_.relay);
}

// The device counts its messages as well, so its numbers can be the same
TEST_F(HomematicIPTest, OnlyAnAnswerEndsACommand) {
  this->pair_();
  this->switch_.only_acknowledges = true;
  this->control_(true, 100);
  this->switch_.sequence = this->switch_.last_number;
  this->report_({0x02, 0x80, 8, 3, 0x42});
  this->switch_.only_acknowledges = false;
  this->run_(8000);
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_TRUE(this->switch_.relay);
}

// A shutter does this when it is told to measure how long it takes to move
TEST_F(HomematicIPTest, AsksForTheStateAfterAPlainConfirmation) {
  this->pair_();
  this->statuses_.clear();
  this->switch_.only_confirms = true;
  for (const bool on : {true, false}) {
    this->control_(on);
    EXPECT_EQ(this->relay_->state, on);
  }
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_EQ(this->lost_commands_(), 0);
}

// As recorded: the answer to the first one was that the light is still as before
TEST_F(HomematicIPTest, RepeatsACommandThatChangedNothing) {
  this->pair_();
  for (const bool on : {true, false, true}) {
    this->switch_.ignored = 1;
    this->control_(on, 500);
    EXPECT_EQ(this->relay_->state, !on);
    this->run_(4000);
    EXPECT_EQ(this->switch_.relay, on);
    EXPECT_EQ(this->relay_->state, on);
  }
  EXPECT_EQ(this->switch_.commands, 6);
}

TEST_F(HomematicIPTest, RepeatsACommandWhoseAnswerDoesNotShowTheRelay) {
  this->pair_();
  this->switch_.ignored = this->switch_.hidden = 1;
  this->relay_->control(true);
  this->run_(5000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST_F(HomematicIPTest, RepeatsAConfirmedCommandThatChangedNothing) {
  this->pair_();
  this->switch_.only_confirms = true;
  this->switch_.ignored = 1;
  this->control_(true, 8000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
  // But not forever
  this->switch_.ignored = 100;
  this->control_(false, 60000);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 4);
  EXPECT_EQ(this->lost_commands_(), 1);
}

TEST_F(HomematicIPTest, AReportOfTheOtherChannelIsNoState) {
  this->pair_();
  this->report_({0x02, 0x80, 8, 3, 0x42, 4, 0x42});
  EXPECT_TRUE(this->relay_->state);
  this->report_({0x02, 0x80, 8, 4, 0});
  EXPECT_TRUE(this->relay_->state);
}

TEST_F(HomematicIPTest, AConfirmedCommandIsNotRepeatedMuchLater) {
  this->pair_();
  this->switch_.only_confirms = true;
  // Until the airtime is used up
  for (int i = 0; i < 2000 && this->relay_->state == this->switch_.relay && this->lost_commands_() == 0; i++)
    this->control_at_once_(!this->switch_.relay, 1500);
  const bool by_hand = !this->switch_.relay;
  this->switch_.switch_by_hand(by_hand);
  this->switch_.commands = 0;
  this->run_(2 * 3600000);
  EXPECT_EQ(this->switch_.commands, 0);
  EXPECT_EQ(this->switch_.relay, by_hand);
  EXPECT_EQ(this->relay_->state, by_hand);
}

// Every number can be that of the first report
TEST_F(HomematicIPTest, ACommandThatWaitsIsDroppedByTheFirstReport) {
  for (const uint8_t number : {0, 1, 255}) {
    SCOPED_TRACE(int{number});
    this->pair_();
    this->radio_.is_polite = true;
    this->wait_for_free_commands_();
    this->restart_();
    for (int i = 0; i < 12; i++) {
      this->relay_->control(i % 2 == 0);
      this->run_(500);
    }
    ASSERT_FALSE(this->switch_.relay);
    this->relay_->control(false);
    this->switch_.sequence = number;
    this->switch_.switch_by_hand(true);
    this->run_(40000);
    EXPECT_TRUE(this->switch_.relay);
  }
}

// The device then counts its reports from the start, so the number can be that of the last one before
TEST_F(HomematicIPTest, ACommandThatWaitsIsDroppedByTheFirstReportAfterPairingAnew) {
  for (const bool is_same : {false, true}) {
    SCOPED_TRACE(is_same);
    const uint8_t number = 7;
    this->pair_();
    this->radio_.is_polite = true;
    this->switch_.sequence = number;
    this->report_(this->switch_.status(), 3000);  // The last one before the reset
    this->pair_again_();
    this->wait_for_free_commands_();
    for (int i = 0; i < 12; i++) {
      this->relay_->control(i % 2 == 0);
      this->run_(500);
    }
    ASSERT_FALSE(this->switch_.relay);
    this->relay_->control(false);
    this->switch_.sequence = is_same ? number : number + 1;
    this->switch_.switch_by_hand(true);
    this->run_(40000);
    EXPECT_TRUE(this->switch_.relay);
    this->run_(20000);
  }
}

// Someone uses the switch right after it answered the command before
TEST_F(HomematicIPTest, ADroppedCommandDoesNotBringBackTheOneBefore) {
  this->pair_();
  this->radio_.is_polite = true;
  for (const int after : {0, 5, 10, 20, 40, 60, 80, 100, 150, 200}) {
    SCOPED_TRACE(after);
    this->wait_for_free_commands_();
    for (int i = 0; i < 9; i++)
      this->control_(i % 2 != 0, 500);
    ASSERT_FALSE(this->switch_.relay);
    this->relay_->control(true);
    this->run_(15);
    this->relay_->control(false);  // Waits
    this->run_until_([this] { return this->relay_->state; });
    this->run_(after);
    this->switch_.switch_by_hand(false);
    this->run_(2000);
    ASSERT_FALSE(this->device_->has_waiting_command());
    this->switch_.commands = 0;
    this->device_->request_status();
    this->run_(60000);
    EXPECT_FALSE(this->switch_.relay);
    EXPECT_EQ(this->switch_.commands, 0);
  }
}

TEST_F(HomematicIPTest, ACommandThatWaitsIsDroppedByHandButNotANewerOne) {
  this->pair_();
  for (const bool is_automated : {false, true}) {
    this->wait_for_free_commands_();
    for (int i = 0; i < 12; i++) {
      this->relay_->control(i % 2 == 0);
      this->run_(500);
    }
    ASSERT_FALSE(this->switch_.relay);
    bool is_sent = !is_automated;
    this->relay_->add_on_state_callback([this, is_sent](bool state) mutable {
      if (state && !std::exchange(is_sent, true))
        this->relay_->control(false);
    });
    this->switch_.switch_by_hand(true);
    this->run_(40000);
    EXPECT_EQ(this->switch_.relay, !is_automated);
    EXPECT_EQ(this->relay_->state, !is_automated);
    this->relay_->control(false);
    this->run_(40000);
  }
}

TEST_F(HomematicIPTest, ANewerCommandDoesNotHideAnAnswer) {
  this->pair_();
  this->relay_->control(true);
  this->run_until_([this] { return this->switch_.commands == 1; });
  this->relay_->control(false);
  this->run_(20);
  this->out_of_reach_();
  this->run_(60000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
}

// Before or after the answer to that one, which is not repeated then
TEST_F(HomematicIPTest, ANewCommandReplacesAnIgnoredOne) {
  this->pair_();
  for (const uint32_t pause : {60, 500}) {
    this->switch_.commands = 0;
    this->switch_.ignored = 1;
    this->control_(true, pause);
    this->control_(false);
    EXPECT_EQ(this->switch_.commands, 2);
    this->run_(10000);
    EXPECT_EQ(this->switch_.commands, 2);
    EXPECT_FALSE(this->switch_.relay);
    EXPECT_FALSE(this->relay_->state);
  }
}

TEST_F(HomematicIPTest, GivesUpIfADeviceIgnoresEveryCommand) {
  this->pair_();
  this->statuses_.clear();
  this->switch_.ignored = 1000;
  this->control_(true, 60000);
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

TEST_F(HomematicIPTest, ARefusedCommandChangesNothing) {
  this->pair_();
  this->switch_.refuses = true;
  this->control_(true, 10000);
  EXPECT_EQ(this->switch_.commands, 1);
  EXPECT_EQ(this->states_, std::vector<bool>{false});
  const size_t sent = this->radio_.sent.size();
  this->run_(60000);
  EXPECT_EQ(this->radio_.sent.size(), sent);  // It is not asked for its state forever
}

TEST_F(HomematicIPTest, TellsOnceThatACommandIsLost) {
  this->pair_();
  this->statuses_.clear();
  this->radio_.loss = 1;
  this->control_(true, 60000);
  EXPECT_EQ(this->lost_commands_(), 1);
  this->radio_.loss = 0;
  this->switch_.refuses = true;
  this->control_(true, 3000);
  EXPECT_EQ(this->lost_commands_(), 2);
  // Not while another one is waiting
  this->control_(true, 60);
  this->control_(true, 3000);
  EXPECT_EQ(this->lost_commands_(), 3);
}

TEST_F(HomematicIPTest, RepliesWhenTheDeviceListens) {
  // Takes long, as when it logs a lot
  struct {
    bool on_status(const Status & /*status*/) {
      delay(20);
      return false;
    }
  } slow_entity;
  this->add_entity_(this->device_.get(), &slow_entity);
  this->pair_();
  this->radio_.sent.clear();
  this->radio_.sent_at.clear();
  this->switch_.switch_by_hand(true);
  this->run_(1);
  const uint32_t end = this->radio_.on_air.back().end;
  this->run_(100, false);  // Its next pass can be too late
  ASSERT_EQ(this->radio_.sent.size(), 1u);
  EXPECT_EQ(this->radio_.sent[0].size(), 6u);
  EXPECT_GE(this->radio_.sent_at[0] - end, 5u);
  EXPECT_LE(this->radio_.sent_at[0] - end, 13u);
  EXPECT_TRUE(this->relay_->state);
}

// Writing to flash would make the reply late, so the main loop saves the next block of counters before it is needed
TEST_F(HomematicIPTest, SavesTheCounterOutsideTheReplies) {
  this->pair_();
  auto preference = global_preferences->make_preference<uint32_t>(fnv1a_hash("homematicip") ^ ACCESS_POINT, true);
  uint32_t saved = 0, before = 0;
  ASSERT_TRUE(preference.load(&before));
  this->radio_.sent.clear();
  const auto has_counter = [](const Bytes &packet) { return packet.size() > 6; };  // Not only an acknowledgement
  for (int i = 0; i < 60; i++) {  // More than a block, without the main loop
    this->switch_.request_counter();
    this->run_(100, false);
  }
  ASSERT_TRUE(preference.load(&saved));
  EXPECT_EQ(saved, before);
  EXPECT_GE(std::ranges::count_if(this->radio_.sent, has_counter), 25);
  EXPECT_LE(std::ranges::count_if(this->radio_.sent, has_counter), 50);
  this->run_(1);
  ASSERT_TRUE(preference.load(&saved));
  EXPECT_GT(saved, before);
  this->radio_.sent.clear();
  this->switch_.request_counter();
  this->run_(100, false);
  ASSERT_EQ(this->radio_.sent.size(), 1u);
  EXPECT_TRUE(has_counter(this->radio_.sent[0]));
  this->expect_unique_counters_();
}

// Half a block ahead, so no reply goes without a counter
TEST_F(HomematicIPTest, EveryCounterRequestGetsACounter) {
  this->pair_();
  this->radio_.sent.clear();
  for (int i = 0; i < 120; i++) {
    this->switch_.request_counter();
    this->run_(100);
  }
  EXPECT_EQ(this->radio_.sent.size(), 120u);
  EXPECT_TRUE(std::ranges::all_of(this->radio_.sent, [](const Bytes &packet) { return packet.size() > 6; }));
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTest, ASlowClockDoesNotDelayReplies) {
  this->pair_();
  this->radio_.sent.clear();
  this->clock_.delay_ms = 20;
  this->switch_.request_counter();
  this->run_(100);
  EXPECT_EQ(this->radio_.sent.size(), 1u);
}

// Once, and also while a command waits to be repeated
TEST_F(HomematicIPTest, AnswersMessagesThatAskForIt) {
  this->pair_();
  this->switch_.ignored = 1;
  this->control_(true, 500);
  this->switch_.send(Content::CONTENT_APPLICATION, {0xB0, 100, 1, 0}, 0);
  this->run_(500);
  this->replay_(to_packet(this->switch_.last), 1, 500);  // As if it missed the reply
  EXPECT_EQ(this->switch_.answers, std::vector<uint8_t>{100});
  EXPECT_EQ(this->switch_.repeated, 0);
}

// December 24, 2026, 15:00:04 is 1A 0C 98 4F 00 04
TEST_F(HomematicIPTest, TellsTheTime) {
  const time::ParsedTimezone saved = time::get_global_tz();
  time::set_global_tz({.std_offset_seconds = -3600});
  this->pair_();
  const auto set_time = [this](time_t timestamp) {
    this->clock_.timestamp = timestamp - (millis() - this->clock_.started) / 1000;
  };
  // Returns the replies
  const auto ask_time = [this](uint8_t type) {
    this->switch_.time_replies.clear();
    this->switch_.send(Content::CONTENT_APPLICATION, {type, this->switch_.sequence++, 1, 0}, 0);
    this->run_(500);
    return this->switch_.time_replies;
  };
  set_time(1798120804);
  for (const uint8_t type : {0x23, 0xA3}) {
    const uint8_t sequence = this->switch_.sequence;
    const std::vector<Bytes> replies = ask_time(type);
    ASSERT_EQ(replies.size(), 1u);
    EXPECT_EQ(Bytes(replies[0].begin(), replies[0].begin() + 8),
              (Bytes{uint8_t(type == 0x23 ? 0x23 : 0x63), sequence, 0, 0x1A, 0x0C, 0x98, 0x4F, 0}));
    EXPECT_NEAR(replies[0][8], 4, 2);
  }
  // A Sunday, as recorded: December 27, 2026, 13:19:33
  set_time(1798373973);
  std::vector<Bytes> replies = ask_time(0x23);
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(Bytes(replies[0].begin() + 3, replies[0].begin() + 8), (Bytes{0x1A, 0x0C, 0x1B, 0x4D, 0x13}));
  // In summer time: July 1, 2026, 15:00, a Wednesday
  time::set_global_tz(
      {.std_offset_seconds = -3600,
       .dst_offset_seconds = -7200,
       .dst_start = {.time_seconds = 7200, .type = time::DSTRuleType::MONTH_WEEK_DAY, .month = 3, .week = 5},
       .dst_end = {.time_seconds = 10800, .type = time::DSTRuleType::MONTH_WEEK_DAY, .month = 10, .week = 5}});
  set_time(1782910804);
  replies = ask_time(0x23);
  ASSERT_EQ(replies.size(), 1u);
  EXPECT_EQ(Bytes(replies[0].begin() + 3, replies[0].begin() + 8), (Bytes{0x1A, 0x07, 0x61, 0x8F, 0}));
  // Not a wrong one
  this->clock_.timestamp = 0;
  EXPECT_TRUE(ask_time(0xA3).empty());
  EXPECT_TRUE(this->switch_.answers.empty());
  time::set_global_tz(saved);
}

// The device sends its message again, so there is no reason to doubt the connection
TEST_F(HomematicIPTest, ALostAnswerIsNoLostDevice) {
  this->pair_();
  const int before = this->switch_.counter_requests;
  this->switch_.send(Content::CONTENT_APPLICATION, {0xA3, this->switch_.sequence++, 1, 0}, 0);
  this->run_until_([this] { return this->switch_.send_again == 0; });
  this->radio_.lose_from_access_point = 1000;
  this->run_(3000);
  EXPECT_TRUE(this->switch_.answers.empty());
  this->radio_.lose_from_access_point = 0;
  this->control_(true);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_EQ(this->switch_.counter_requests, before);
}

TEST_F(HomematicIPTest, IgnoresFramesFromOrToOthers) {
  this->pair_();
  this->radio_.sent.clear();
  const auto receive = [this](uint32_t source, uint32_t destination, const Key &key) {
    const Bytes on{0x05, 1, 0x02, 0x80, 8, 3, 0x42};
    this->radio_.waiting.emplace_back(
        0, to_packet(Frame::encrypted(source, destination, Content::CONTENT_APPLICATION, on, UINT32_MAX, key)));
    this->run_(100);
  };
  receive(DEVICE, ACCESS_POINT, LABEL_KEY);
  receive(DEVICE, DEVICE_2, NETWORK_KEY);
  receive(DEVICE_2, ACCESS_POINT, NETWORK_KEY);  // Not in the configuration
  EXPECT_TRUE(this->radio_.sent.empty());
  EXPECT_FALSE(this->relay_->state);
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

TEST_F(HomematicIPTest, ARecordedCounterProvesNothing) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(500);
  this->restart_();
  this->out_of_reach_();          // So only the recordings are heard
  for (int i = 0; i < 20; i++) {  // Some collide with frames from the access point
    this->radio_.waiting.emplace_back(0, i % 2 == 0 ? recorded : this->switch_.counter_reply);
    this->run_(100 + 10 * i);
  }
  EXPECT_TRUE(this->states_.empty());
}

TEST_F(HomematicIPTest, KnowsTheStateSoonAfterARestart) {
  this->pair_();
  this->control_(true);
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
  this->out_of_reach_();
  this->control_(true, 30000);
  this->states_.clear();
  this->switch_.paired = true;
  this->switch_.switch_by_hand(true);
  this->run_(2000);
  EXPECT_EQ(this->states_, std::vector<bool>{true});
  EXPECT_EQ(this->switch_.commands, 0);
}

// The hub does not hear the answer until it has given up. The device repeats it then, and proves its counter with
// another frame.
TEST_F(HomematicIPTest, KnowsTheStateAfterALateAnswer) {
  this->pair_();
  for (uint32_t pause = 300; pause < 3000; pause += 50) {
    this->control_(false, 5000);
    this->wait_for_free_commands_();
    this->switch_.is_heard = false;
    this->relay_->control(true);
    this->run_until_([this] { return this->switch_.relay; });
    this->switch_.hears_access_point = false;
    this->run_(pause);
    this->switch_.is_heard = this->switch_.hears_access_point = true;
    this->run_(20000);
    EXPECT_TRUE(this->relay_->state) << pause;
  }
}

// Without an answer to it, the device would carry out nothing for 13 seconds
TEST_F(HomematicIPTest, AnswersTheFirstReportOfADeviceThatIsBack) {
  this->pair_();
  this->switch_.holds_back = true;
  this->come_back_();
  this->switch_.relay = true;
  const uint8_t number = this->switch_.sequence;
  this->switch_.report(this->switch_.status(), 0x85);
  this->run_(1000);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(this->switch_.answers, (std::vector<uint8_t>{number}));
  this->control_(false);
  EXPECT_FALSE(this->switch_.relay);
}

// Else the device could take the answer for one to its last report
TEST_F(HomematicIPTest, DoesNotAnswerAnOlderReportWhenTheDeviceIsBack) {
  this->pair_();
  this->switch_.report(Bytes{0x02, 0x80, 8, 3, 0x42}, 0x85);
  const Bytes recorded = to_packet(this->switch_.last);
  this->run_(500);
  this->report_({0x02, 0x80, 8, 3, 0});
  this->come_back_();
  this->switch_.answers.clear();
  this->states_.clear();
  this->replay_(recorded, 1, 3000);
  EXPECT_TRUE(this->switch_.answers.empty());
  EXPECT_TRUE(this->states_.empty());
  EXPECT_FALSE(this->statuses_.back().message.empty());  // It was asked for its state
}

// The device was heard, but did not hear the hub for some time. Someone who sends the report again does not make it
// new.
TEST_F(HomematicIPTest, AReportDoesNotCountMuchLater) {
  this->pair_();
  for (const bool is_replayed : {false, true}) {
    SCOPED_TRACE(is_replayed);
    this->switch_.switch_by_hand(false);
    this->run_(1000);
    this->come_back_();
    this->radio_.lose_from_access_point = 1000;
    this->switch_.relay = true;
    this->switch_.report(this->switch_.status(), 0x85);
    const Bytes recorded = to_packet(this->switch_.last);
    this->run_(1000);
    this->switch_.send_again = 0;  // It gave up
    for (int i = 0; i < 12; i++) {
      if (is_replayed)
        this->radio_.waiting.emplace_back(0, recorded);
      this->run_(5000);
    }
    this->radio_.lose_from_access_point = 0;
    this->switch_.relay = false;
    this->states_.clear();
    this->device_->request_status();
    this->run_(3000);
    EXPECT_FALSE(this->statuses_.back().message.empty());  // It was asked for its state
    EXPECT_EQ(std::ranges::count(this->states_, true), 0);
  }
}

// Also not when an older one came in between
TEST_F(HomematicIPTest, TwoRecordingsInTurnDoNotMakeAReportNew) {
  this->pair_();
  const Bytes older = this->switch_.switch_by_hand(false);
  this->run_(1000);
  this->report_(this->switch_.status());  // So the older one is not the last one that was used
  this->come_back_();
  this->radio_.lose_from_access_point = 1000;
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(1000);
  this->switch_.send_again = 0;  // It gave up
  for (int i = 0; i < 12; i++) {
    this->replay_(older, 1, 1000);
    this->replay_(recorded, 1, 4000);
  }
  this->radio_.lose_from_access_point = 0;
  this->switch_.relay = false;
  this->states_.clear();
  this->device_->request_status();
  this->run_(3000);
  EXPECT_FALSE(this->statuses_.back().message.empty());  // It was asked for its state
  EXPECT_EQ(std::ranges::count(this->states_, true), 0);
}

// The hub does not know the counter then, and the next frame of the device has the one after that of the recording
TEST_F(HomematicIPTest, ARecordedReportDoesNotCountAfterARestart) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(1000);
  ASSERT_TRUE(this->relay_->state);
  this->restart_unverified_();
  this->switch_.relay = false;  // And it could not tell
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(5000);
  EXPECT_FALSE(this->statuses_.back().message.empty());
  EXPECT_EQ(std::ranges::count(this->states_, true), 0);
}

// A recording with a higher counter, as from an earlier pairing, must not count once the counters reach it
TEST_F(HomematicIPTest, AReportThatWasNotUsedAtTheProofIsNotUsedLater) {
  this->pair_();
  this->control_(true);
  this->out_of_reach_();
  this->device_->request_status();
  this->run_(20000);
  this->switch_.paired = true;
  const uint32_t counter = this->switch_.counter + 20;
  this->radio_.waiting.emplace_back(
      0, to_packet(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION,
                                    Bytes{0x05, 0x50, 0x02, 0x80, 8, 3, 0}, counter, NETWORK_KEY)));
  this->run_(3000);
  this->states_.clear();
  while (this->switch_.counter <= counter + 1)
    this->report_(this->switch_.status());
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(std::ranges::count(this->states_, false), 0);
}

// Nothing came from the device since then, so the recording is still the last thing that it sent
TEST_F(HomematicIPTest, AReportThatWasAnsweredIsNotUsedAgain) {
  this->pair_();
  this->switch_.relay = true;
  this->switch_.report(this->switch_.status(), 0x85);
  const Bytes recorded = to_packet(this->switch_.last);
  this->run_(3000);
  ASSERT_EQ(this->switch_.answers.size(), 1u);
  this->come_back_();
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(3000);
  EXPECT_EQ(this->switch_.answers.size(), 1u);
}

TEST_F(HomematicIPTest, TellsADeviceItsCounter) {
  this->pair_();
  this->switch_.knows_counter = false;
  this->switch_.request_counter();
  this->run_(1000);
  EXPECT_TRUE(this->switch_.knows_counter);
  EXPECT_EQ(this->switch_.counter_requests, 1);  // Only the one from pairing
}

// As after a power cut
TEST_F(HomematicIPTest, TellsADeviceTheCounterThatItForgot) {
  this->pair_();
  this->switch_.knows_counter = false;
  this->control_(true, 5000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, ACounterIsNeverUsedAgainAfterARestart) {
  this->pair_();
  for (int i = 0; i < 100; i++)
    this->control_(i % 2 == 0);
  this->clock_.timestamp = 0;  // So only the saved limit protects from it
  for (int i = 0; i < 5; i++) {
    this->restart_();
    this->control_(i % 2 == 0);
    EXPECT_EQ(this->switch_.relay, i % 2 == 0);
  }
  this->expect_unique_counters_();
  // A device may have used higher ones, so it is not paired without the time
  this->hub_->pair(1, QR_CODE);
  EXPECT_FALSE(this->can_pair_again_());
}

// It is saved once for many frames. If that fails, it tries again after a while, without wearing out the flash.
TEST_F(HomematicIPTest, SendsNothingEncryptedIfTheCounterCannotBeSaved) {
  this->pair_();
  this->preferences_.fail();
  this->control_(true);
  EXPECT_TRUE(this->switch_.relay);
  this->restart_();
  this->radio_.sent.clear();
  this->switch_.request_counter();
  this->control_(false, 100);
  this->control_(false, 100);
  this->preferences_.work_again();
  this->control_(false);
  const auto is_acknowledgement = [](const Bytes &packet) { return packet.size() == 6; };
  EXPECT_TRUE(std::ranges::all_of(this->radio_.sent, is_acknowledgement));
  this->run_(10000);
  this->control_(false);
  EXPECT_FALSE(this->switch_.relay);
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

TEST_F(HomematicIPTest, ACommandDoesNotWaitForTheTime) {
  this->pair_();
  global_preferences->reset();
  this->clock_.timestamp = 0;
  this->restart_();
  this->control_(true, 20000);
  EXPECT_EQ(this->lost_commands_(), 1);
  this->clock_.timestamp = 1800001000;
  this->run_(5000);
  EXPECT_EQ(this->switch_.commands, 0);
  EXPECT_EQ(this->states_, std::vector<bool>{false});  // But now the state is known
}

TEST_F(HomematicIPTest, ANewBoardTakesOverTheDevice) {
  this->pair_();
  this->run_(60000);
  global_preferences->reset();
  this->restart_();
  this->control_(true);
  EXPECT_TRUE(this->switch_.relay);
  this->expect_unique_counters_();
}

// Weeks without a frame, and then the time for pairing ends after the overflow
TEST_F(HomematicIPTest, WorksWhenTheMillisecondsOverflow) {
  this->pair_();
  while (UINT32_MAX - millis() > 24 * 3600 * 1000) {
    delay(12 * 3600 * 1000);
    this->run_(1);
  }
  delay(UINT32_MAX - millis() - 20000);
  this->pair_again_();
  this->run_(30000);
  this->control_(true);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, KeepsToTheDutyCycleInAnyHour) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(false);
  this->run_(500);
  this->radio_.sent.clear();
  this->radio_.sent_at.clear();
  const uint32_t start = this->radio_.now;
  this->replay_(recorded, 2000, 60);  // First as many replies as possible
  while (this->radio_.now - start < 9000000)
    this->control_at_once_(!this->switch_.relay, 200);
  const auto sent_us = [this](size_t i) { return airtime_us(this->radio_.sent[i].size()); };
  uint32_t in_hour = 0, most = 0, at_once = 0;
  for (size_t first = 0, last = 0; last < this->radio_.sent.size(); last++) {
    in_hour += sent_us(last);
    while (this->radio_.sent_at[last] - this->radio_.sent_at[first] >= 3600000)
      in_hour -= sent_us(first++);
    most = std::max(most, in_hour);
    if (this->radio_.sent_at[last] - start < 600000)
      at_once += sent_us(last);
  }
  EXPECT_LE(most, 36000000u);
  EXPECT_GE(at_once, 30000000u);  // Many devices can need it at the same time
  // When there is airtime again, everything is as before
  this->run_(3600000);
  EXPECT_EQ(this->relay_->state, this->switch_.relay);
  const bool on = !this->switch_.relay;
  this->control_(on);
  EXPECT_EQ(this->switch_.relay, on);
  EXPECT_EQ(this->relay_->state, on);
}

TEST_F(HomematicIPTest, AnswersCountForTheDutyCycle) {
  this->pair_();
  delay(70 * 60 * 1000);
  this->run_(1);
  this->radio_.sent.clear();
  for (int i = 0; i < 800; i++) {
    this->switch_.report(this->switch_.status(), 0x85);
    this->run_(300);
  }
  this->replay_(to_packet(this->switch_.last), 2000, 60);
  EXPECT_LE(this->radio_.sent_us(), 36000000u);
  // But only for an hour
  delay(70 * 60 * 1000);
  this->control_(true);
  EXPECT_TRUE(this->switch_.relay);
  this->switch_.answers.clear();
  this->switch_.report(this->switch_.status(), 0x85);
  this->run_(500);
  EXPECT_EQ(this->switch_.answers.size(), 1u);
}

TEST_F(HomematicIPTest, RepliesLeaveAirtimeForCommands) {
  this->pair_();
  for (int hour = 0; hour < 2; hour++) {
    const Bytes recorded = this->switch_.switch_by_hand(false);
    this->run_(1000);
    this->radio_.sent.clear();
    this->replay_(recorded, 5000, 60);  // Each is acknowledged again, until 29 s are used up
    EXPECT_GT(this->radio_.sent.size(), 1500u);
    EXPECT_LT(this->radio_.sent.size(), 1750u);
    this->control_(true, 500);
    EXPECT_TRUE(this->relay_->state);
    delay(65 * 60 * 1000);
  }
}

// Else a device repeats its message, and reacts late to its button meanwhile
TEST_F(HomematicIPTest, CommandsLeaveAirtimeForReplies) {
  this->pair_();
  for (int i = 0; i < 6000; i++)
    this->control_at_once_(i % 2 == 0, 300);
  for (int i = 0; i < 60; i++) {
    this->radio_.sent.clear();
    this->switch_.send(Content::CONTENT_APPLICATION, {0x85, uint8_t(i), 0x02, 0x80, 8, 3, 0x42}, 0);
    this->run_(100);
    ASSERT_FALSE(this->radio_.sent.empty()) << i;
    this->run_(10000);
  }
  EXPECT_EQ(this->switch_.answers.size(), 60u);
}

// The channel is busy whenever one is due, so they do not use airtime, but counters. These have to stay behind the
// clock, or a board that replaces this one uses some again.
TEST_F(HomematicIPTest, RepliesThatAreNotSentDoNotUseUpCounters) {
  this->pair_();
  this->switch_.request_counter();
  const Bytes recorded = to_packet(this->switch_.last);
  this->run_(500);
  this->restart_();
  this->out_of_reach_();
  this->run_(10000);
  this->radio_.jammed = true;
  this->replay_(recorded, 5000, 45);
  delay(20 * 60 * 1000);
  this->radio_.jammed = false;
  this->switch_.paired = true;
  this->control_(true, 5000);
  ASSERT_TRUE(this->switch_.relay);
  EXPECT_LT(this->switch_.other_counter, this->clock_.timestamp_now());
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
  void pair_second_() {
    this->radio_.devices.push_back(&this->switch_2_);
    this->hub_->pair(255, QR_CODE_2);
    this->switch_2_.next_request = millis() + 1;
    this->run_(15000);
    ASSERT_TRUE(this->switch_2_.paired);
  }

  FakeSwitch switch_2_{this->radio_};
  std::unique_ptr<Device> device_2_;
  std::unique_ptr<HomematicIPSwitch> relay_2_;
};

TEST_F(HomematicIPTwoDevicesTest, EachIsPairedAndSwitchedOnItsOwn) {
  this->start_();
  this->switch_.next_request = millis() + 1;
  this->run_(2000);
  this->pair_second_();
  EXPECT_EQ(this->switch_2_.address, DEVICE_2);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, QR_CODE);
  this->run_(15000);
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

// Their counters can be the same
TEST_F(HomematicIPTwoDevicesTest, TheFirstReportOfADeviceThatIsBackIsNotUsedForAnother) {
  this->pair_();
  this->pair_second_();
  this->come_back_();
  this->switch_.relay = true;
  this->switch_.counter += 1000;
  this->switch_.report(this->switch_.status(), 0x85);
  this->run_(50);
  this->switch_2_.counter = this->switch_.last.counter() + 1;
  this->switch_2_.report({0x02, 0x80, 8, 6, 0});  // Of the other channel
  this->run_(3000);
  EXPECT_EQ(this->switch_.answers.size(), 1u);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_FALSE(this->relay_2_->state);
}

// The hub holds only one of them
TEST_F(HomematicIPTwoDevicesTest, RecordingsOfTwoDevicesInTurnDoNotMakeAReportNew) {
  this->pair_();
  this->pair_second_();
  this->out_of_reach_();
  this->switch_2_.paired = false;
  this->relay_2_->control(true);
  this->control_(true, 20000);
  this->switch_.paired = this->switch_2_.paired = true;
  this->radio_.lose_from_access_point = 1000;
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(1000);
  const Bytes other = this->switch_2_.switch_by_hand(true);
  this->run_(1000);
  this->switch_.send_again = this->switch_2_.send_again = 0;  // They gave up
  for (int i = 0; i < 12; i++) {
    this->replay_(other, 1, 1000);
    this->replay_(recorded, 1, 4000);
  }
  this->radio_.lose_from_access_point = 0;
  this->switch_.relay = false;
  this->states_.clear();
  this->device_->request_status();
  this->run_(3000);
  EXPECT_FALSE(this->statuses_.back().message.empty());  // It was asked for its state
  EXPECT_EQ(std::ranges::count(this->states_, true), 0);
}

TEST_F(HomematicIPTwoDevicesTest, ReplaysDoNotUseUpTheAirtimeForCommands) {
  this->pair_();
  const Bytes recorded = to_packet(Frame::encrypted(DEVICE_2, ACCESS_POINT, Content::CONTENT_APPLICATION,
                                                    Bytes{5, 1, 0x22, 0x80, 8, 3, 0}, 5, NETWORK_KEY));
  for (int i = 0; i < 360; i++) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(3000);
    if (i % 10 == 0) {
      const bool on = !this->switch_.relay;
      this->control_(on, 7000);
      EXPECT_EQ(this->switch_.relay, on) << "after " << i << " replays";
    }
  }
}

// Anyone can record a request to be paired, and send it while the code is entered
TEST_F(HomematicIPTwoDevicesTest, RecordedRequestsLeaveAirtimeForCommands) {
  this->pair_();
  this->hub_->pair(255, QR_CODE_2);
  for (int i = 0; i < 1000; i++) {
    this->switch_2_.request_pairing();
    this->run_(285);
  }
  this->control_(true, 5000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTwoDevicesTest, TheFirstOneDoesNotHoldUpTheSecond) {
  this->start_();
  this->pair_second_();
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

TEST_F(HomematicIPTwoDevicesTest, OneThatIgnoresACommandDoesNotHoldUpTheOther) {
  this->pair_();
  this->pair_second_();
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

// By an automation that got stuck, and that one has no power
TEST_F(HomematicIPTwoDevicesTest, CommandsToALostDeviceLeaveAirtimeForTheOther) {
  this->pair_();
  this->pair_second_();
  this->switch_2_.paired = false;
  this->switch_2_.next_request = 0;
  this->run_(1000);
  for (const uint32_t pause : {100, 1000, 5000}) {
    delay(70 * 60 * 1000);
    this->radio_.sent.clear();
    for (uint32_t ms = 0; ms < 60 * 60 * 1000; ms += pause) {
      this->relay_2_->control(ms / pause % 2 == 0);
      this->run_(pause);
    }
    EXPECT_LT(this->radio_.sent_us(), 13000000u) << pause;
    this->control_(true, 1500);
    EXPECT_TRUE(this->switch_.relay) << pause;
    this->control_(false);
  }
  // The last one is still sent when it is back
  this->relay_2_->control(true);
  this->run_(1000);
  this->switch_2_.paired = true;
  this->run_(100000);
  EXPECT_TRUE(this->switch_2_.relay);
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
    this->control_(on, 8000);
    EXPECT_EQ(this->switch_.relay, on);
    EXPECT_EQ(this->relay_->state, on);
  }
  this->expect_unique_counters_();
}

INSTANTIATE_TEST_SUITE_P(Seeds, HomematicIPLossTest, ::testing::Range(1u, 11u));

TEST_F(HomematicIPTest, TurnsItselfOffAfterSomeTime) {
  this->pair_();
  this->device_->turn_on_for(5000);
  this->run_(1000);
  EXPECT_EQ(this->switch_.last_command, (Bytes{2, 4, 200, 0x00, 0xA0, 0x06, 0x40}));  // As sent to a real device
  EXPECT_TRUE(this->relay_->state);
  this->run_(3500);
  EXPECT_TRUE(this->switch_.relay);
  this->run_(1000);
  EXPECT_FALSE(this->switch_.relay);
  this->run_(4000);
  EXPECT_FALSE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 1);
}

// If it is on already, only the timer shows whether a command was carried out
TEST_F(HomematicIPTest, RepeatsATimeThatWasIgnored) {
  this->pair_();
  this->control_(true);
  this->switch_.ignored = 1;
  this->device_->turn_on_for(5000);
  this->run_(4000);
  EXPECT_EQ(this->switch_.state(), 0xC2);
  this->switch_.ignored = 1;
  this->control_(true, 15000);
  EXPECT_EQ(this->switch_.state(), 0x42);
  EXPECT_EQ(this->switch_.commands, 5);
}

// Only a short time may be over before the status comes
TEST_F(HomematicIPTest, RepeatsAConfirmedLongTimeThatWasIgnored) {
  this->pair_();
  this->switch_.only_confirms = true;
  this->switch_.ignored = 1;
  this->device_->turn_on_for(60000);
  this->run_(10000);
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_EQ(this->switch_.state(), 0xC2);
  EXPECT_TRUE(this->relay_->state);
}

// The confirmation of the earlier command comes after the timer was sent for
TEST_F(HomematicIPTest, AConfirmationOfAnEarlierCommandKeepsATimer) {
  this->pair_();
  this->switch_.only_confirms = true;
  this->relay_->turn_on();
  this->run_until_([this] { return this->switch_.commands == 1; });
  this->device_->turn_on_for(5000);
  this->run_(1000);
  EXPECT_EQ(this->switch_.commands, 2);
  EXPECT_EQ(this->switch_.last_command, (Bytes{2, 4, 200, 0x00, 0xA0, 0x06, 0x40}));
  EXPECT_EQ(this->switch_.state(), 0xC2);
}

TEST_F(HomematicIPTest, ALambdaCannotExceedTheLimits) {
  this->pair_();
  for (const auto &[duration, expected] : {std::pair{0u, 1000u}, {UINT32_MAX, 86425600u}}) {
    this->device_->turn_on_for(duration);
    this->run_(500);
    EXPECT_EQ(decode_duration(this->switch_.last_command[5] << 8 | this->switch_.last_command[6]), expected);
  }
}

TEST_F(HomematicIPTest, AShortTimeRunsTwiceIfTheAnswersAreLost) {
  this->pair_();
  this->radio_.lose_from_device = 1000;
  this->device_->turn_on_for(1000);
  this->run_until_([this] { return this->switch_.commands == 1; });
  this->run_until_([this] { return !this->switch_.relay; });  // The first time is over
  EXPECT_EQ(this->switch_.commands, 1);
  this->radio_.lose_from_device = 0;
  this->switch_.send_again = 0;  // It gave up repeating its answer
  this->radio_.waiting.clear();  // Also the one it was about to send
  this->run_until_([this] { return this->switch_.commands == 2; });
  EXPECT_TRUE(this->switch_.relay);
  this->run_(10000);
  EXPECT_FALSE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST_F(HomematicIPTest, StaysOnIfItIsTurnedOnMeanwhile) {
  this->pair_();
  this->device_->turn_on_for(5000);
  this->run_(1000);
  this->relay_->turn_on();
  this->run_(10000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
}

/// The channels of its relay are one lower than those of a light control.
class HomematicIPPlugTest : public HomematicIPTest {
 protected:
  HomematicIPPlugTest() {
    this->switch_.type = BOSCH_SMART_PLUG;
    this->switch_.state_channel = 2;
  }
};

TEST_F(HomematicIPPlugTest, SwitchesItsRelay) {
  this->pair_();
  EXPECT_EQ(this->states_, std::vector<bool>{false});
  this->control_(true);
  EXPECT_EQ(this->switch_.last_command, (Bytes{2, 3, 200}));
  EXPECT_TRUE(this->relay_->state);
  this->report_({0x02, 0x80, 8, 2, 0, 3, 0x42});  // Only the first one is the relay
  EXPECT_FALSE(this->relay_->state);
  this->device_->turn_on_for(5000);
  this->run_(1000);
  EXPECT_EQ(this->switch_.last_command, (Bytes{2, 3, 200, 0x00, 0xA0, 0x06, 0x40}));
  EXPECT_TRUE(this->relay_->state);
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST(HomematicIPDuration, IsNeverShorterAndHardlyLonger) {
  EXPECT_EQ(encode_duration(3600 * 1000), 0x8CA5);
  for (const uint32_t duration : {1000u, 1001u, 204700u, 204701u, 409400u, 409500u, 86400000u}) {
    EXPECT_GE(decode_duration(encode_duration(duration)), duration);
    EXPECT_LE(decode_duration(encode_duration(duration)), duration + 100 + duration / 500) << duration;
  }
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
