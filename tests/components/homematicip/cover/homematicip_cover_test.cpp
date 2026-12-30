#ifdef USE_HOST
#include "../fake_device.h"

#include <cmath>
#include <functional>
#include <utility>

#include "esphome/components/homematicip/cover/homematicip_cover.h"

namespace esphome::homematicip::testing {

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
      this->report({0, 0x80, 13, 3, 1, 0x15, 3, 200, 0xC8, 0x3F}, 0x85);
    } else {
      this->calibration++;
      this->direction = is_opening ? 0xA0 : 0x90;
    }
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
  void pair_both_() {
    this->pair_(this->shutter_);
    this->radio_.devices.push_back(&this->shutter_2_);
    this->hub_->pair(255, QR_CODE_2);
    this->shutter_2_.next_request = millis() + 1;
    this->run_(15000);
    ASSERT_TRUE(this->shutter_2_.paired);
  }

  FakeShutter shutter_2_{this->radio_};
  std::unique_ptr<Device> device_2_;
  std::unique_ptr<HomematicIPCover> cover_2_;
};

TEST_F(TwoCoversTest, EachMovesOnItsOwn) {
  this->pair_both_();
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
  this->pair_both_();
  this->move_(0);
  this->run_(2000);
  this->shutter_2_.ignored = 1000;
  this->cover_2_->make_call().set_position(0).perform();
  this->run_(100);
  this->stop_();
  this->run_(1000);
  EXPECT_EQ(this->shutter_.direction, 0);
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

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
