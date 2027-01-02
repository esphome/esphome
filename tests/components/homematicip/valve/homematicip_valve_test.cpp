#ifdef USE_HOST
#include "../fake_device.h"

#include <cmath>
#include <optional>

#include "esphome/components/homematicip/valve/homematicip_valve.h"

namespace esphome::homematicip::testing {

static constexpr uint32_t MINUTE = 60 * 1000;

/// A device that moves 8 valves. As recorded, it only confirms commands and requests, and then reports the levels and
/// the states of all valves and one more value, in messages that need an answer.
struct FakeValves : public FakeDevice {
  using Levels = std::array<uint8_t, 8>;

  explicit FakeValves(Radio &radio) : FakeDevice(radio, 592) {
    this->state_channel = 1;
    this->holds_back = true;
  }
  Bytes status() override {
    this->requests++;
    this->report_at = this->radio.now + 100;
    Bytes levels{0, 0x4E}, states{0, 0x80};
    for (uint8_t i = 0; i < 8; i++) {
      levels.insert(levels.end(), {2, uint8_t(i + 1), this->levels[i]});
      states.insert(states.end(), {6, uint8_t(i + 1), uint8_t(this->levels[i] == 0xFF ? 0xE0 : 0x80)});
    }
    this->reports = {levels, states, {0, 0x4C, 13, 0, 0}};
    return {};
  }
  Bytes command(const Bytes &command) override {
    this->received.push_back(command);
    EXPECT_EQ(command[0], 2);
    const uint8_t index = command.at(1) - 1;
    this->levels.at(index) = command.at(2);
    this->close_at.at(index).reset();
    if (command.size() > 3) {
      EXPECT_EQ(command.size(), 7u);
      this->close_at[index] = this->radio.now + decode_duration(encode_uint16(command[5], command[6]));
    }
    if (this->replies_with_level)
      return {0, 0x4E, 2, command[1], command[2]};
    return {};
  }
  void act(uint32_t now) override {
    for (uint8_t i = 0; i < 8; i++) {
      if (this->close_at[i].has_value() && this->radio.is_over(*this->close_at[i])) {
        this->close_at[i].reset();
        this->levels[i] = 0;
        this->closed++;
      }
    }
    // Each one is sent until it is acknowledged
    if (!this->reports.empty() && this->radio.is_over(this->report_at) && this->send_again == 0) {
      this->report(this->reports.front(), 0x85);
      this->reports.pop_front();
    }
  }
  /// It reports a level that did not come from the hub.
  void change(uint8_t index, uint8_t level) {
    this->levels[index] = level;
    this->report({0, 0x4E, 2, uint8_t(index + 1), level}, 0x85);
  }

  Levels levels{};
  std::array<std::optional<uint32_t>, 8> close_at{};
  std::deque<Bytes> reports;
  uint32_t report_at{0};
  std::vector<Bytes> received;
  int requests{0};
  int closed{0};                   // By itself
  bool replies_with_level{false};  // Unlike the recorded one
};

using Levels = FakeValves::Levels;

class ValveTest : public AccessPointTest {
 public:
  bool on_status(const Status &status) {
    this->lost_ += status.message.empty();
    this->last_status_command_ = {status.command.begin(), status.command.end()};
    return false;
  }

 protected:
  void create() override {
    this->radio_.devices = {&this->actuator_};
    this->device_ = std::make_unique<Device>(DEVICE, 592, 1);
    this->hub_->register_device(this->device_.get());
    this->add_entity_(this->device_.get(), this);
    this->published_.fill(0);
    this->lost_ = 0;
    for (uint8_t i = 0; i < 8; i++) {
      this->valves_[i] = std::make_unique<HomematicIPValve>(this->device_.get(), i + 1);
      this->valves_[i]->add_on_state_callback([this, i]() { this->published_[i]++; });
      if (this->close_after_ != 0)
        this->valves_[i]->set_close_after(this->close_after_);
      this->add_entity_(this->device_.get(), this->valves_[i].get());
    }
  }
  void move_(uint8_t index, float position) { this->valves_[index]->make_call().set_position(position).perform(); }
  void pair_() {
    AccessPointTest::pair_(this->actuator_);
    this->actuator_.commands = this->actuator_.requests = this->lost_ = 0;
  }
  /// At least 10 seconds, and skips most of them.
  void wait_(uint32_t ms) {
    this->run_(8000);
    delay(ms - 8000);
  }
  Levels shown_() const {
    Levels levels;
    std::ranges::transform(this->valves_, levels.begin(),
                           [](const auto &valve) { return lroundf(valve->position * 200); });
    return levels;
  }
  /// Sends positions until there is no airtime for them.
  void use_up_airtime_() {
    this->lost_ = 0;
    for (int i = 0; this->lost_ == 0; i++) {
      ASSERT_LT(i, 3000);
      this->device_->send_next_step({COMMAND_SET_LEVEL, 8, uint8_t(i % 2 == 0 ? 200 : 100)});  // Not limited
      this->run_(500);
    }
  }

  FakeValves actuator_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<Device> shutter_;
  std::array<std::unique_ptr<HomematicIPValve>, 8> valves_;
  std::array<int, 8> published_;
  uint32_t close_after_{0};
  int lost_{0};
  Bytes last_status_command_;
};

TEST_F(ValveTest, MovesOnlyOneValve) {
  this->pair_();
  EXPECT_EQ(this->shown_(), Levels{});
  this->published_.fill(0);
  this->move_(2, 0.75f);
  this->run_(3000);
  EXPECT_EQ(this->actuator_.received, (std::vector<Bytes>{{2, 3, 150}}));
  EXPECT_EQ(this->shown_(), (Levels{0, 0, 150}));
  // The report has all of them, but the others did not change, and could start their automations again
  EXPECT_EQ(this->published_, (std::array<int, 8>{0, 0, 1}));
  this->move_(2, 0);
  this->run_(3000);
  EXPECT_EQ(this->actuator_.levels, Levels{});
  EXPECT_EQ(this->valves_[2]->position, 0);
}

TEST_F(ValveTest, MovesAllAtOnceAndAsksOnce) {
  this->pair_();
  for (uint8_t i = 0; i < 8; i++)
    this->move_(i, (i + 1) / 10.0f);
  this->run_(5000);
  EXPECT_EQ(this->actuator_.levels, (Levels{20, 40, 60, 80, 100, 120, 140, 160}));
  EXPECT_EQ(this->actuator_.commands, 8);
  EXPECT_EQ(this->actuator_.requests, 1);
  EXPECT_EQ(this->shown_(), this->actuator_.levels);
}

TEST_F(ValveTest, TheLastPositionOfEachValveCounts) {
  this->pair_();
  for (int i = 0; i < 100; i++) {
    Levels wanted = this->actuator_.levels;
    for (int j = 0; j < 10; j++) {
      const uint8_t index = this->radio_.random() % 8;
      wanted[index] = this->radio_.random() % 201;
      this->move_(index, wanted[index] / 200.0f);
      this->run_(this->radio_.random() % 300);
    }
    this->run_(70000);  // The last ones may have to wait
    ASSERT_EQ(this->actuator_.levels, wanted) << i;
    ASSERT_EQ(this->shown_(), wanted) << i;
    ASSERT_EQ(this->lost_, 0) << i;
    delay(10 * MINUTE);  // For the airtime
  }
}

// Then a position can get lost, but the valve shows that, and it works soon
TEST_F(ValveTest, WorksWithABadConnection) {
  this->pair_();
  this->radio_.loss = 0.15;
  int tries = 0;
  for (int i = 0; i < 100; i++) {
    Levels wanted;
    for (uint8_t &level : wanted)
      level = this->radio_.random() % 201;
    for (int last = tries + 20; this->shown_() != wanted; tries++) {
      ASSERT_LT(tries, last) << i;
      for (uint8_t j = 0; j < 8; j++)
        this->move_(j, wanted[j] / 200.0f);
      this->wait_(2 * MINUTE);
    }
    ASSERT_EQ(this->actuator_.levels, wanted) << i;
    delay(10 * MINUTE);
  }
  EXPECT_LE(tries, 200);
}

// At any moment while the first command is on its way, repeated or answered
TEST_F(ValveTest, ANewPositionReplacesTheLastOne) {
  this->pair_();
  for (const int lost : {0, 2, 4}) {
    for (int pause = 0; pause < 900; pause += 7) {
      this->radio_.lose_from_access_point = lost;
      this->move_(0, 1);
      this->run_(pause);
      this->move_(0, 0.5f);
      this->run_(10000);
      ASSERT_EQ(this->actuator_.levels[0], 100) << lost << " " << pause;
      ASSERT_EQ(this->valves_[0]->position, 0.5f) << lost << " " << pause;
      delay(3 * MINUTE);
    }
  }
}

// Also if the last attempt for another one has started
TEST_F(ValveTest, ANewPositionGetsAllAttempts) {
  this->pair_();
  this->radio_.sent.clear();
  this->radio_.lose_from_access_point = 8;
  this->move_(0, 1);
  this->run_until_([this] { return this->radio_.sent.size() == 6; });
  this->move_(1, 1);
  this->run_(10000);
  EXPECT_EQ(this->actuator_.levels, (Levels{200, 200}));
}

TEST_F(ValveTest, AnEarlierFailureTakesNoAttemptFromAPosition) {
  this->pair_();
  this->radio_.sent.clear();
  this->actuator_.counter_requests = 0;
  this->radio_.lose_from_access_point = 4;
  this->device_->request_status();
  this->run_until_([this] { return this->radio_.sent.size() == 5; });
  this->move_(0, 1);
  this->run_until_([this] { return this->actuator_.counter_requests == 1; });
  this->run_until_([this] { return this->radio_.sent.size() == 6; });
  this->radio_.lose_from_access_point = 4;
  this->run_(10000);
  EXPECT_EQ(this->actuator_.levels, Levels{200});
  EXPECT_EQ(this->lost_, 0);
}

// Otherwise all later questions would be as urgent as a command
TEST_F(ValveTest, ACommandIsOverWhenTheDeviceConfirmedTheStatusRequest) {
  this->pair_();
  this->move_(0, 1);
  this->run_(3000);
  EXPECT_EQ(this->last_status_command_, Bytes{});
  // Not if it refused that
  this->move_(0, 0.5f);
  this->run_until_([this] { return this->actuator_.commands == 2; });
  this->actuator_.refuses = true;
  this->run_until_([this] { return this->lost_ == 1; });
  EXPECT_EQ(this->last_status_command_, (Bytes{2, 1, 100}));
}

// It does not have to be a level
TEST_F(ValveTest, AStatusRequestDoesNotEndTheNextCommand) {
  this->pair_();
  this->move_(0, 1);
  this->run_until_([this] { return this->actuator_.requests == 1; });
  this->device_->send_command({COMMAND_SET_LEVEL, 2, 100});
  this->run_(10000);
  EXPECT_EQ(this->actuator_.levels, (Levels{200, 100}));
}

// The answer that comes is to the position, so the command follows
TEST_F(ValveTest, ACommandCanFollowAPositionOnItsWay) {
  this->pair_();
  this->move_(0, 1);
  this->run_until_([this] { return this->actuator_.commands == 1; });
  this->device_->send_command({COMMAND_SET_LEVEL, 2, 100});
  this->run_(10000);
  EXPECT_EQ(this->actuator_.received, (std::vector<Bytes>{{2, 1, 200}, {2, 2, 100}}));
}

// The confirmation of an interrupted one comes late, and then only that one has arrived
TEST_F(ValveTest, AStopOfAShutterDoesNotLoseAPosition) {
  this->shutter_ = std::make_unique<Device>(DEVICE_2, 0, 3);
  this->hub_->register_device(this->shutter_.get());
  this->pair_();
  Levels wanted{};
  for (const int lost : {0, 1}) {
    for (uint32_t pause = 0; pause < 500; pause += 10) {
      for (const uint8_t valve : {3, 0, 7}) {
        wanted[valve] ^= 100;
        this->move_(valve, wanted[valve] / 200.0f);
      }
      this->radio_.lose_from_device = lost;
      this->run_(pause);
      this->shutter_->send_command({COMMAND_STOP, 4});  // It is out of reach, which takes some airtime
      this->wait_(2 * MINUTE);
      ASSERT_EQ(this->actuator_.levels, wanted) << lost << " " << pause;
      ASSERT_EQ(this->shown_(), wanted) << lost << " " << pause;
    }
  }
  EXPECT_EQ(this->lost_, 0);
  EXPECT_LE(this->actuator_.received.size(), 330u);  // Of 300, as a confirmation can be lost again
}

// A late reply with the level confirms an interrupted one, so it is not sent once more
TEST_F(ValveTest, ALateReplyWithTheLevelIsNotFollowedByTheSameOne) {
  this->actuator_.replies_with_level = true;
  this->shutter_ = std::make_unique<Device>(DEVICE_2, 0, 3);
  this->hub_->register_device(this->shutter_.get());
  this->pair_();
  size_t moves = 0;
  for (uint32_t pause = 0, level = 100; pause < 500; pause += 10, moves++) {
    level = 300 - level;  // Open and half open by turns
    this->move_(3, level / 200.0f);
    this->radio_.lose_from_device = 1;
    this->run_(pause);
    this->shutter_->send_command({COMMAND_STOP, 4});  // It is out of reach, which takes some airtime
    this->wait_(2 * MINUTE);
    ASSERT_EQ(this->shown_()[3], level) << pause;
  }
  EXPECT_EQ(this->actuator_.received.size(), moves);
}

// The next one may just be about to be sent
TEST_F(ValveTest, ALateConfirmationDoesNotCountForAnotherPosition) {
  this->shutter_ = std::make_unique<Device>(DEVICE_2, 0, 3);
  this->hub_->register_device(this->shutter_.get());
  this->pair_();
  Levels wanted{};
  for (uint32_t pause = 30; pause < 200; pause += 5) {
    for (uint32_t next = 0; next < 200; next += 20) {
      wanted[1] ^= 100;
      this->move_(1, wanted[1] / 200.0f);
      this->run_(pause);
      this->shutter_->send_command({COMMAND_STOP, 4});
      this->run_(next);
      wanted[2] ^= 100;
      this->actuator_.change(2, wanted[2]);  // The hub answers this before it sends a position
      wanted[0] ^= 100;
      this->move_(0, wanted[0] / 200.0f);
      this->run_(20000);  // The actuator may hold back everything for 13 s, and then the hub gives up
      delay(2 * MINUTE);
      if (this->lost_ == 0)
        ASSERT_EQ(this->actuator_.levels, wanted) << pause << " " << next;
      wanted = this->actuator_.levels;
      this->lost_ = 0;
    }
  }
}

// So that it can be sent again after a minute. The other one is set before or after the first one is on its way.
class ValveRefusalTest : public ValveTest, public ::testing::WithParamInterface<int> {};

TEST_P(ValveRefusalTest, AValveLearnsOfARefusalAlsoWhileAnotherPositionWaits) {
  this->pair_();
  this->actuator_.refuses = true;
  this->move_(0, 1);
  this->run_until_([this] { return this->actuator_.commands == GetParam(); });
  this->move_(1, 1);
  this->run_until_([this] { return this->actuator_.commands == 1; });
  this->actuator_.refuses = false;
  this->run_(5000);
  EXPECT_EQ(this->actuator_.levels, (Levels{0, 200}));
  EXPECT_EQ(this->lost_, 1);
  delay(MINUTE);
  this->move_(0, 1);
  this->run_(5000);
  EXPECT_EQ(this->actuator_.levels, (Levels{200, 200}));
}

INSTANTIATE_TEST_SUITE_P(CommandsSent, ValveRefusalTest, ::testing::Values(0, 1));

// The result of the new one is still to come
TEST_F(ValveTest, ARefusedPositionThatWasReplacedIsNoFailure) {
  this->pair_();
  this->actuator_.refuses = true;
  this->move_(0, 1);
  this->run_until_([this] { return this->actuator_.commands == 1; });
  this->move_(0, 0.5f);
  this->actuator_.refuses = false;
  this->run_(5000);
  EXPECT_EQ(this->actuator_.levels, Levels{100});
  EXPECT_EQ(this->lost_, 0);
}

TEST_F(ValveTest, ACommandCanFollowARefusedPosition) {
  this->pair_();
  this->actuator_.refuses = true;
  this->move_(0, 1);
  this->run_until_([this] { return this->actuator_.commands == 1; });
  this->device_->send_command({COMMAND_SET_LEVEL, 2, 100});
  this->actuator_.refuses = false;
  this->run_(5000);
  EXPECT_EQ(this->actuator_.levels, (Levels{0, 100}));
  EXPECT_EQ(this->lost_, 1);
}

// Also if more than one of them has to be sent again
TEST_F(ValveTest, EachOfTheWaitingPositionsGetsAllAttempts) {
  this->pair_();
  for (uint8_t i = 0; i < 8; i++)
    this->move_(i, 1);
  for (const int commands : {0, 2, 5}) {
    this->run_until_([this, commands] { return this->actuator_.commands == commands; });
    this->run_(100);  // Its answer has arrived, so the next command is lost
    this->radio_.lose_from_access_point = 4;
  }
  this->run_(100000);
  EXPECT_EQ(this->actuator_.levels, (Levels{200, 200, 200, 200, 200, 200, 200, 200}));
  EXPECT_EQ(this->lost_, 0);
}

// Not even when the device is back, as this can be hours later
TEST_F(ValveTest, ALostPositionIsNotSentLater) {
  this->pair_();
  this->move_(0, 0.5f);
  this->run_(5000);
  this->radio_.loss = 1;
  this->move_(0, 1);
  this->move_(1, 1);
  this->run_(20000);
  this->radio_.loss = 0;
  this->move_(2, 1);
  this->run_(10000);
  this->actuator_.change(3, 60);
  this->run_(10 * MINUTE);
  EXPECT_EQ(this->actuator_.levels, (Levels{100, 0, 200, 60}));
  EXPECT_EQ(this->shown_(), this->actuator_.levels);
}

TEST_F(ValveTest, DropsAllWaitingPositionsIfTheDeviceOnlyAcknowledges) {
  this->pair_();
  this->actuator_.only_acknowledges = true;
  this->move_(0, 1);
  this->move_(1, 1);
  this->run_(20000);
  EXPECT_EQ(this->lost_, 1);
  this->actuator_.only_acknowledges = false;
  this->actuator_.commands = 0;
  this->run_(10 * MINUTE);
  EXPECT_EQ(this->actuator_.commands, 0);
  this->move_(0, 0.5f);
  this->run_(3000);
  EXPECT_EQ(this->actuator_.received, (std::vector<Bytes>{{2, 1, 100}}));
}

TEST_F(ValveTest, AfterAFailureAnotherPositionIsSentAtOnceAndTheSameAfterAMinute) {
  this->pair_();
  for (const bool is_refused : {false, true}) {
    this->radio_.loss = is_refused ? 0 : 1;
    this->actuator_.refuses = is_refused;
    this->move_(0, 1);
    this->move_(1, 1);
    this->run_(10000);
    EXPECT_EQ(this->shown_(), Levels{});
    this->radio_.loss = 0;
    this->actuator_.refuses = false;
    this->move_(0, 1);
    this->move_(1, 0.5f);
    this->run_(5000);
    EXPECT_EQ(this->shown_(), (Levels{0, 100}));
    delay(MINUTE);
    this->move_(0, 1);
    this->run_(5000);
    EXPECT_EQ(this->shown_(), (Levels{200, 100}));
    this->move_(0, 0);
    this->move_(1, 0);
    this->run_(5000);
    this->actuator_.unanswered.clear();
  }
}

// It could protect the valve, or something else controls it as well
TEST_F(ValveTest, DoesNotFightAgainstADeviceThatMovesTheValveBack) {
  this->pair_();
  for (int i = 0; i < 60; i++) {
    this->move_(0, 1);
    this->run_(3000);
    if (this->actuator_.levels[0] != 0)
      this->actuator_.change(0, 0);
    this->wait_(12000);
  }
  EXPECT_GE(this->actuator_.commands, 11);
  EXPECT_LE(this->actuator_.commands, 16);
}

// Nor when there is airtime again
TEST_F(ValveTest, APositionWithoutAirtimeIsNotSentLaterEither) {
  this->pair_();
  ASSERT_NO_FATAL_FAILURE(this->use_up_airtime_());
  this->actuator_.received.clear();
  this->move_(0, 1);
  this->move_(1, 1);
  this->run_(1000);
  EXPECT_EQ(this->lost_, 2);
  for (int i = 0; i < 90; i++)
    this->wait_(MINUTE);
  EXPECT_EQ(this->actuator_.received, std::vector<Bytes>{});
  this->move_(0, 1);
  this->run_(3000);
  EXPECT_EQ(this->actuator_.received, (std::vector<Bytes>{{2, 1, 200}}));
}

// A status that cannot be sent must not end it silently
TEST_F(ValveTest, APositionThatHasToWaitIsNotForgottenWithoutAirtime) {
  this->pair_();
  ASSERT_NO_FATAL_FAILURE(this->use_up_airtime_());
  for (int i = 0; i < 12; i++) {
    this->move_(7, i % 2 == 0 ? 1 : 0.5f);
    this->run_(100);
  }
  this->lost_ = 0;
  this->move_(0, 1);
  this->device_->request_status();
  this->run_(1000);
  for (int i = 0; i < 90; i++)
    this->wait_(MINUTE);
  EXPECT_TRUE(this->actuator_.levels[0] == 200 || this->lost_ != 0);
}

// They wait for each other, or each would need an answer with all values
TEST_F(ValveTest, ManyPositionsShareTheAnswers) {
  this->pair_();
  for (int i = 0; i < 480; i++) {  // For 40 minutes
    this->move_(i % 8, i / 8 % 2 == 0 ? 1 : 0.5f);
    this->run_(5000);
  }
  EXPECT_GE(this->actuator_.commands, 100);
  EXPECT_LE(this->actuator_.requests * 4, this->actuator_.commands);
}

// By an automation that got stuck
TEST_F(ValveTest, AValveThatIsSetAllTheTimeLeavesAirtimeAndCommandsForTheOthers) {
  this->pair_();
  uint32_t longest = 0;
  for (int i = 0; i < 60; i++) {
    const uint8_t valve = 1 + i % 7;
    const uint8_t level = i % 2 == 0 ? 200 : 100;
    this->move_(valve, level / 200.0f);
    uint32_t time = 0;
    for (; time < 10 * MINUTE && this->actuator_.levels[valve] != level; time += 100) {
      this->move_(0, (time / 100 % 200) / 200.0f);
      this->run_(100);
    }
    longest = std::max(longest, time);
  }
  EXPECT_LE(longest, 140000u);  // All eight were sent together before
  const int commands = this->actuator_.commands;
  for (int i = 0; i < 6000; i++) {
    this->move_(0, (i % 200) / 200.0f);
    this->run_(100);
  }
  EXPECT_LE(this->actuator_.commands - commands, 21);
  EXPECT_EQ(this->lost_, 0);
  this->run_(35000);
  EXPECT_EQ(this->actuator_.levels[0], 199);
}

// Something else can be sent when there is not enough airtime for a status, so a position is as urgent as a command
TEST_F(ValveTest, APositionComesBeforeReports) {
  this->pair_();
  for (int i = 0; i < 1500; i++) {
    this->device_->request_status();
    this->run_(300);
  }
  const int requests = this->actuator_.requests;
  this->device_->request_status();
  this->run_(3000);
  ASSERT_EQ(this->actuator_.requests, requests);
  this->move_(0, 1);
  this->run_(2000);
  EXPECT_EQ(this->actuator_.levels, Levels{200});
  EXPECT_EQ(this->shown_(), Levels{200});
}

// These need about as much airtime as there is. A status that is less urgent than a command would come too late, and
// nobody would know.
TEST_F(ValveTest, ShowsEachOfManyPositionsOrReportsAFailure) {
  this->pair_();
  int failures = 0;
  for (int i = 0; i < 480; i++) {
    this->lost_ = 0;
    this->move_(i % 8, (1 + i * 37 % 200) / 200.0f);
    this->wait_(30000);
    if (this->lost_ == 0) {
      ASSERT_EQ(this->actuator_.levels[i % 8], 1 + i * 37 % 200) << i;
      ASSERT_EQ(this->shown_(), this->actuator_.levels) << i;
    }
    failures += this->lost_;
  }
  EXPECT_LT(failures, 30);
  delay(60 * MINUTE);
  this->run_(10000);
  EXPECT_EQ(this->shown_(), this->actuator_.levels);
}

// As a controller may set it
TEST_F(ValveTest, SendsTheSamePositionOnlyNowAndThen) {
  this->pair_();
  const uint32_t start = millis();
  while (millis() - start < 58 * MINUTE) {
    this->move_(0, 0.5f);
    this->run_(100);
    delay(900);
  }
  EXPECT_EQ(this->actuator_.received, std::vector<Bytes>(15, {2, 1, 100}));
}

TEST_F(ValveTest, FollowsTheDeviceAndCanMoveBackAtOnce) {
  this->pair_();
  this->move_(0, 1);
  this->wait_(MINUTE);
  this->actuator_.change(0, 0);
  this->run_(3000);
  EXPECT_EQ(this->valves_[0]->position, 0);
  this->move_(0, 1);  // Although that was the last one that was set
  this->run_(3000);
  EXPECT_EQ(this->actuator_.levels, Levels{200});
  EXPECT_EQ(this->valves_[0]->position, 1);
}

// For example while it measures the way of the valve, or without a motor
TEST_F(ValveTest, ShowsHalfOpenWhileThePositionIsNotKnown) {
  EXPECT_EQ(this->valves_[0]->position, 0.5f);
  this->actuator_.levels.fill(0xFF);
  this->pair_();
  EXPECT_EQ(this->valves_[0]->position, 0.5f);
  this->actuator_.change(0, 200);
  this->run_(1000);
  EXPECT_EQ(this->valves_[0]->position, 1);
  this->actuator_.change(0, 0xFF);
  this->run_(1000);
  EXPECT_EQ(this->valves_[0]->position, 0.5f);
  // A controller must not use up the airtime meanwhile
  this->actuator_.commands = 0;
  for (int i = 0; i < 20; i++) {
    this->move_(0, 1);
    this->run_(5000);
    this->actuator_.change(0, 0xFF);
    this->run_(5000);
  }
  EXPECT_EQ(this->actuator_.commands, 1);
}

TEST_F(ValveTest, IgnoresWhatIsNoPosition) {
  this->pair_();
  this->move_(0, NAN);
  this->valves_[0]->make_call().set_command_stop().perform();
  this->run_(3000);
  EXPECT_EQ(this->actuator_.commands, 0);
}

TEST_F(ValveTest, KnowsThePositionsAfterARestartAndMovesNothing) {
  this->pair_();
  this->actuator_.levels = {0, 100, 200, 0xFF};
  this->restart_();
  this->actuator_.requests = 0;
  this->run_(10 * MINUTE);
  EXPECT_EQ(this->shown_(), (Levels{0, 100, 200, 100}));
  // Its messages must not lead to the next request
  EXPECT_EQ(this->actuator_.requests, 1);
  EXPECT_EQ(this->actuator_.commands, 0);
}

// Although the device was out of reach just before
TEST_F(ValveTest, SendsTheFirstPositionAtOnce) {
  this->pair_();
  this->actuator_.levels = {200};
  this->radio_.loss = 1;
  this->restart_();
  this->run_(10000);
  EXPECT_EQ(this->lost_, 1);
  this->radio_.loss = 0;
  this->move_(0, 0);
  this->run_(3000);
  EXPECT_EQ(this->actuator_.levels, Levels{});
}

// Someone else may use it next
TEST_F(ValveTest, AWaitingPositionIsNotSentAfterItWasUnpaired) {
  for (uint32_t pause = 0; pause < 200; pause += 20) {
    this->pair_();
    this->hub_->unpair(1);
    this->run_(pause);
    this->move_(0, 1);
    this->move_(1, 1);
    this->run_until_([this] { return !this->actuator_.paired; });
    this->run_(3000);
    this->pair_();
    this->actuator_.received.clear();
    this->move_(2, 0.5f);
    this->run_(3000);
    EXPECT_EQ(this->actuator_.received, (std::vector<Bytes>{{2, 3, 100}})) << pause;
    this->move_(2, 0);
    this->run_(3000);
  }
}

// The hub first asks for its counter then, and the position waits for the end of that
TEST_F(ValveTest, AWaitingPositionForADeviceThatIsGoneIsReportedOnce) {
  FakeValves next{this->radio_};
  next.label_key = LABEL_KEY_2;
  next.sgtin = SGTIN_2;
  for (const uint32_t asks_after_ms : {150, 750, 1500, 6000}) {
    SCOPED_TRACE(asks_after_ms);
    this->actuator_.forget();
    this->radio_.devices = {&this->actuator_};
    this->pair_();
    this->radio_.devices.clear();
    this->device_->request_status();  // So that the hub knows that it is gone
    this->run_(20000);
    this->lost_ = 0;
    this->hub_->unpair(1);
    this->device_->set_level(1, 80, 0);  // The valve would skip the same position
    this->hub_->pair(1, QR_CODE_2);
    next.forget();
    next.received.clear();
    next.next_request = millis() + asks_after_ms;
    this->radio_.devices = {&next};
    this->run_(20000);
    EXPECT_TRUE(next.paired);
    EXPECT_TRUE(next.received.empty());
    EXPECT_EQ(this->lost_, 1);
    delay(5 * MINUTE);  // For the airtime
  }
  this->radio_.devices.clear();  // The next device is gone before the radio
}

/// With the shortest time that the configuration allows.
class ClosingValveTest : public ValveTest {
 protected:
  ClosingValveTest() { this->close_after_ = 10 * MINUTE; }
};

TEST_F(ClosingValveTest, ClosesWhenNoPositionComes) {
  this->pair_();
  this->move_(0, 0.5f);
  this->run_(3000);
  // The same as recorded for a valve that closed, except for the level and the time
  EXPECT_EQ(this->actuator_.received, (std::vector<Bytes>{{2, 1, 100, 0x00, 0xA0, 0xBB, 0x82}}));
  this->radio_.loss = 1;  // The board is gone
  this->run_(9 * MINUTE);
  EXPECT_EQ(this->actuator_.levels, Levels{100});
  this->run_(2 * MINUTE);
  EXPECT_EQ(this->actuator_.levels, Levels{});
}

// Their controllers move them every 3 minutes, and need the commands for that
TEST_F(ClosingValveTest, AllValvesStayOpenAfterAnOutage) {
  this->pair_();
  for (int i = 0; i < 6 * 60 * 6; i++) {
    for (uint8_t valve = 0; valve < 8; valve++)
      this->move_(valve, i / 18 % 2 == 0 ? 0.5f : 1);
    this->radio_.loss = i % 360 >= 354 ? 1 : 0;  // The last minute of each hour
    this->run_(10000);
  }
  EXPECT_EQ(this->actuator_.closed, 0);
}

// A closed valve must not do anything after a time
TEST_F(ClosingValveTest, ClosesForGood) {
  this->pair_();
  this->move_(0, 1);
  this->run_(3000);
  this->move_(0, 0);
  this->run_(3000);
  EXPECT_EQ(this->actuator_.received.back(), (Bytes{2, 1, 0}));
  EXPECT_FALSE(this->actuator_.close_at[0].has_value());
}

// Three times in this time are enough, also if every second command is lost
TEST_F(ClosingValveTest, StaysOpenWhileThePositionIsSetAgain) {
  this->pair_();
  for (const uint32_t pause : {20u, 79u, 80u, 81u, 119u, 120u, 121u, 180u}) {
    int commands = 0, lost = 0;
    this->move_(0, 1);
    this->wait_(1000 * pause);
    for (uint32_t i = 0; i < 6 * 3600 / pause; i++) {
      const int before = this->actuator_.commands;
      this->radio_.loss = commands % 2 == 1 ? 1 : 0;
      const size_t sent = this->radio_.sent.size();
      this->move_(0, 1);
      this->wait_(1000 * pause);
      const bool is_lost = this->radio_.sent.size() > sent && this->actuator_.commands == before;
      lost += is_lost;
      commands += is_lost || this->actuator_.commands > before;
      ASSERT_EQ(this->actuator_.closed, 0) << pause << " " << i;
    }
    EXPECT_GT(lost, 15) << pause;
    this->radio_.loss = 0;
    this->move_(0, 0);
    this->wait_(60 * MINUTE);
  }
}

// It is not recorded whether the device reports that it closed the valve
TEST_F(ClosingValveTest, CanBeOpenedAgainAfterItClosed) {
  this->pair_();
  for (int i = 0; i < 3; i++) {
    this->move_(0, 1);
    this->run_(3000);
    EXPECT_EQ(this->actuator_.levels, Levels{200});
    this->run_(10 * MINUTE);
    EXPECT_EQ(this->actuator_.levels, Levels{});
  }
}

TEST_F(ClosingValveTest, ANewBoardStartsTheTimeAnew) {
  this->pair_();
  this->move_(0, 1);
  this->run_(10000);
  this->restart_();
  this->run_(10000);
  EXPECT_EQ(this->valves_[0]->position, 1);
  this->move_(0, 1);
  this->run_(3000);
  EXPECT_EQ(this->actuator_.commands, 2);
}

class ValvesAndLampTest : public ValveTest {
 protected:
  void create() override {
    ValveTest::create();
    this->lamp_.label_key = LABEL_KEY_2;
    this->lamp_.sgtin = SGTIN_2;
    this->lamp_device_ = std::make_unique<Device>(DEVICE_2, BOSCH_LIGHT_CONTROL, 3);
    this->hub_->register_device(this->lamp_device_.get());
    this->radio_.devices.push_back(&this->lamp_);
  }

  FakeSwitch lamp_{this->radio_};
  std::unique_ptr<Device> lamp_device_;
};

// A controller may not notice that the actuator has no power
TEST_F(ValvesAndLampTest, TheLampStillWorksWhileTheValvesAreOutOfReach) {
  this->pair_();
  this->hub_->pair(255, QR_CODE_2);
  this->lamp_.next_request = this->radio_.now + 1;
  this->run_(15000);
  ASSERT_TRUE(this->lamp_.paired);
  this->actuator_.paired = false;
  this->actuator_.next_request = 0;
  for (int i = 0; i < 3 * 60 * 6; i++) {
    this->move_(i % 8, 1);
    if (i % 6 == 0)
      this->lamp_device_->send_command({COMMAND_SET_LEVEL, 4, uint8_t(this->lamp_.relay ? 0 : LEVEL_ON)});
    this->wait_(10000);
    ASSERT_EQ(this->lamp_.commands, i / 6 + 1);
  }
  // Every 4 minutes, and more often at the start
  EXPECT_NEAR(this->lost_, 50, 10);
  // When it is back, the controller does not have to wait so long
  this->actuator_.paired = true;
  this->actuator_.change(7, 0);
  for (int i = 0; i < 12; i++) {
    this->move_(0, 1);
    this->wait_(10000);
  }
  EXPECT_EQ(this->actuator_.levels, Levels{200});
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
