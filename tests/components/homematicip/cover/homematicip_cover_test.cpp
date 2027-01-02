#ifdef USE_HOST
#include "../fake_device.h"

#include <cmath>
#include <functional>
#include <utility>

#include "esphome/components/homematicip/cover/homematicip_cover.h"
#include "esphome/components/homematicip/switch/homematicip_switch.h"
#include "esphome/components/logger/logger.h"

namespace esphome::homematicip::testing {

static int lost_contacts;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool has_contact;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void count_lost_contact(bool connected, float /*rssi*/) {
  lost_contacts += !connected;
  has_contact = connected;
}

// What the hub logged meanwhile. The test logger only prints while it has a baud rate.
static std::string logged(const std::function<void()> &run) {
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  run();
  std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);
  return log;
}

static bool reports_failure(const std::string &log) {
  return log.find("no reply, or the channel was busy") != std::string::npos ||
         log.find("it did not carry out a request") != std::string::npos;
}

struct FakeShutter : public FakeDevice {
  explicit FakeShutter(Radio &radio) : FakeDevice(radio, 354) {}
  Bytes status() override {
    // While it first moves up to calibrate, it does not know its level. The other channel never shows a calibration.
    const uint8_t level = this->calibration == 1 || this->is_lost ? 0xFF : static_cast<uint8_t>(lroundf(this->level));
    const uint8_t flags = this->direction != 0 ? this->direction | 0x0F : this->is_lost ? 0x0F : 0x3F;
    return {0x02, 0x80, 0x15, 3,    level, 0xC8, flags, 4,   this->reported_target(), 0, this->target_flags(),
            5,    0,    0,    0x30, 6,     0,    0,     0x30};
  }
  // As recorded, except for an ignored command, which no recording has
  Bytes command(const Bytes &command) override {
    this->received.push_back(command);
    const uint8_t last_direction = this->direction;
    if (this->hidden > 0) {
      this->hidden--;
      return {0x01, 0x80, 5, 8, 0};
    }
    if (this->ignored > 0) {
      this->ignored--;
      if (command[0] == 0x87)
        return this->status();
      return this->answer_(this->target_flags());
    }
    this->report_at = this->radio.now + 800;
    if (command == Bytes{0x87, 3, 6, 1}) {
      this->calibration = 1;
      this->is_lost = false;
      this->direction = 0x90;
      this->turn_at = this->radio.now + 9000;  // Also if it is open already
      Bytes status = this->status();
      status[1] = 0x40;
      return status;
    }
    if (this->calibration != 0)
      this->report({0, 0x80, 13, 3, 0, 0x15, 3, 0xFF, 0xFF, 0x0F}, 0x85);
    this->is_lost |= std::exchange(this->calibration, 0) == 1;
    if (command == Bytes{3, 4}) {
      this->direction = 0;
      return this->answer_(0x34);
    }
    EXPECT_EQ(command, (Bytes{0x86, 4, 8, command[3], 8, uint8_t(command[3] == 200 ? 200 : 0)}));
    this->move(command[3]);
    if (this->is_lost)
      this->direction = 0xA0;
    if (this->direction == 0)
      return this->answer_(0xB3);  // Already there, but its answer says that it moves
    return this->answer_((last_direction != 0 ? last_direction : this->direction) | 3);
  }
  Bytes answer_(int flags) const { return {0x01, 0x40, 4, 0x15, this->reported_target(), 0, uint8_t(flags)}; }
  /// The one before it while the shutter moves
  uint8_t reported_target() const {
    return this->direction != 0 && this->calibration == 0 ? this->last_target : this->target;
  }
  uint8_t target_flags() const { return this->direction != 0 && this->calibration == 0 ? this->direction | 3 : 0x34; }
  void move(uint8_t to) {
    this->last_target = std::exchange(this->target, to);
    this->direction = this->level == to ? 0 : this->level < to ? 0x90 : 0xA0;
  }
  void act(uint32_t now) override {
    if (std::exchange(this->last_stored, this->stored) != this->stored)
      this->is_lost = true;  // As recorded
    if (this->report_at != 0 && now >= this->report_at && this->send_again == 0) {
      this->report_at = 0;
      this->report(this->status(), 0x85);  // It wants an answer to these
    }
    if (this->direction == 0)
      return;
    const bool is_opening = this->direction == 0x90;
    const float end = this->calibration == 0 && !this->is_lost ? this->target : is_opening ? 200 : 0;
    this->level += (is_opening ? 200 : -200) / 17600.0f;
    if (is_opening != (this->level >= end))
      return;
    this->level = end;
    if (this->calibration == 1 && now < this->turn_at)
      return;
    this->report_at = now;
    if (std::exchange(this->is_lost, false) && this->target != 0) {
      this->direction = 0x90;
    } else if (this->calibration == 0) {
      this->direction = 0;
    } else if (this->calibration == 3) {
      this->calibration = this->direction = 0;
      this->finish_calibration();
    } else {
      this->calibration++;
      this->direction = is_opening ? 0xA0 : 0x90;
    }
  }
  // As recorded. It measured 17.58 s down and 18.26 s up, in steps of 10 ms.
  void finish_calibration() {
    const Bytes pairs{0x01, 0x03, 0x95, 0x41, 0x9D, 0x06, 0x9E, 0xDE, 0x9F, 0x07, 0xA0,
                      0x22, 0xA1, 0x05, 0xA2, 0x00, 0xA3, 0x80, 0xA4, 0x02, 0xB0, 0xFF};
    for (size_t i = 0; i < pairs.size(); i += 2)
      this->memory[{3, 1, pairs[i]}] = pairs[i + 1];
    if (this->paired)
      this->report({0, 0x80, 13, 3, 1, 0x15, 3, 200, 0xC8, 0x3F}, 0x85);
  }
  std::vector<Bytes> received;
  float level{200};
  uint8_t target{200};
  uint8_t last_target{200};
  uint8_t direction{0};
  uint32_t report_at{0};
  uint32_t turn_at{0};
  int last_stored{0};
  int calibration{0};   // It moves up, down, and up again
  bool is_lost{false};  // After a stopped calibration, the next move closes it first, to find out its level
  int ignored{0};
  int hidden{0};  // Answers without its state, and it does nothing
};

class CoverTest : public AccessPointTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->shutter_};
    this->device_ = std::make_unique<Device>(DEVICE, 354, 3);
    this->hub_->register_device(this->device_.get());
    this->cover_ = std::make_unique<HomematicIPCover>(this->device_.get());
    this->add_entity_(this->device_.get(), this->cover_.get());
  }
  void stop_() { this->cover_->make_call().set_command_stop().perform(); }
  void move_(float position) { this->cover_->make_call().set_position(position).perform(); }
  // The last one is sent at once. The next one has to wait.
  void use_all_commands_(float last_position, uint32_t gap = 500) {
    this->radio_.is_polite = true;  // A lost answer would delay a command until the next one replaces it
    this->wait_for_free_commands_();
    for (int i = 0; i < 9; i++) {
      this->move_(i % 2 == 0 ? 0.5f : 0.52f);
      this->run_(500);
    }
    this->move_(last_position);
    this->run_(gap);
  }
  // As if it was opened by hand long ago
  void open_(FakeShutter &shutter) {
    this->run_(20000);
    delay(10 * 60 * 1000);
    this->run_(1000);
    shutter.level = shutter.target = 200;
    shutter.received.clear();
  }
  // Returns the time until the shutter gets it
  uint32_t stop_and_wait_() {
    this->shutter_.received.clear();
    const uint32_t started = millis();  // Sending takes time, too
    this->stop_();
    this->run_until_(
        [this] { return !this->shutter_.received.empty() && this->shutter_.received.back() == Bytes{3, 4}; });
    return millis() - started;
  }
  /// Pairs the shutter, and then the other device.
  void pair_second_(FakeDevice &device) {
    this->pair_(this->shutter_);
    this->radio_.devices.push_back(&device);
    this->hub_->pair(255, QR_CODE_2);
    device.next_request = millis() + 1;
    this->run_(15000);
    ASSERT_TRUE(device.paired);
  }
  FakeShutter shutter_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIPCover> cover_;
};

TEST_F(CoverTest, MovesToAPosition) {
  this->pair_(this->shutter_);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  this->move_(0.5f);
  this->run_(3000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
  this->run_(8000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 100);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);
  this->move_(0.7f);
  this->run_(2000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_OPENING);
  this->run_(5000);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.7f);
  EXPECT_EQ(this->shutter_.commands, 2);
}

TEST_F(CoverTest, Stops) {
  this->pair_(this->shutter_);
  this->move_(0);
  this->run_(5000);
  this->stop_();
  this->run_(3000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  EXPECT_NEAR(this->cover_->position, 0.7f, 0.03f);
  EXPECT_TRUE(this->cover_->get_traits().get_supports_stop());  // Otherwise Home Assistant has no button for it
}

// Also while the move is on its way, or waits to be sent again
TEST_F(CoverTest, NothingFollowsAStop) {
  this->pair_(this->shutter_);
  for (uint32_t pause = 0; pause < 400; pause += 7) {
    this->run_(1000);
    this->shutter_.level = this->shutter_.target = 200;
    this->radio_.lose_from_access_point = pause % 3;
    this->move_(0);
    this->run_(pause);
    this->stop_();
    this->run_(5000);
    ASSERT_EQ(this->shutter_.received.back(), (Bytes{3, 4})) << pause;
    ASSERT_EQ(this->shutter_.direction, 0) << pause;
    ASSERT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE) << pause;
    delay(60 * 60 * 1000);
  }
}

// Not with the reply to the move, and not for long with the first report 0.8 s later
TEST_F(CoverTest, AStopDoesNotCollide) {
  this->pair_(this->shutter_);
  std::vector<uint32_t> times;
  int late = 0;
  for (uint32_t pause = 0; pause < 1000; pause += 5) {
    this->open_(this->shutter_);
    this->shutter_.repeated = 0;
    this->move_(0);
    this->run_(pause);
    const uint32_t time = this->stop_and_wait_();
    late += pause < 750 && (time >= 220 || this->shutter_.repeated != 0);
    times.push_back(time);
    this->run_(3000);
    EXPECT_EQ(this->shutter_.direction, 0) << pause;
  }
  EXPECT_LE(late, 2);  // Of 150, as the computer can be busy for a moment
  std::ranges::sort(times);
  EXPECT_LT(times[times.size() * 95 / 100], 400u);
}

// Its stop replaces the move, so the lost frame of the move says nothing about the shutter
TEST_F(CoverTest, AStopThatInterruptsItsOwnMoveIsNoFailure) {
  this->pair_(this->shutter_);
  this->device_->set_contact_publisher(count_lost_contact);
  for (uint32_t pause = 1; pause < 150; pause += 10) {
    this->open_(this->shutter_);
    lost_contacts = 0;
    this->radio_.lose_from_access_point = 1;
    this->move_(0);
    const std::string log = logged([this, pause] {
      this->run_(pause);
      this->stop_and_wait_();
      this->run_(5000);
    });
    EXPECT_FALSE(reports_failure(log)) << pause << log;
    EXPECT_EQ(lost_contacts, 0) << pause;
  }
}

TEST_F(CoverTest, ALostMoveIsNotSentAgainAfterAStop) {
  this->pair_(this->shutter_);
  for (uint32_t pause = 1; pause < 150; pause += 10) {
    this->open_(this->shutter_);
    this->radio_.lose_from_access_point = 1;
    this->move_(0);
    this->run_(pause);
    EXPECT_LT(this->stop_and_wait_(), 220u) << pause;
    this->run_(5000);
    EXPECT_EQ(this->shutter_.received, std::vector<Bytes>({{3, 4}})) << pause;
  }
}

// A report of another shutter blocks it only for a moment, but the radio waits up to 2 s if it always finds a signal
TEST_F(CoverTest, AStopTriesABusyChannelAgain) {
  this->pair_(this->shutter_);
  for (const auto &[busy, wait] : {std::pair<uint32_t, uint32_t>{50, 300}, {2500, 3000}}) {
    this->open_(this->shutter_);
    this->move_(0);
    this->run_(3000);
    this->radio_.jammed = true;
    this->stop_();
    this->run_(busy);
    this->radio_.jammed = false;
    this->run_(wait);
    EXPECT_EQ(this->shutter_.direction, 0) << busy;
  }
}

// After any number of moves, so also when the last free one is used up
TEST_F(CoverTest, AStopIsNeverLimited) {
  this->pair_(this->shutter_);
  for (int before = 1; before < 25; before++) {
    this->open_(this->shutter_);
    for (int i = 0; i < before; i++) {
      this->move_(i % 2 == 0 ? 0.1f : 0.9f);
      this->run_(i < before - 1 ? 150 : before);  // Also before the last one was sent
    }
    EXPECT_LT(this->stop_and_wait_(), 2000u) << before;
    this->run_(100000);
    EXPECT_EQ(this->shutter_.received.back(), (Bytes{3, 4})) << before;
    EXPECT_EQ(this->shutter_.direction, 0) << before;
  }
}

// Although nobody replies
TEST_F(CoverTest, StopsDoNotDelayTheNextMove) {
  this->pair_(this->shutter_);
  for (int i = 0; i < 12; i++) {
    this->move_(i % 2 / 10.0f);
    this->run_(1500);
  }
  this->shutter_.paired = false;
  for (int i = 0; i < 60; i++) {
    this->stop_();
    this->run_(1000);
  }
  this->shutter_.paired = true;
  this->shutter_.received.clear();
  this->move_(0.9f);
  this->run_(35000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 180);
}

// The move comes later, but still after the stop, also if that was ignored first
TEST_F(CoverTest, AMoveThatHasToWaitDoesNotReplaceAStop) {
  this->pair_(this->shutter_);
  for (const bool only_confirms : {false, true}) {
    for (const bool is_ignored : {false, true}) {
      this->shutter_.only_confirms = false;
      this->open_(this->shutter_);
      for (int i = 0; i < 10; i++) {
        this->move_(i % 2 / 10.0f);  // It moves down all the time
        this->run_(1500);
      }
      this->shutter_.only_confirms = only_confirms;
      this->shutter_.ignored = is_ignored;
      this->shutter_.received.clear();
      this->stop_();
      this->move_(0.9f);
      this->run_(5000);
      EXPECT_EQ(this->shutter_.received, std::vector<Bytes>(1 + is_ignored, Bytes{3, 4}));
      EXPECT_EQ(this->shutter_.direction, 0);
      this->run_(40000);
      EXPECT_EQ(this->shutter_.received.back(), (Bytes{0x86, 4, 8, 180, 8, 0}));
      EXPECT_FLOAT_EQ(this->shutter_.level, 180);
    }
  }
}

// By an automation that got stuck
TEST_F(CoverTest, MovesRepliesAndAnswersLeaveAirtimeForAStop) {
  this->pair_(this->shutter_);
  this->shutter_.report(this->shutter_.status());
  const Bytes recorded = to_packet(this->shutter_.last);
  for (int i = 0; i < 5000; i++) {  // Someone sends it again and again
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(60);
  }
  for (int i = 0; i < 1000; i++) {
    this->device_->send_next_step({0x86, 4, 8, uint8_t(i % 2 * 100), 8, 0});  // Unlike a move, it is not limited
    this->run_(300);
  }
  for (int i = 0; i < 200; i++) {
    this->shutter_.report(this->shutter_.status(), 0x85);
    this->run_(500);
  }
  this->shutter_.received.clear();
  this->move_(0);
  this->run_(1000);
  EXPECT_TRUE(this->shutter_.received.empty());
  // Also with an answer that has to be sent before it
  for (int i = 0; i < 5; i++) {
    this->shutter_.report(this->shutter_.status(), 0x85);
    this->run_(40);
    // It gives up at some point, as no airtime is left to acknowledge its reports
    this->shutter_.send_again = this->shutter_.report_at = 0;
    EXPECT_LT(this->stop_and_wait_(), 10000u) << i;
    this->run_(500);
  }
}

TEST_F(CoverTest, StopsLeaveAirtimeForAnswers) {
  this->pair_(this->shutter_);
  for (int i = 0; i < 1000; i++) {
    this->stop_();
    this->run_(300);
  }
  this->shutter_.received.clear();
  this->stop_();
  this->run_(1000);
  EXPECT_TRUE(this->shutter_.received.empty());
  this->shutter_.answers.clear();
  for (int i = 0; i < 60; i++) {
    this->shutter_.report(this->shutter_.status(), 0x85);
    this->run_(500);
  }
  EXPECT_EQ(this->shutter_.answers.size(), 60u);
}

TEST_F(CoverTest, TheLastPositionOfASliderCounts) {
  this->pair_(this->shutter_);
  for (int i = 0; i <= 20; i++)
    this->move_(i / 20.0f / 2);
  this->run_(2000);
  EXPECT_EQ(this->shutter_.commands, 1);
  EXPECT_EQ(this->shutter_.target, 100);
}

// A second command would make a real shutter miss its target at first
TEST_F(CoverTest, TurnsAroundWithOneCommand) {
  this->pair_(this->shutter_);
  this->move_(0);
  this->run_(5000);
  this->move_(1);
  this->run_(1000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_OPENING);
  this->run_(15000);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  EXPECT_EQ(this->shutter_.commands, 2);
}

TEST_F(CoverTest, RoundsThePosition) {
  this->pair_(this->shutter_);
  this->move_(0.5549f);
  this->run_(15000);
  EXPECT_EQ(this->shutter_.received.back(), (Bytes{0x86, 4, 8, 111, 8, 0}));
  this->move_(0.5521f);
  this->run_(15000);
  EXPECT_EQ(this->shutter_.received.back(), (Bytes{0x86, 4, 8, 110, 8, 0}));
}

TEST_F(CoverTest, SendsAPositionAgainThatTheAnswerDoesNotConfirm) {
  this->pair_(this->shutter_);
  this->shutter_.hidden = 1;
  this->move_(0.5f);
  this->run_(500);
  EXPECT_EQ(this->shutter_.commands, 1);
  this->run_(15000);
  EXPECT_EQ(this->shutter_.commands, 2);
}

TEST_F(CoverTest, SendsAnIgnoredPositionAgain) {
  this->pair_(this->shutter_);
  this->shutter_.ignored = 1;
  this->move_(0.5f);
  this->run_(15000);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);
  EXPECT_EQ(this->shutter_.commands, 2);
  // All of them
  this->shutter_.ignored = 1000;
  this->move_(0);
  this->run_(60000);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);
  EXPECT_EQ(this->shutter_.commands, 4);
}

// Otherwise a stop could have only one attempt
TEST_F(CoverTest, SendsAnIgnoredCommandAgainAfterAnotherIgnoredOne) {
  this->pair_(this->shutter_);
  this->shutter_.ignored = 2;
  this->move_(0);
  this->run_(1000);
  EXPECT_EQ(this->shutter_.commands, 1);
  this->move_(0.5f);
  this->run_(20000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 100);
  EXPECT_EQ(this->shutter_.commands, 3);
}

// The attempts that fail while the stop already waits are those of the move
TEST_F(CoverTest, AStopHasAllItsAttemptsAlsoWhileAMoveFails) {
  this->pair_(this->shutter_);
  this->move_(0);
  this->run_(3000);
  this->radio_.lose_from_access_point = 4;
  this->move_(0.1f);
  this->run_(100);
  this->stop_();
  this->shutter_.ignored = 1;
  this->run_(10000);
  EXPECT_EQ(this->shutter_.received.back(), (Bytes{3, 4}));
  EXPECT_EQ(this->shutter_.ignored, 0);
  EXPECT_GT(this->shutter_.level, 100);
  EXPECT_EQ(this->shutter_.commands, 3);
}

TEST_F(CoverTest, SendsAPositionOnceAlsoIfItIsThereAlready) {
  this->pair_(this->shutter_);
  this->move_(1);
  this->run_(10000);
  EXPECT_EQ(this->shutter_.commands, 1);
}

TEST_F(CoverTest, SendsAnIgnoredStopAgain) {
  this->pair_(this->shutter_);
  this->move_(0);
  this->run_(3000);
  this->shutter_.ignored = 1;
  this->stop_();
  this->run_(30000);
  EXPECT_GT(this->cover_->position, 0.5f);
}

// The device first says that it is fine, and only its state shows that it still moves
TEST_F(CoverTest, SendsAConfirmedStopAgainThatChangedNothing) {
  this->pair_(this->shutter_);
  this->shutter_.only_confirms = true;
  this->move_(0);
  this->run_(1000);
  this->shutter_.ignored = 1;
  this->stop_();
  this->run_(5000);
  EXPECT_EQ(this->shutter_.direction, 0);
  EXPECT_EQ(this->shutter_.commands, 3);
}

TEST_F(CoverTest, DoesNotMoveAfterARestart) {
  this->pair_(this->shutter_);
  this->move_(0.5f);
  this->run_(20000);
  this->restart_();
  this->run_(10000);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);
  EXPECT_EQ(this->shutter_.commands, 1);
}

TEST_F(CoverTest, FollowsItsButtons) {
  this->pair_(this->shutter_);
  this->shutter_.move(0);
  this->shutter_.report(this->shutter_.status(), 0x85);
  this->run_(500);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
  this->run_(20000);
  EXPECT_FLOAT_EQ(this->cover_->position, 0);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
}

TEST_F(CoverTest, AMoveThatWaitsDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->shutter_);
  for (const bool by_hand : {true, false}) {
    this->use_all_commands_(0.52f);
    this->run_(12000);
    ASSERT_EQ(this->shutter_.direction, 0);
    this->shutter_.received.clear();
    this->move_(1);
    this->run_(500);
    ASSERT_TRUE(this->shutter_.received.empty());
    if (by_hand) {
      this->shutter_.move(0);
      this->shutter_.report(this->shutter_.status(), 0x85);
    }
    this->run_(50000);
    EXPECT_FLOAT_EQ(this->shutter_.level, by_hand ? 0 : 200);
    EXPECT_FLOAT_EQ(this->cover_->position, by_hand ? 0 : 1);
  }
}

TEST_F(CoverTest, AMoveThatWaitsIsDroppedWhenSomeoneStopsTheShutter) {
  this->pair_(this->shutter_);
  for (const bool by_hand : {true, false}) {
    this->use_all_commands_(0);
    this->move_(1);
    this->run_(2000);
    ASSERT_EQ(this->shutter_.direction, 0xA0);
    if (by_hand) {
      this->shutter_.direction = 0;
      this->shutter_.report(this->shutter_.status(), 0x85);
    }
    const float level = this->shutter_.level;
    this->run_(50000);
    EXPECT_FLOAT_EQ(this->shutter_.level, by_hand ? level : 200);
  }
}

// Without a report that it stopped in between. The command that waits could be sent before it gets there.
TEST_F(CoverTest, AMoveThatWaitsIsDroppedWhenSomeoneTurnsTheShutterAround) {
  this->pair_(this->shutter_);
  for (const bool is_opening : {false, true}) {
    SCOPED_TRACE(is_opening);
    this->shutter_.level = this->shutter_.target = is_opening ? 0 : 200;  // So that it is on its way for long
    this->use_all_commands_(is_opening ? 1 : 0);
    this->move_(0.3f);
    this->run_(11000);
    ASSERT_EQ(this->shutter_.direction, is_opening ? 0x90 : 0xA0);
    const int commands = this->shutter_.commands;
    this->shutter_.move(is_opening ? 0 : 200);
    this->shutter_.report(this->shutter_.status(), 0x85);
    this->run_(60000);
    EXPECT_EQ(this->shutter_.commands, commands);
    EXPECT_FLOAT_EQ(this->shutter_.level, is_opening ? 0 : 200);
  }
}

// The hub turned it around, but a report from before comes after the answer. Then one shows the new direction.
TEST_F(CoverTest, ALateReportAfterACommandIsNotByHand) {
  this->pair_(this->shutter_);
  for (const bool is_opening : {false, true}) {
    SCOPED_TRACE(is_opening);
    this->radio_.is_polite = true;
    this->wait_for_free_commands_();
    this->move_(0.5f);
    this->run_(20000);
    this->wait_for_free_commands_();
    for (int i = 0; i < 9; i++) {
      this->move_(is_opening ? 0 : 1);
      this->run_(300);
    }
    this->run_(1000);
    ASSERT_EQ(this->shutter_.direction, is_opening ? 0xA0 : 0x90);
    const Bytes before = this->shutter_.status();
    this->move_(is_opening ? 1 : 0);
    this->run_(300);
    ASSERT_EQ(this->shutter_.direction, is_opening ? 0x90 : 0xA0);
    this->move_(0.3f);
    this->run_(100);
    ASSERT_TRUE(this->device_->has_waiting_command());
    this->shutter_.report(before, 0x85);
    this->run_(3000);
    EXPECT_TRUE(this->device_->has_waiting_command());
    this->run_(60000);
    EXPECT_FLOAT_EQ(this->shutter_.level, 60);
  }
}

// Its state says nothing new about the last move, which was answered long ago
TEST_F(CoverTest, AMoveThatWaitsIsDroppedByHandAlsoAfterAQuestion) {
  this->pair_(this->shutter_);
  this->use_all_commands_(0);
  this->move_(1);
  this->run_(2000);
  this->device_->request_status();
  this->run_(1000);
  ASSERT_EQ(this->shutter_.direction, 0xA0);
  this->shutter_.direction = 0;
  this->shutter_.report(this->shutter_.status(), 0x85);
  const float level = this->shutter_.level;
  this->run_(50000);
  EXPECT_FLOAT_EQ(this->shutter_.level, level);
}

// The second command came before the first one was confirmed
TEST_F(CoverTest, AMoveThatWaitsAfterAQuickCommandDoesNotUndoWhatSomeoneDidByHand) {
  this->pair_(this->shutter_);
  for (const bool stops : {false, true}) {
    for (const uint32_t gap : {20, 60, 100, 300}) {
      SCOPED_TRACE(::testing::Message() << stops << " after " << gap);
      if (stops) {
        this->use_all_commands_(0);
        this->run_(3000);
        this->stop_();
        this->run_(gap);
      } else {
        this->use_all_commands_(0.52f, gap);
      }
      this->move_(1);
      this->run_(12000);
      ASSERT_EQ(this->shutter_.direction, 0);
      this->shutter_.move(0);
      this->shutter_.report(this->shutter_.status(), 0x85);
      this->run_(60000);
      EXPECT_FLOAT_EQ(this->shutter_.level, 0);
    }
  }
}

// As recorded, it turns its slats after the move. Then only the other channel moves all the time.
TEST_F(CoverTest, TurningTheSlatsIsNotByHand) {
  this->pair_(this->shutter_);
  this->use_all_commands_(0);
  this->move_(1);
  this->run_(2000);
  for (const auto &[slats, flags] : {std::pair<uint8_t, uint8_t>{0xC8, 0x3F}, {0x5A, 0xAF}}) {
    this->shutter_.report({0x02, 0x80, 0x15, 3, 103, slats, flags, 4, 0, 0, 0x93}, 0x85);
    this->run_(500);
  }
  this->run_(50000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 200);
}

// In case the slats turn the other way after a move. The level can be one step beside the target.
TEST_F(CoverTest, TurningTheSlatsTheOtherWayIsNotByHand) {
  this->pair_(this->shutter_);
  this->shutter_.level = this->shutter_.target = 0;
  this->use_all_commands_(0.9f);
  this->move_(0.3f);
  this->run_(2000);
  for (const uint8_t flags : {0x9F, 0xAF}) {
    this->shutter_.report({0x02, 0x80, 0x15, 3, 179, 0x5A, flags, 4, 180, 0, 0x93}, 0x85);
    this->run_(500);
  }
  EXPECT_TRUE(this->device_->has_waiting_command());
  this->run_(60000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 60);
}

// The hub then does not know which command the shutter carries out
TEST_F(CoverTest, TheEndOfAMoveIsNotByHand) {
  this->pair_(this->shutter_);
  for (const int gap : {20, 60, 100}) {  // The next one is there before or after the answer
    this->use_all_commands_(0, gap);
    this->move_(1);
    this->run_(60000);
    EXPECT_FLOAT_EQ(this->shutter_.level, 200) << gap;
  }
}

TEST_F(CoverTest, TheEndOfAMoveIsNotByHandAlthoughTheNextOneWasLost) {
  this->pair_(this->shutter_);
  this->radio_.is_polite = true;
  this->wait_for_free_commands_();
  for (int i = 0; i < 8; i++) {
    this->move_(i % 2 == 0 ? 1 : 0.98f);
    this->run_(500);
  }
  this->move_(0.1f);
  this->run_(2000);  // Else it would repeat its report until the hub gets it, and a new contact allows a command
  this->radio_.loss = 1;
  this->move_(1);
  this->run_(6000);
  this->radio_.loss = 0;
  this->move_(0);
  this->run_(1000);
  ASSERT_EQ(this->shutter_.direction, 0xA0);
  ASSERT_EQ(this->shutter_.target, 20);  // The last move waits
  this->run_(60000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 0);
}

TEST_F(CoverTest, SendsAnIgnoredCalibrationAgain) {
  this->pair_(this->shutter_);
  this->shutter_.ignored = 1;
  this->device_->calibrate();
  this->run_(5000);
  EXPECT_NE(this->shutter_.calibration, 0);
  EXPECT_EQ(this->shutter_.commands, 2);
}

// Whatever the other channel says
TEST_F(CoverTest, OnlyItsStateConfirmsACalibration) {
  const Command command{0x87, 3, 6, 1};
  const auto is_ignored = [&](const Bytes &message) { return this->cover_->on_status({message, command, true}); };
  EXPECT_FALSE(is_ignored({5, 1, 0x02, 0x40, 0x15, 3, 0xFF, 0xFF, 0x9F}));
  EXPECT_FALSE(is_ignored({5, 1, 0x02, 0x40, 0x15, 3, 0xFF, 0xFF, 0x9F, 4, 0, 0, 0x30}));
  EXPECT_TRUE(is_ignored({5, 1, 0x02, 0x40, 0x15, 3, 200, 0xC8, 0x3F, 4, 0, 0, 0x90}));
  EXPECT_TRUE(is_ignored({5, 1, 0x01, 0x40, 4, 0x15, 0, 0, 0x97}));
  EXPECT_FALSE(is_ignored({}));  // The command was lost
}

TEST_F(CoverTest, Calibrates) {
  this->pair_(this->shutter_);
  this->move_(0.3f);
  this->run_(15000);
  this->shutter_.only_confirms = true;  // As recorded. The hub then asks for its state.
  this->device_->calibrate();
  this->run_(500);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_OPENING);
  this->run_(2500);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_OPENING);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);  // Not known
  this->run_until_([this] { return this->shutter_.calibration == 2; });
  this->run_(1000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  this->run_(40000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  EXPECT_EQ(this->shutter_.commands, 2);
}

TEST_F(CoverTest, FindsItsPositionAfterAStoppedCalibration) {
  this->pair_(this->shutter_);
  this->move_(0);
  this->run_(20000);
  this->device_->calibrate();
  this->run_(5000);
  this->stop_();
  this->run_(3000);
  EXPECT_EQ(this->shutter_.direction, 0);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);  // Not known
  this->move_(0.3f);
  this->run_(2000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
  this->run_(20000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 60);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.3f);
  EXPECT_EQ(this->shutter_.commands, 4);
}

// Home Assistant offers to open and to close it only if it is neither fully open nor closed
TEST_F(CoverTest, CanMoveBothWaysUntilItsPositionIsKnown) {
  EXPECT_FALSE(this->cover_->is_fully_open());
  EXPECT_FALSE(this->cover_->is_fully_closed());
}

// The shutter reports nothing by itself then
TEST_F(CoverTest, ShowsThatASettingMadeItForgetItsPosition) {
  this->pair_(this->shutter_);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  Setting slat_time{this->device_.get(), 3, 1, 163, 2};
  slat_time.set(0);
  this->run_(3000);
  EXPECT_EQ(this->shutter_.stored, 1);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);
  this->move_(1);
  this->run_(60000);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  EXPECT_EQ(this->shutter_.received.back(), (Bytes{0x86, 4, 8, 200, 8, 200}));
}

// Other devices only see this, not the members
TEST_F(CoverTest, PublishesOnceForEachReport) {
  this->pair_(this->shutter_);
  std::vector<std::pair<float, cover::CoverOperation>> published;
  this->cover_->add_on_state_callback(
      [&] { published.emplace_back(this->cover_->position, this->cover_->current_operation); });
  this->shutter_.answers.clear();
  this->move_(0.5f);
  this->run_(15000);
  // Sent every hour, without the state
  this->shutter_.report({0, 0x80, 0, 0, 1, 4, 6, 0, 0, 0x16, 7, 0, 0, 0});
  this->run_(1000);
  ASSERT_EQ(published.size(), 2u);
  EXPECT_LT(published[0].first, 1);
  EXPECT_EQ(published[0].second, cover::COVER_OPERATION_CLOSING);
  EXPECT_FLOAT_EQ(published[1].first, 0.5f);
  EXPECT_EQ(published[1].second, cover::COVER_OPERATION_IDLE);
  EXPECT_EQ(this->shutter_.answers.size(), 2u);
}

TEST_F(CoverTest, SendsAnIgnoredPositionAgainWhileItCalibrates) {
  this->pair_(this->shutter_);
  this->move_(0.5f);
  this->run_(15000);
  this->device_->calibrate();
  this->run_(3000);
  this->shutter_.ignored = 1;
  this->move_(0.5f);
  this->run_(40000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 100);
}

// As recorded after a calibration: only the other channel shows that it is on its way
TEST_F(CoverTest, OnlyItsTargetConfirmsAPosition) {
  const Command command{0x86, 4, 8, 140, 8, 0};
  EXPECT_FALSE(
      this->cover_->on_status({Bytes{5, 1, 0x22, 0x80, 0x15, 3, 200, 0xC8, 0x3F, 4, 100, 0, 0x93}, command, true}));
}

TEST_F(CoverTest, ALostCommandIsNotCarriedOutLater) {
  this->pair_(this->shutter_);
  const std::function<void()> commands[] = {[this] { this->move_(0); }, [this] { this->stop_(); },
                                            [this] { this->device_->calibrate(); }};
  for (const auto &command : commands) {
    this->radio_.loss = 1;
    command();
    this->run_(60000);
    this->radio_.loss = 0;
    this->shutter_.request_counter();
    this->run_(10000);
    EXPECT_EQ(this->shutter_.commands, 0);
  }
}

TEST_F(CoverTest, EveryCommandWorksWhenTheFirstFramesAreLost) {
  this->pair_(this->shutter_);
  for (const bool from_shutter : {false, true}) {
    for (int lost = 1; lost <= 5; lost++) {
      SCOPED_TRACE(::testing::Message() << lost << (from_shutter ? " from the shutter" : " to the shutter"));
      int &lose = from_shutter ? this->radio_.lose_from_device : this->radio_.lose_from_access_point;
      lose = lost;
      this->move_(0);
      this->run_(5000);
      EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
      lose = lost;
      this->stop_();
      this->run_(5000);
      EXPECT_EQ(this->shutter_.direction, 0);
      EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
      lose = lost;
      this->device_->calibrate();
      this->run_(5000);
      EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_OPENING);
      this->run_(60000);
      EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
      EXPECT_FLOAT_EQ(this->cover_->position, 1);
    }
  }
}

TEST_F(CoverTest, FollowsAMoveThroughARestart) {
  this->pair_(this->shutter_);
  this->move_(0);
  this->run_(3000);
  this->restart_(0);
  this->run_(2000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
  EXPECT_NEAR(this->cover_->position, 0.8f, 0.05f);
  this->run_(20000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  EXPECT_FLOAT_EQ(this->cover_->position, 0);
  EXPECT_EQ(this->shutter_.commands, 1);
}

TEST_F(CoverTest, FollowsACalibrationThroughARestart) {
  this->pair_(this->shutter_);
  this->device_->calibrate();
  this->run_(3000);
  this->restart_(0);
  this->run_(2000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_OPENING);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);  // Not known
  this->run_(60000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  EXPECT_EQ(this->shutter_.commands, 1);
}

// The generated publishers are plain functions
static std::vector<float> times;     // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static std::vector<float> times_up;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class RunningTimeTest : public CoverTest {
 public:
  bool on_status(const Status &status) {
    return this->time_->read_if_needed(status) || this->time_up_->read_if_needed(status);
  }

 protected:
  void create() override {
    CoverTest::create();
    times.clear();
    times_up.clear();
    this->time_ = std::make_unique<Setting>(this->device_.get(), 3, 1, 0x9D, 2);
    this->time_->set_value_publisher([](uint16_t value) { times.push_back(decode_running_time(value)); });
    this->time_up_ = std::make_unique<Setting>(this->device_.get(), 3, 1, 0x9F, 2);
    this->time_up_->set_value_publisher([](uint16_t value) { times_up.push_back(decode_running_time(value)); });
    this->add_entity_(this->device_.get(), this);
  }
  void set_time_(float seconds) {
    this->time_->set_running_time(seconds);
    this->run_(3000);
  }
  uint16_t stored_time_(uint8_t index = 0x9D) { return this->shutter_.stored_value(3, 1, index); }
  void reset_and_pair_() {
    this->shutter_.memory.clear();
    this->pair_again_();
  }
  void pair_again_() {
    this->shutter_.forget();
    this->hub_->pair(1, QR_CODE);
    this->shutter_.next_request = this->radio_.now + 1;
    this->run_(15000);
    ASSERT_TRUE(this->shutter_.paired);
  }

  std::unique_ptr<Setting> time_;
  std::unique_ptr<Setting> time_up_;
};

// The shutter may have measured its times already
TEST_F(RunningTimeTest, SendsNoneThatNobodySet) {
  this->pair_(this->shutter_);
  EXPECT_EQ(this->shutter_.stored, 0);
  EXPECT_TRUE(times.empty());
  this->set_time_(20);
  EXPECT_EQ(this->stored_time_(), 0x40C8);
  EXPECT_EQ(times, (std::vector<float>{20}));
}

TEST_F(RunningTimeTest, ReadsBothOnceAfterEachStart) {
  this->shutter_.finish_calibration();
  this->pair_(this->shutter_);
  for (int starts = 1; starts <= 2; starts++) {
    this->shutter_.report(this->shutter_.status());
    this->run_(10000);
    EXPECT_EQ(times, (std::vector<float>{17.58f}));
    EXPECT_EQ(times_up, (std::vector<float>{18.26f}));
    EXPECT_EQ(this->shutter_.reads, starts);
    this->restart_();
  }
  EXPECT_EQ(this->shutter_.stored, 0);
}

// Else the shutter would get the old one after a reset
TEST_F(RunningTimeTest, SeesACalibrationThatEndedWhileTheHubWasOff) {
  this->shutter_.finish_calibration();
  this->pair_(this->shutter_);
  this->set_time_(20);  // Both are known, so only the start is a reason to ask
  this->radio_.loss = 1;
  this->shutter_.finish_calibration();
  this->run_(3000);
  this->shutter_.send_again = 0;  // The shutter gives up
  this->radio_.loss = 0;
  this->restart_();
  EXPECT_EQ(times, (std::vector<float>{20}));
  this->run_(10000);
  EXPECT_EQ(times, (std::vector<float>{20, 17.58f}));
  this->reset_and_pair_();
  EXPECT_EQ(this->stored_time_(), 0x06DE);
}

TEST_F(RunningTimeTest, HalfATimeDoesNotCount) {
  this->shutter_.finish_calibration();
  this->shutter_.memory.erase({3, 1, 0x9E});
  this->pair_(this->shutter_);
  this->shutter_.report(this->shutter_.status());
  this->run_(10000);
  EXPECT_TRUE(times.empty());
  EXPECT_EQ(times_up, (std::vector<float>{18.26f}));
  EXPECT_EQ(this->shutter_.reads, 1);  // It would be the same again
}

// Its state does not show this
TEST_F(RunningTimeTest, SeesACalibrationThatEndsWhenTheShutterIsBack) {
  this->pair_(this->shutter_);
  this->set_time_(20);
  this->radio_.loss = 1;
  this->device_->request_status();
  this->run_(10000);
  this->radio_.loss = 0;
  this->shutter_.finish_calibration();
  this->run_(3000);
  EXPECT_EQ(times, (std::vector<float>{20, 17.58f}));
}

// It can be another shutter
TEST_F(RunningTimeTest, IsReadAgainAfterPairing) {
  this->pair_(this->shutter_);
  EXPECT_EQ(this->shutter_.reads, 1);
  EXPECT_TRUE(times.empty());
  this->shutter_.memory = {{{3, 1, 0x9D}, 0x06}, {{3, 1, 0x9E}, 0xDE}};
  this->pair_again_();
  EXPECT_EQ(times, (std::vector<float>{17.58f}));
}

TEST_F(RunningTimeTest, ACalibrationReplacesATimeForever) {
  this->pair_(this->shutter_);
  this->set_time_(20);
  this->device_->calibrate();
  this->run_(3000);
  this->restart_(0);  // The hub does not have to see the start
  EXPECT_EQ(times, (std::vector<float>{20}));
  this->run_(60000);
  ASSERT_EQ(this->shutter_.calibration, 0);
  EXPECT_EQ(times, (std::vector<float>{20, 17.58f}));
  EXPECT_EQ(times_up, (std::vector<float>{18.26f}));
  this->restart_();
  EXPECT_EQ(times, (std::vector<float>{17.58f}));
  this->reset_and_pair_();
  // Exactly what it measured, although the number has larger steps
  EXPECT_EQ(this->stored_time_(), 0x06DE);
  EXPECT_EQ(this->stored_time_(0x9F), 0x0722);
  this->set_time_(20);  // Works as before
  EXPECT_EQ(this->stored_time_(), 0x40C8);
  EXPECT_EQ(times.back(), 20);
}

TEST_F(RunningTimeTest, IsSentAgainAfterAStoppedCalibration) {
  this->pair_(this->shutter_);
  this->set_time_(20);
  this->device_->calibrate();
  this->run_(5000);
  this->stop_();
  this->run_(5000);
  EXPECT_EQ(times.back(), 20);
  this->reset_and_pair_();
  EXPECT_EQ(this->stored_time_(), 0x40C8);
}

TEST_F(RunningTimeTest, CanBeCalibratedAgainWhileItIsRead) {
  this->pair_(this->shutter_);
  for (uint32_t pause = 0; pause < 500; pause += 20) {
    delay(60 * 60 * 1000);
    this->set_time_(20);
    this->shutter_.finish_calibration();
    this->run_(pause);
    this->device_->calibrate();
    this->run_(5000);
    this->shutter_.memory[{3, 1, 0x9E}] = 0;
    this->run_(60000);
    ASSERT_EQ(this->shutter_.calibration, 0);
    ASSERT_EQ(times.back(), 17.58f) << pause;
  }
}

// The shutter gets it after the calibration, so it has it then
TEST_F(RunningTimeTest, OneThatWaitsIsNotForgotten) {
  this->pair_(this->shutter_);
  this->shutter_.only_acknowledges = true;
  this->set_time_(20);
  this->shutter_.only_acknowledges = false;
  this->shutter_.finish_calibration();
  this->run_(20000);
  EXPECT_EQ(this->stored_time_(), 0x40C8);
  EXPECT_EQ(times, (std::vector<float>{20}));
  EXPECT_EQ(times_up, (std::vector<float>{18.26f}));
}

TEST_F(RunningTimeTest, OneThatIsSetWhileItIsReadCounts) {
  this->pair_(this->shutter_);
  for (uint32_t pause = 0; pause < 700; pause += 5) {
    delay(60 * 60 * 1000);
    this->shutter_.finish_calibration();
    this->run_(pause);
    this->time_->set_running_time(20);
    this->run_(5000);
    ASSERT_EQ(this->stored_time_(), 0x40C8) << pause;
    ASSERT_EQ(times.back(), 20) << pause;
    ASSERT_EQ(times_up.back(), 18.26f) << pause;
  }
}

TEST_F(RunningTimeTest, IsReadWhenFramesAreLost) {
  this->pair_(this->shutter_);
  for (const bool from_shutter : {false, true}) {
    for (int lost = 1; lost <= 4; lost++) {
      for (uint32_t pause = 100; pause < 900; pause += 50) {
        delay(60 * 60 * 1000);
        this->set_time_(20);
        this->shutter_.finish_calibration();
        this->run_(pause);
        (from_shutter ? this->radio_.lose_from_device : this->radio_.lose_from_access_point) = lost;
        this->run_(20000);
        // What is left would hit the next round, which has to start without losses
        this->radio_.lose_from_device = this->radio_.lose_from_access_point = 0;
        ASSERT_EQ(times.back(), 17.58f) << from_shutter << lost << " " << pause;
        ASSERT_EQ(times_up.back(), 18.26f) << from_shutter << lost << " " << pause;
      }
    }
  }
}

TEST_F(RunningTimeTest, IsReadAlsoIfTheHubRestartsMeanwhile) {
  this->pair_(this->shutter_);
  for (uint32_t after = 100; after < 900; after += 20) {
    delay(60 * 60 * 1000);
    this->set_time_(20);
    this->shutter_.finish_calibration();
    this->restart_(after);
    this->run_(10000);
    ASSERT_EQ(times.back(), 17.58f) << after;
    ASSERT_EQ(times_up.back(), 18.26f) << after;
  }
}

TEST_F(RunningTimeTest, IsReadWhenTheShutterIsBack) {
  this->pair_(this->shutter_);
  this->set_time_(20);
  this->shutter_.only_acknowledges = true;
  this->shutter_.finish_calibration();
  this->run_(500);
  this->radio_.loss = 1;
  this->run_(60000);
  const size_t sent = this->radio_.sent.size();
  this->run_(600000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  this->radio_.loss = 0;
  this->shutter_.only_acknowledges = false;
  this->shutter_.report(this->shutter_.status());
  this->run_(10000);
  EXPECT_EQ(times, (std::vector<float>{20, 17.58f}));
}

TEST_F(RunningTimeTest, TheOldOneIsNotSentIfTheNewOneCannotBeRead) {
  this->pair_(this->shutter_);
  this->set_time_(20);
  this->shutter_.only_acknowledges = true;
  this->shutter_.finish_calibration();
  this->run_(20000);
  this->restart_();
  EXPECT_TRUE(times.empty());
  this->shutter_.only_acknowledges = false;
  this->reset_and_pair_();
  EXPECT_EQ(this->shutter_.stored, 1);
}

TEST_F(RunningTimeTest, DoesNotAskForeverIfItIsRefused) {
  this->pair_(this->shutter_);
  this->shutter_.refuses = true;
  this->shutter_.finish_calibration();
  this->run_(1000);
  const size_t sent = this->radio_.sent.size();
  this->run_(60000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  EXPECT_TRUE(times.empty());
}

TEST_F(RunningTimeTest, AsksTwiceIfTheAnswerIsAnother) {
  this->pair_(this->shutter_);
  this->shutter_.reads = 0;
  this->shutter_.read_answer = 0x0E;
  this->shutter_.finish_calibration();
  this->run_(10000);
  const size_t sent = this->radio_.sent.size();
  this->run_(60000);
  EXPECT_EQ(this->shutter_.reads, 2);
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

// Whenever the shutter refuses the new one
TEST_F(RunningTimeTest, ShowsTheRealOneIfAnotherIsRefused) {
  this->pair_(this->shutter_);
  for (uint32_t pause = 0; pause < 700; pause += 10) {
    delay(60 * 60 * 1000);
    this->set_time_(20);
    this->shutter_.finish_calibration();
    this->run_(pause);
    this->time_->set_running_time(30);
    this->shutter_.refuses = true;
    this->run_(5000);
    this->shutter_.refuses = false;
    this->shutter_.report(this->shutter_.status());
    this->run_(5000);
    ASSERT_EQ(times.back(), 17.58f) << pause;
  }
}

// Then the calibration arrives while no read can replace the old one
TEST_F(RunningTimeTest, ShowsTheRealOnesIfBothNewOnesAreRefused) {
  this->pair_(this->shutter_);
  this->set_time_(20);
  this->shutter_.refuses = true;
  this->time_->set_running_time(30);
  this->time_up_->set_running_time(30);
  this->shutter_.finish_calibration();
  this->run_(10000);
  this->shutter_.refuses = false;
  this->shutter_.report(this->shutter_.status());
  this->run_(10000);
  EXPECT_EQ(times.back(), 17.58f);
  EXPECT_EQ(times_up, (std::vector<float>{18.26f}));
  this->reset_and_pair_();
  EXPECT_EQ(this->stored_time_(), 0x06DE);
}

TEST_F(RunningTimeTest, OnlyACalibrationOfItsChannelCounts) {
  this->pair_(this->shutter_);
  this->shutter_.finish_calibration();
  this->run_(3000);
  const int reads = this->shutter_.reads;
  EXPECT_FALSE(this->on_status({Bytes{5, 1, 0, 0x80, 13, 1, 1}, {}, false}));
  EXPECT_FALSE(this->on_status({Bytes{5, 1, 0, 0x80, 0x15, 3, 200, 0xC8, 0x3F}, {}, false}));
  this->run_(3000);
  EXPECT_EQ(this->shutter_.reads, reads);
  EXPECT_FALSE(this->on_status({Bytes{5, 1, 0, 0x80, 13, 3, 1}, {}, false}));
  this->run_(3000);
  EXPECT_EQ(this->shutter_.reads, reads + 1);
}

TEST_F(RunningTimeTest, IsConverted) {
  this->pair_(this->shutter_);
  for (const auto &[seconds, value] : {std::pair{17.6f, 0x40B0}, {65.0f, 0x428A}, {300.0f, 0x4BB8}, {17.58f, 0x40B0}}) {
    this->set_time_(seconds);
    EXPECT_EQ(this->stored_time_(), value) << seconds;
  }
  EXPECT_FLOAT_EQ(times.back(), 17.6f);
  EXPECT_FLOAT_EQ(decode_running_time(0x3FFF), 163.83f);
  EXPECT_FLOAT_EQ(decode_running_time(0x8000 + 200), 200);
}

TEST_F(RunningTimeTest, ShowsThatTheShutterForgetsItsPosition) {
  this->pair_(this->shutter_);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  this->set_time_(20);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);
}

class TwoCoversTest : public CoverTest {
 protected:
  void create() override {
    CoverTest::create();
    this->shutter_2_.label_key = LABEL_KEY_2;
    this->shutter_2_.sgtin = SGTIN_2;
    this->device_2_ = std::make_unique<Device>(DEVICE_2, 354, 3);
    this->hub_->register_device(this->device_2_.get());
    this->cover_2_ = std::make_unique<HomematicIPCover>(this->device_2_.get());
    this->add_entity_<1>(this->device_2_.get(), this->cover_2_.get());
  }
  FakeShutter shutter_2_{this->radio_};
  std::unique_ptr<Device> device_2_;
  std::unique_ptr<HomematicIPCover> cover_2_;
};

TEST_F(TwoCoversTest, EachMovesOnItsOwn) {
  this->pair_second_(this->shutter_2_);
  this->move_(0);
  this->cover_2_->make_call().set_position(0.5f).perform();
  this->run_(3000);
  this->stop_();
  this->run_(15000);
  EXPECT_NEAR(this->cover_->position, 0.83f, 0.03f);
  EXPECT_FLOAT_EQ(this->cover_2_->position, 0.5f);
  EXPECT_EQ(this->shutter_.commands, 2);
  EXPECT_EQ(this->shutter_2_.commands, 1);
}

TEST_F(TwoCoversTest, OneThatIgnoresAPositionDoesNotHoldUpTheStopOfTheOther) {
  this->pair_second_(this->shutter_2_);
  this->move_(0);
  this->run_(2000);
  this->shutter_2_.ignored = 1000;
  this->cover_2_->make_call().set_position(0).perform();
  this->run_(100);
  this->stop_();
  this->run_(1000);
  EXPECT_EQ(this->shutter_.direction, 0);
}

// Whether that one is gone or only acknowledges what it gets
TEST_F(TwoCoversTest, AStopDoesNotWaitForTheOtherShutter) {
  this->pair_second_(this->shutter_2_);
  for (uint32_t pause = 0; pause < 3000; pause += 90) {
    for (const bool is_gone : {false, true}) {
      this->shutter_2_.paired = true;
      this->shutter_2_.only_acknowledges = false;
      this->open_(this->shutter_);
      this->move_(0);
      this->run_(3000);
      this->shutter_2_.paired = !is_gone;
      this->shutter_2_.only_acknowledges = !is_gone;
      this->cover_2_->make_call().set_position(0).perform();
      this->run_(pause);
      EXPECT_LT(this->stop_and_wait_(), 350u) << pause << (is_gone ? " ms, gone" : " ms, acknowledges");
    }
  }
}

// Without it, a lamp or a thermostat would carry out nothing for some seconds
TEST_F(TwoCoversTest, AStopDoesNotInterruptAnAnswer) {
  this->pair_second_(this->shutter_2_);
  this->shutter_2_.answers.clear();
  const uint8_t number = this->shutter_2_.sequence;
  this->shutter_2_.report(this->shutter_2_.status(), 0x85);
  this->run_until_([this] { return this->shutter_2_.send_again == 0; });
  this->radio_.lose_from_access_point = 1;
  this->run_until_([this] { return this->radio_.lose_from_access_point == 0; });
  EXPECT_LT(this->stop_and_wait_(), 1000u);
  EXPECT_EQ(this->shutter_2_.answers, std::vector<uint8_t>{number});
}

// The late answer to the first one does not show whether the other shutter got the second one
TEST_F(TwoCoversTest, ANewCommandAfterAnInterruptedOneIsSent) {
  this->pair_second_(this->shutter_2_);
  int missing = 0;
  for (uint32_t pause = 0; pause < 400; pause += 10) {
    this->open_(this->shutter_);
    this->open_(this->shutter_2_);
    this->move_(0);
    this->run_(3000);
    this->radio_.lose_from_device = 1;
    this->cover_2_->make_call().set_position(0.5f).perform();
    this->run_(100);
    this->stop_();
    this->run_(pause);
    this->cover_2_->make_call().set_position(0.4f).perform();
    this->run_(20000);
    missing += std::abs(this->shutter_2_.level - 80) > 0.1f;
  }
  EXPECT_LE(missing, 1);  // Of 40. Very rarely, all its attempts collide with the reports.
}

// Its first try is lost, and it still arrives before the one of the other shutter
TEST_F(TwoCoversTest, AStopIsNotInterruptedByAnother) {
  this->pair_second_(this->shutter_2_);
  this->move_(0);
  this->cover_2_->make_call().set_position(0).perform();
  this->run_(3000);
  this->shutter_2_.received.clear();
  this->radio_.lose_from_access_point = 1;
  this->cover_2_->make_call().set_command_stop().perform();
  this->run_(5);
  EXPECT_LT(this->stop_and_wait_(), 700u);
  EXPECT_EQ(this->shutter_2_.received, std::vector<Bytes>({{3, 4}}));
}

// The other one is given up for now, and gets its next try later
TEST_F(TwoCoversTest, AStopDoesNotWaitForeverForAnother) {
  this->pair_second_(this->shutter_2_);
  this->move_(0);
  this->run_(3000);
  this->shutter_2_.paired = false;
  this->cover_2_->make_call().set_command_stop().perform();
  this->run_(5);
  EXPECT_LT(this->stop_and_wait_(), 1300u);
}

// By an automation that got stuck, also if the shutter is gone
TEST_F(TwoCoversTest, StopsAllTheTimeDoNotHoldUpTheOtherShutter) {
  this->pair_second_(this->shutter_2_);
  for (const bool is_gone : {false, true}) {
    this->open_(this->shutter_2_);
    this->shutter_.paired = !is_gone;
    this->cover_2_->make_call().set_position(0).perform();
    for (int i = 0; i < 2000; i++) {
      this->stop_();
      this->run_(1);
    }
    EXPECT_EQ(this->shutter_2_.received.size(), 1u) << is_gone;
  }
}

// Its move only waits, as one lost frame is far from the limit
TEST_F(TwoCoversTest, AStopForAnotherShutterIsNoFailure) {
  this->pair_second_(this->shutter_2_);
  this->device_2_->set_contact_publisher(count_lost_contact);
  for (uint32_t pause = 1; pause < 150; pause += 10) {
    this->open_(this->shutter_);
    this->open_(this->shutter_2_);
    this->move_(0);
    this->run_(3000);
    lost_contacts = 0;
    this->radio_.lose_from_access_point = 1;
    this->cover_2_->make_call().set_position(0).perform();
    const std::string log = logged([this, pause] {
      this->run_(pause);
      this->stop_and_wait_();
      this->run_(5000);
    });
    EXPECT_FALSE(reports_failure(log)) << pause << log;
    EXPECT_EQ(lost_contacts, 0) << pause;
    EXPECT_EQ(this->shutter_2_.target, 0) << pause;
  }
}

TEST_F(TwoCoversTest, OneThatIgnoresAStopDoesNotHoldUpTheOther) {
  this->pair_second_(this->shutter_2_);
  this->move_(0);
  this->run_(3000);
  this->shutter_.ignored = 1;
  this->stop_();
  this->run_(300);
  this->cover_2_->make_call().set_position(0).perform();
  this->run_(300);
  EXPECT_EQ(this->shutter_2_.commands, 1);
  EXPECT_NE(this->shutter_.direction, 0);
}

// Then the hub asks the gone one for the counter before each stop, which takes the place of the stop
TEST_F(TwoCoversTest, StopsAllTheTimeDoNotHoldUpTheOtherShutterOnceTheirsIsGone) {
  this->pair_second_(this->shutter_2_);
  this->shutter_.paired = false;
  for (int i = 0; i < 5000; i++) {
    this->stop_();
    this->run_(1);
  }
  this->shutter_2_.received.clear();
  this->cover_2_->make_call().set_position(0).perform();
  for (int i = 0; i < 10000; i++) {
    this->stop_();
    this->run_(1);
  }
  EXPECT_EQ(this->shutter_2_.received.size(), 1u);
}

// The hub asks for the counter first
TEST_F(TwoCoversTest, AStopGoesFirstAlsoToAShutterThatWasGone) {
  this->pair_second_(this->shutter_2_);
  this->radio_.loss = 1;
  this->move_(0);
  this->run_(10000);
  this->radio_.loss = 0;
  this->shutter_2_.paired = false;
  this->run_(100);
  this->cover_2_->make_call().set_position(0).perform();
  EXPECT_LT(this->stop_and_wait_(), 220u);
}

class CoverAndLampTest : public CoverTest {
 protected:
  void create() override {
    CoverTest::create();
    this->lamp_.label_key = LABEL_KEY_2;
    this->lamp_.sgtin = SGTIN_2;
    this->lamp_device_ = std::make_unique<Device>(DEVICE_2, BOSCH_LIGHT_CONTROL, 3);
    this->hub_->register_device(this->lamp_device_.get());
    this->relay_ = std::make_unique<HomematicIPSwitch>(this->lamp_device_.get());
    this->add_entity_<1>(this->lamp_device_.get(), this->relay_.get());
  }
  /// Pairs another shutter, which no entity shows.
  void pair_third_() {
    static constexpr Key LABEL_KEY_3{0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF,
                                     0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
    this->shutter_3_.label_key = LABEL_KEY_3;
    this->shutter_3_.sgtin[11] = 3;
    this->third_device_ = std::make_unique<Device>(DEVICE_3, 354, 3);
    this->hub_->register_device(this->third_device_.get());
    this->radio_.devices.push_back(&this->shutter_3_);
    this->hub_->pair(2, "XX01SG3014F711A000000000000003DLK0123456789ABCDEF0123456789ABCDEF");
    this->shutter_3_.next_request = millis() + 1;
    this->run_(15000);
    ASSERT_TRUE(this->shutter_3_.paired);
  }
  FakeSwitch lamp_{this->radio_};
  FakeShutter shutter_3_{this->radio_};
  std::unique_ptr<Device> lamp_device_;
  std::unique_ptr<Device> third_device_;
  std::unique_ptr<HomematicIPSwitch> relay_;
};

// Its answer is lost, and the shutter gets a stop before the hub can send the command again
TEST_F(CoverAndLampTest, AnInterruptedCommandDoesNotRunTwice) {
  this->pair_second_(this->lamp_);
  int more = 0;
  for (const bool only_confirms : {false, true}) {
    this->lamp_.only_confirms = only_confirms;
    for (const auto &[is_gone, on_ms] : {std::pair<bool, uint32_t>{false, 1500}, {true, 3000}}) {
      for (uint32_t pause = 0; pause < 400; pause += 10) {
        this->shutter_.paired = true;
        this->open_(this->shutter_);
        this->shutter_.paired = !is_gone;
        this->lamp_.commands = 0;
        this->radio_.lose_from_device = 1;
        this->lamp_device_->turn_on_for(on_ms);
        this->run_(pause);
        this->stop_();
        this->run_(15000);
        EXPECT_GE(this->lamp_.commands, 1) << pause;
        EXPECT_FALSE(this->lamp_.relay) << pause;
        EXPECT_FALSE(this->relay_->state) << pause;
        more += this->lamp_.commands - 1;
      }
    }
  }
  EXPECT_LE(more, 14);  // Of 160, as its answer can collide again and again
}

// Also if it only confirms the command, without its state
TEST_F(CoverAndLampTest, AnInterruptedCommandIsSentAgainIfItWasLostOrIgnored) {
  this->pair_second_(this->lamp_);
  // Or the devices can disturb each other for so long that the hub gives the command up, or sends it again too late
  this->radio_.is_polite = true;
  for (const bool only_confirms : {false, true}) {
    this->lamp_.only_confirms = only_confirms;
    for (const bool is_ignored : {false, true}) {
      this->relay_->turn_off();
      this->run_(5000);
      this->lamp_.commands = 0;
      this->lamp_.ignored = is_ignored;
      this->radio_.lose_from_device = is_ignored;
      this->radio_.lose_from_access_point = !is_ignored;
      this->relay_->turn_on();
      this->run_(100);
      EXPECT_LT(this->stop_and_wait_(), 220u);
      this->run_(5000);
      EXPECT_TRUE(this->lamp_.relay) << is_ignored << only_confirms;
      EXPECT_TRUE(this->relay_->state) << is_ignored << only_confirms;
      EXPECT_EQ(this->lamp_.commands, 1 + is_ignored) << only_confirms;
    }
  }
}

// No answer to the command can come yet, so it does not have to wait for one
TEST_F(CoverAndLampTest, ACommandDoesNotWaitLongIfOnlyTheQuestionBeforeItWasInterrupted) {
  this->pair_second_(this->lamp_);
  this->radio_.loss = 1;
  this->relay_->turn_off();
  this->run_(10000);
  this->radio_.loss = 0;
  this->radio_.lose_from_access_point = 1;
  this->relay_->turn_on();  // The hub asks for the counter first
  this->run_(100);
  this->stop_();
  this->run_(1500);
  EXPECT_TRUE(this->lamp_.relay);
}

// The late answer comes while the hub answers a report of the lamp, which holds the command back
TEST_F(CoverAndLampTest, ALateAnswerDuringAnotherExchangeWithTheDeviceCounts) {
  this->pair_second_(this->lamp_);
  for (const bool with_state : {false, true}) {
    this->open_(this->shutter_);
    this->lamp_.commands = 0;
    this->lamp_.only_acknowledges = true;
    this->lamp_device_->turn_on_for(10000);
    this->run_until_([this] { return this->lamp_.commands == 1; });
    const uint8_t number = this->lamp_.last_number;
    this->lamp_.relay = true;  // It carried the command out
    this->lamp_.off_at = this->radio_.now + 10000;
    this->run_(100);  // Its acknowledgement arrives
    EXPECT_LT(this->stop_and_wait_(), 220u);
    this->run_(300);
    this->lamp_.only_acknowledges = false;
    this->lamp_.report(this->lamp_.status(), 0x85);
    const uint8_t report = this->lamp_.sequence - 1;
    this->run_until_([this, report] { return std::ranges::count(this->lamp_.answers, report) != 0; });
    Bytes state = this->lamp_.status();
    state[0] |= 0x20;  // A reply
    state.insert(state.begin(), {0x05, number});
    this->lamp_.send(Content::CONTENT_APPLICATION, with_state ? state : Bytes{0x02, number, 0}, this->radio_.now);
    this->run_(15000);
    EXPECT_EQ(this->lamp_.commands, 1) << with_state;
    EXPECT_FALSE(this->lamp_.relay) << with_state;
  }
}

// The status that the late answer asks for waits for a shutter that does not answer its stop, until the timer is over
TEST_F(CoverAndLampTest, ALateAnswerConfirmsATimerThatIsOverBeforeTheStatusComes) {
  this->pair_second_(this->lamp_);
  this->pair_third_();
  this->open_(this->shutter_);
  this->lamp_.commands = 0;
  this->lamp_.only_acknowledges = true;
  this->lamp_device_->turn_on_for(1000);
  this->run_until_([this] { return this->lamp_.commands == 1; });
  const uint8_t number = this->lamp_.last_number;
  this->lamp_.relay = true;  // It carried the command out
  this->lamp_.off_at = this->radio_.now + 1000;
  this->run_(100);  // Its acknowledgement arrives
  EXPECT_LT(this->stop_and_wait_(), 220u);
  this->lamp_.only_acknowledges = false;
  this->shutter_3_.only_acknowledges = true;
  this->third_device_->send_command({COMMAND_STOP, 4});
  this->lamp_.send(Content::CONTENT_APPLICATION, {0x02, number, 0}, this->radio_.now);
  this->run_(15000);
  EXPECT_EQ(this->lamp_.commands, 1);
  EXPECT_FALSE(this->lamp_.relay);
  EXPECT_FALSE(this->relay_->state);
}

// The status that the confirmation asks for waits for a shutter that does not answer its stop, until the timer is over
TEST_F(CoverAndLampTest, AConfirmationOfATimerThatIsOverBeforeTheStatusComesCounts) {
  this->pair_second_(this->lamp_);
  this->pair_third_();
  this->lamp_.commands = 0;
  this->lamp_.only_confirms = true;
  this->shutter_3_.only_acknowledges = true;
  this->lamp_device_->turn_on_for(1000);
  this->run_until_([this] { return this->lamp_.commands == 1; });
  this->third_device_->send_command({COMMAND_STOP, 4});
  this->run_(15000);
  EXPECT_EQ(this->lamp_.commands, 1);
  EXPECT_FALSE(this->lamp_.relay);
  EXPECT_FALSE(this->relay_->state);
}

// Each of its frames gets no acknowledgement, as an automation that got stuck stops the shutter all the time
TEST_F(CoverAndLampTest, StopsAllTheTimeDoNotKeepTheCommandOfADeviceThatIsGone) {
  this->pair_second_(this->lamp_);
  this->open_(this->shutter_);
  this->lamp_.paired = false;
  this->relay_->turn_on();
  for (int i = 0; i < 300; i++) {
    this->stop_();
    this->run_(100);
  }
  this->lamp_.paired = true;
  this->run_(15000);
  EXPECT_EQ(this->lamp_.commands, 0);
  EXPECT_FALSE(this->lamp_.relay);
}

// It acknowledges each frame, but its answer never comes, so each attempt is interrupted while the hub waits for it
TEST_F(CoverAndLampTest, StopsAllTheTimeDoNotKeepTheCommandOfADeviceThatDoesNotAnswer) {
  this->pair_second_(this->lamp_);
  this->open_(this->shutter_);
  this->lamp_.commands = 0;
  this->lamp_.only_acknowledges = true;
  this->relay_->turn_on();
  for (int i = 0; i < 300; i++) {
    this->stop_();
    this->run_(100);
  }
  const int commands = this->lamp_.commands;
  this->lamp_.only_acknowledges = false;
  this->run_(15000);
  EXPECT_LE(commands, 8);
  EXPECT_EQ(this->lamp_.commands, commands);
}

// Another automation got stuck as well, and each new command would get all attempts
TEST_F(CoverAndLampTest, StopsAllTheTimeDoNotLiftTheLimitOfADeviceThatDoesNotAnswer) {
  this->pair_second_(this->lamp_);
  this->lamp_.commands = 0;
  this->lamp_.only_acknowledges = true;
  for (int i = 0; i < 6000; i++) {  // For 10 minutes
    if (i % 10 == 0)
      this->lamp_device_->send_command({COMMAND_SET_LEVEL, 4, i % 20 == 0 ? LEVEL_ON : uint8_t{0}});
    this->stop_();
    this->run_(100);
  }
  EXPECT_LE(this->lamp_.commands, 30);  // 10, and one every 30 s
}

// It is given up through the interrupted frames, and the hub asks for its status as soon as it hears it again
TEST_F(CoverAndLampTest, ALampThatIsGivenUpThroughStopsIsFoundWhenItIsBack) {
  this->pair_second_(this->lamp_);
  this->lamp_device_->set_contact_publisher(count_lost_contact);
  this->open_(this->shutter_);
  lost_contacts = 0;
  this->lamp_.paired = false;
  this->relay_->turn_on();
  for (int i = 0; i < 300; i++) {
    this->stop_();
    this->run_(100);
  }
  this->run_(5000);
  ASSERT_GE(lost_contacts, 1);
  ASSERT_FALSE(has_contact);
  this->lamp_.paired = true;
  this->lamp_.look_for_routers(NETWORK_KEY);
  this->run_(2000);
  EXPECT_TRUE(has_contact);
}

// Each interrupted attempt counts only as the frames that it sent
TEST_F(CoverAndLampTest, StopsAllTheTimeDoNotDropTheCommandOfADeviceThatIsBackSoon) {
  this->pair_second_(this->lamp_);
  this->open_(this->shutter_);
  this->lamp_.paired = false;
  this->relay_->turn_on();
  for (int i = 0; i < 100; i++) {
    this->lamp_.paired = i >= 50;
    this->stop_();
    this->run_(100);
  }
  this->run_(5000);
  EXPECT_EQ(this->lamp_.commands, 1);
  EXPECT_TRUE(this->lamp_.relay);
  EXPECT_TRUE(this->relay_->state);
}

// By an automation that got stuck
TEST_F(CoverAndLampTest, StopsDoNotTakeTheTurnOfAThirdDevice) {
  this->pair_second_(this->lamp_);
  this->third_device_ = std::make_unique<Device>(DEVICE_3, BOSCH_LIGHT_CONTROL, 4);
  this->hub_->register_device(this->third_device_.get());
  this->radio_.sent.clear();
  this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
  for (uint8_t i = 0; i < 100; i++) {
    this->stop_();
    this->lamp_device_->send_command({COMMAND_SET_LEVEL, 4, static_cast<uint8_t>(i % 2 * LEVEL_ON)});
    this->run_(30);
  }
  EXPECT_TRUE(std::ranges::any_of(this->radio_.sent, [](const Bytes &packet) {
    Frame frame;
    return frame.decode(packet) && !frame.is_acknowledgement() && frame.destination() == DEVICE_3;
  }));
}

class CoverLossTest : public CoverTest, public ::testing::WithParamInterface<unsigned> {};

TEST_P(CoverLossTest, WorksWhenOneFrameInTenIsLost) {
  this->pair_(this->shutter_);
  this->radio_.random.seed(GetParam());
  this->radio_.loss = 0.1;
  for (const float position : {0.0f, 1.0f, 0.4f}) {
    this->move_(position);
    this->run_(5000);
    this->stop_();
    this->run_(5000);
    EXPECT_EQ(this->shutter_.direction, 0);
    this->move_(position);
    this->run_(30000);
    EXPECT_FLOAT_EQ(this->shutter_.level, position * 200);
    EXPECT_FLOAT_EQ(this->cover_->position, position);
    EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  }
}

INSTANTIATE_TEST_SUITE_P(Seeds, CoverLossTest, ::testing::Range(1u, 11u));

// The hub then goes on with the lamp later
TEST_F(CoverAndLampTest, ADroppedCommandDoesNotBringBackTheOneBeforeWhileTheHubIsBusy) {
  this->pair_second_(this->lamp_);
  this->radio_.is_polite = true;
  for (const int after : {200, 500, 1000, 1500, 2000}) {
    SCOPED_TRACE(after);
    this->shutter_.only_acknowledges = false;
    this->wait_for_free_commands_();
    for (int i = 0; i < 9; i++) {
      this->relay_->control(i % 2 != 0);
      this->run_(500);
    }
    this->relay_->control(true);
    this->run_(15);
    this->relay_->control(false);  // Waits
    this->shutter_.only_acknowledges = true;
    this->device_->request_status();  // The shutter does not answer
    this->run_until_([this] { return this->lamp_.relay; });
    this->run_(after);
    this->lamp_.switch_by_hand(false);
    this->run_(5000);
    ASSERT_FALSE(this->lamp_device_->has_waiting_command());
    this->lamp_device_->request_status();
    this->run_(40000);
    EXPECT_FALSE(this->lamp_.relay);
  }
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
