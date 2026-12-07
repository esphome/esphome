#include <cmath>
#include "common.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::ld2450::testing {

using ::testing::NiceMock;

namespace {
constexpr uint32_t T0 = 10000;
constexpr uint32_t LINK_TIMEOUT_MS = 1000;

// The radar's sign-magnitude encoding: the top bit set means positive
void put_signed(std::vector<uint8_t> &frame, int16_t value) {
  const uint16_t magnitude = value < 0 ? -value : value;
  frame.push_back(magnitude & 0xFF);
  frame.push_back((magnitude >> 8) | (value >= 0 ? 0x80 : 0x00));
}

struct RawTarget {
  int16_t x;
  int16_t y;
  int16_t speed;  // mm/s, a multiple of 10
  uint16_t resolution;
};

std::vector<uint8_t> make_target_frame(const RawTarget (&targets)[MAX_TARGETS]) {
  std::vector<uint8_t> frame = {0xAA, 0xFF, 0x03, 0x00};
  for (const auto &t : targets) {
    put_signed(frame, t.x);
    put_signed(frame, t.y);
    put_signed(frame, t.speed / 10);
    frame.push_back(t.resolution & 0xFF);
    frame.push_back(t.resolution >> 8);
  }
  frame.push_back(0x55);
  frame.push_back(0xCC);
  return frame;
}
}  // namespace

// Each target and zone publishes to its own sensors, registered through the indexed setters
class LD2450TargetSensorsTest : public ::testing::Test {
 protected:
  struct TargetSet {
    sensor::Sensor x, y, speed, angle, distance, resolution;
  };
  struct ZoneSet {
    sensor::Sensor all, still, moving;
  };

  void SetUp() override {
    auto &hub = this->ld2450_;
    hub.set_uart_parent(&this->mock_uart_);
    hub.set_link_timeout(LINK_TIMEOUT_MS);
    hub.last_frame_ms_ = T0;
    hub.link_deadline_ms_ = T0 + LINK_TIMEOUT_MS;
    for (uint8_t i = 0; i < MAX_TARGETS; i++) {
      auto &t = this->targets_[i];
      hub.set_target_x_sensor(i, &t.x);
      hub.set_target_y_sensor(i, &t.y);
      hub.set_target_speed_sensor(i, &t.speed);
      hub.set_target_angle_sensor(i, &t.angle);
      hub.set_target_distance_sensor(i, &t.distance);
      hub.set_target_resolution_sensor(i, &t.resolution);
    }
    for (uint8_t i = 0; i < MAX_ZONES; i++) {
      auto &z = this->zones_[i];
      hub.set_zone_target_count_sensor(i, &z.all);
      hub.set_zone_still_target_count_sensor(i, &z.still);
      hub.set_zone_moving_target_count_sensor(i, &z.moving);
    }
    hub.set_target_count_sensor(&this->count_);
    // Zone 0 holds target 0, zone 1 target 1, zone 2 both
    hub.zone_config_[0] = {-1000, 0, 0, 1500};
    hub.zone_config_[1] = {0, 1500, 1000, 2500};
    hub.zone_config_[2] = {-1000, 0, 1000, 3000};
  }

  void TearDown() override { drain_scheduler(3000); }

  void pass_(uint32_t at, const std::vector<uint8_t> &bytes = {}) {
    LoopBlockingGuard clock{nullptr, nullptr, T0 + at};
    this->ld2450_.feed(bytes);
  }

  void expect_target_(uint8_t i, float x, float y, float speed, float angle, float distance, float resolution) {
    const auto &t = this->targets_[i];
    EXPECT_FLOAT_EQ(t.x.state, x) << "target " << int(i);
    EXPECT_FLOAT_EQ(t.y.state, y) << "target " << int(i);
    EXPECT_FLOAT_EQ(t.speed.state, speed) << "target " << int(i);
    EXPECT_NEAR(t.angle.state, angle, 0.01f) << "target " << int(i);
    EXPECT_FLOAT_EQ(t.distance.state, distance) << "target " << int(i);
    EXPECT_FLOAT_EQ(t.resolution.state, resolution) << "target " << int(i);
  }
  void expect_zone_(uint8_t i, float all, float still, float moving) {
    EXPECT_FLOAT_EQ(this->zones_[i].all.state, all) << "zone " << int(i);
    EXPECT_FLOAT_EQ(this->zones_[i].still.state, still) << "zone " << int(i);
    EXPECT_FLOAT_EQ(this->zones_[i].moving.state, moving) << "zone " << int(i);
  }
  void expect_all_unknown_() {
    for (uint8_t i = 0; i < MAX_TARGETS; i++) {
      for (sensor::Sensor *s : {&this->targets_[i].x, &this->targets_[i].y, &this->targets_[i].speed,
                                &this->targets_[i].angle, &this->targets_[i].distance, &this->targets_[i].resolution}) {
        EXPECT_TRUE(std::isnan(s->state)) << "target " << int(i) << " " << s->state;
      }
    }
    for (uint8_t i = 0; i < MAX_ZONES; i++) {
      for (sensor::Sensor *s : {&this->zones_[i].all, &this->zones_[i].still, &this->zones_[i].moving}) {
        EXPECT_TRUE(std::isnan(s->state)) << "zone " << int(i) << " " << s->state;
      }
    }
    EXPECT_TRUE(std::isnan(this->count_.state));
  }

  NiceMock<MockUARTComponent> mock_uart_;
  TestableLD2450 ld2450_;
  TargetSet targets_[MAX_TARGETS];
  ZoneSet zones_[MAX_ZONES];
  sensor::Sensor count_;
};

TEST_F(LD2450TargetSensorsTest, EachTargetAndZoneGetsItsOwnValues) {
  // A still target left of the radar, one moving away to the right, and no third target
  this->pass_(0, make_target_frame({{-500, 1000, 0, 320}, {300, 2000, 50, 100}, {0, 0, 0, 0}}));
  this->expect_target_(0, -500, 1000, 0, 26.565f, 1118, 320);
  this->expect_target_(1, 300, 2000, 50, -8.531f, 2022, 100);
  for (sensor::Sensor *s : {&this->targets_[2].x, &this->targets_[2].distance, &this->targets_[2].angle}) {
    EXPECT_TRUE(std::isnan(s->state));
  }
  this->expect_zone_(0, 1, 1, 0);
  this->expect_zone_(1, 1, 0, 1);
  this->expect_zone_(2, 2, 1, 1);
  EXPECT_FLOAT_EQ(this->count_.state, 2);

  // Target 0 leaves zone 0 for zone 1 and starts approaching; target 1 is gone
  this->pass_(100, make_target_frame({{200, 1800, -30, 320}, {0, 0, 0, 0}, {0, 0, 0, 0}}));
  this->expect_target_(0, 200, 1800, -30, -6.340f, 1811, 320);
  EXPECT_TRUE(std::isnan(this->targets_[1].x.state));
  EXPECT_TRUE(std::isnan(this->targets_[1].speed.state));
  this->expect_zone_(0, 0, 0, 0);
  this->expect_zone_(1, 1, 0, 1);
  this->expect_zone_(2, 1, 0, 1);
  EXPECT_FLOAT_EQ(this->count_.state, 1);
}

TEST_F(LD2450TargetSensorsTest, LinkLossMakesEverySensorUnknown) {
  this->pass_(0, make_target_frame({{-500, 1000, 0, 320}, {300, 2000, 50, 100}, {-100, 700, 10, 50}}));
  EXPECT_FLOAT_EQ(this->targets_[2].x.state, -100);
  EXPECT_FLOAT_EQ(this->count_.state, 3);
  this->pass_(LINK_TIMEOUT_MS);
  ASSERT_EQ(this->ld2450_.link_state_, LinkState::LINK_STATE_LOST);
  this->expect_all_unknown_();

  // The same frame after the link returns publishes again
  this->pass_(LINK_TIMEOUT_MS + 100, make_target_frame({{-500, 1000, 0, 320}, {0, 0, 0, 0}, {0, 0, 0, 0}}));
  this->expect_target_(0, -500, 1000, 0, 26.565f, 1118, 320);
  this->expect_zone_(0, 1, 1, 0);
  EXPECT_FLOAT_EQ(this->count_.state, 1);
}

}  // namespace esphome::ld2450::testing
