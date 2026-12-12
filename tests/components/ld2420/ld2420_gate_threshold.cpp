#include <gtest/gtest.h>
#include "esphome/components/ld2420/ld2420.h"

namespace esphome::ld2420::testing {

class TestNumber : public number::Number {
 protected:
  void control(float value) override {}
};

class LD2420GateThresholdTest : public ::testing::Test {
 protected:
  void SetUp() override {
    for (uint8_t gate = 0; gate < TOTAL_GATES; gate++) {
      this->ld2420_.new_config.move_thresh[gate] = 1000 + gate;
      this->ld2420_.new_config.still_thresh[gate] = 2000 + gate;
    }
  }
  void expect_untouched_except_(const uint32_t *thresh, uint32_t base, int skip) {
    for (int gate = 0; gate < TOTAL_GATES; gate++) {
      if (gate != skip)
        EXPECT_EQ(thresh[gate], base + gate) << "gate " << gate;
    }
  }

  LD2420Component ld2420_;
  TestNumber move_;
  TestNumber still_;
};

TEST_F(LD2420GateThresholdTest, PerGateNumbersWriteTheirOwnGate) {
  this->ld2420_.set_gate_move_threshold_number(3, &this->move_);
  this->ld2420_.set_gate_still_threshold_number(3, &this->still_);

  this->ld2420_.set_gate_threshold_value(&this->move_, 500);
  EXPECT_EQ(this->ld2420_.new_config.move_thresh[3], 500u);
  this->expect_untouched_except_(this->ld2420_.new_config.move_thresh, 1000, 3);
  this->expect_untouched_except_(this->ld2420_.new_config.still_thresh, 2000, -1);

  this->ld2420_.set_gate_threshold_value(&this->still_, 750);
  EXPECT_EQ(this->ld2420_.new_config.still_thresh[3], 750u);
  EXPECT_EQ(this->ld2420_.new_config.move_thresh[3], 500u);
  this->expect_untouched_except_(this->ld2420_.new_config.still_thresh, 2000, 3);
}

TEST_F(LD2420GateThresholdTest, GateSelectWritesTheSelectedGate) {
  TestNumber select;
  this->ld2420_.set_gate_select_number(&select);
  this->ld2420_.set_gate_move_threshold_number(0, &this->move_);
  this->ld2420_.set_gate_still_threshold_number(0, &this->still_);
  select.publish_state(5);

  this->ld2420_.set_gate_threshold_value(&this->move_, 300);
  this->ld2420_.set_gate_threshold_value(&this->still_, 400);
  EXPECT_EQ(this->ld2420_.new_config.move_thresh[5], 300u);
  EXPECT_EQ(this->ld2420_.new_config.still_thresh[5], 400u);
  this->expect_untouched_except_(this->ld2420_.new_config.move_thresh, 1000, 5);
  this->expect_untouched_except_(this->ld2420_.new_config.still_thresh, 2000, 5);
}

TEST_F(LD2420GateThresholdTest, UnregisteredNumberChangesNothing) {
  this->ld2420_.set_gate_move_threshold_number(3, &this->move_);
  this->ld2420_.set_gate_still_threshold_number(3, &this->still_);
  TestNumber other;

  this->ld2420_.set_gate_threshold_value(&other, 123);
  this->expect_untouched_except_(this->ld2420_.new_config.move_thresh, 1000, -1);
  this->expect_untouched_except_(this->ld2420_.new_config.still_thresh, 2000, -1);
}

TEST_F(LD2420GateThresholdTest, GateDistanceStoredOrRepublished) {
  TestNumber min_gate;
  TestNumber max_gate;
  this->ld2420_.set_min_gate_distance_number(&min_gate);
  this->ld2420_.set_max_gate_distance_number(&max_gate);
  this->ld2420_.new_config.min_gate = 2;
  this->ld2420_.new_config.max_gate = 8;
  min_gate.publish_state(2);
  max_gate.publish_state(8);
  int min_published = 0;
  int max_published = 0;
  min_gate.add_on_state_callback([&min_published](float) { min_published++; });
  max_gate.add_on_state_callback([&max_published](float) { max_published++; });

  this->ld2420_.set_min_gate_distance(4);
  EXPECT_EQ(this->ld2420_.new_config.min_gate, 4u);
  EXPECT_EQ(min_gate.state, 4);
  // Past the max: nothing stored, the current value is published again
  this->ld2420_.set_min_gate_distance(9);
  EXPECT_EQ(this->ld2420_.new_config.min_gate, 4u);
  EXPECT_EQ(min_gate.state, 4);
  EXPECT_EQ(min_published, 2);

  this->ld2420_.set_max_gate_distance(6);
  EXPECT_EQ(this->ld2420_.new_config.max_gate, 6u);
  EXPECT_EQ(max_gate.state, 6);
  this->ld2420_.set_max_gate_distance(3);
  EXPECT_EQ(this->ld2420_.new_config.max_gate, 6u);
  EXPECT_EQ(max_gate.state, 6);
  EXPECT_EQ(max_published, 2);
  // A one-gate window (min equal to max) is allowed from either side
  this->ld2420_.set_max_gate_distance(4);
  EXPECT_EQ(this->ld2420_.new_config.max_gate, 4u);
  this->ld2420_.set_min_gate_distance(1);
  this->ld2420_.set_min_gate_distance(4);
  EXPECT_EQ(this->ld2420_.new_config.min_gate, 4u);
}

TEST_F(LD2420GateThresholdTest, SelectGateShowsItsThresholds) {
  this->ld2420_.set_gate_move_threshold_number(0, &this->move_);
  this->ld2420_.set_gate_still_threshold_number(0, &this->still_);

  this->ld2420_.select_gate(7);
  EXPECT_EQ(this->move_.state, 1007);
  EXPECT_EQ(this->still_.state, 2007);
}

}  // namespace esphome::ld2420::testing
