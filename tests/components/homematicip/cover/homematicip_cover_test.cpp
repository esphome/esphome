#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/cover/homematicip_cover.h"

namespace esphome::homematicip::testing {

struct FakeShutter : public FakeDevice {
  explicit FakeShutter(Radio &radio) : FakeDevice(radio, 354) {}
  Bytes status() override {
    const uint8_t flags = this->direction != 0 ? this->direction | 0x0F : 0x3F;
    const auto rounded = static_cast<uint8_t>(lroundf(this->level));
    return {0x02,
            0x80,
            0x15,
            3,
            this->is_calibrating ? uint8_t{0xFF} : rounded,
            0xC8,
            flags,
            4,
            this->reported_target(),
            0,
            uint8_t(this->direction | 0x34)};
  }
  // All as recorded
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
      return {0x01, 0x40, 4, 0x15, this->target, 0, uint8_t(this->direction | 7)};
    }
    this->report_at = this->radio.now + 800;
    if (command == Bytes{0x87, 3, 6, 1}) {
      this->is_calibrating = true;
      this->move(0);
      return {0x02, 0x40, 0x15, 3, 0xFF, 0xFF, 0x9F, 4, 0, 0, 0x30};
    } else if (command == Bytes{3, 4}) {
      this->direction = 0;
    } else {
      EXPECT_EQ(command, (Bytes{0x86, 4, 8, command[3], 8, 0}));
      this->move(command[3]);
    }
    const bool turns_around = last_direction != 0 && this->direction != 0;
    return {0x01,
            0x40,
            4,
            0x15,
            this->reported_target(),
            0,
            uint8_t((turns_around ? last_direction : this->direction) | 7)};
  }
  /// The one before it while the shutter moves
  uint8_t reported_target() const { return this->direction != 0 ? this->last_target : this->target; }
  void move(uint8_t to) {
    this->last_target = std::exchange(this->target, to);
    this->direction = this->level == to ? 0 : this->level < to ? 0x90 : 0xA0;
  }
  void act(uint32_t now) override {
    if (this->report_at != 0 && now >= this->report_at && this->send_again == 0) {
      this->report_at = 0;
      this->report(this->status());
    }
    if (this->direction == 0)
      return;
    this->level += (this->direction == 0x90 ? 200 : -200) / 17600.0f;
    if ((this->direction == 0x90) != (this->level >= this->target))
      return;
    this->level = this->target;
    this->report_at = now;
    if (this->is_calibrating && this->target == 0) {
      this->move(200);
    } else {
      this->direction = 0;
      this->is_calibrating = false;
    }
  }
  std::vector<Bytes> received;
  float level{200};
  uint8_t target{200};
  uint8_t last_target{200};
  uint8_t direction{0};
  uint32_t report_at{0};
  bool is_calibrating{false};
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
    this->cover_->position = 0.42f;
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
}

// The first level is not known yet
TEST_F(CoverTest, SendsAnIgnoredPositionAgainAfterARestart) {
  this->pair_(this->shutter_);
  this->move_(0.5f);
  this->run_(15000);
  this->shutter_.ignored = 1;
  this->restart_();
  this->move_(1);
  this->run_(15000);
  EXPECT_FLOAT_EQ(this->shutter_.level, 200);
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

TEST_F(CoverTest, IsCloseEnoughWithinOnePercent) {
  this->pair_(this->shutter_);
  this->shutter_.level = this->shutter_.target = 102;
  this->shutter_.report(this->shutter_.status());
  this->run_(500);
  this->shutter_.ignored = 2;
  this->move_(0.5f);
  this->run_(10000);
  EXPECT_EQ(this->shutter_.commands, 1);
  this->move_(0.495f);
  this->run_(10000);
  EXPECT_EQ(this->shutter_.commands, 3);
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

// Its last target is the wanted one already, so only its level shows that it did not move
TEST_F(CoverTest, SendsAnIgnoredPositionAgainAfterAStop) {
  this->pair_(this->shutter_);
  this->move_(0);
  this->run_(5000);
  this->stop_();
  this->run_(3000);
  this->shutter_.ignored = 1;
  this->move_(0);
  this->run_(30000);
  EXPECT_FLOAT_EQ(this->cover_->position, 0);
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
  this->shutter_.report(this->shutter_.status());
  this->run_(500);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
  this->run_(20000);
  EXPECT_FLOAT_EQ(this->cover_->position, 0);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
}

TEST_F(CoverTest, SendsAnIgnoredCalibrationAgain) {
  this->pair_(this->shutter_);
  this->shutter_.ignored = 1;
  this->cover_->calibrate();
  this->run_(5000);
  EXPECT_TRUE(this->shutter_.is_calibrating);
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
  this->move_(0.5f);
  this->run_(15000);
  this->cover_->calibrate();
  this->run_(3000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_CLOSING);
  EXPECT_FLOAT_EQ(this->cover_->position, 0.5f);  // Not known, so it stays
  this->run_(45000);
  EXPECT_EQ(this->cover_->current_operation, cover::COVER_OPERATION_IDLE);
  EXPECT_FLOAT_EQ(this->cover_->position, 1);
  EXPECT_EQ(this->shutter_.commands, 2);
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
