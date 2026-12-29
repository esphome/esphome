// The loop's states and outputs (START, AUTO, FAULT), with a stub method that records what the loop asks of it.

#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/control_loop/control_loop.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::control_loop::testing {
namespace {

constexpr float SETPOINT = 50.0f;
constexpr float INITIAL = 0.3f;
constexpr float FAILURE = 0.9f;
constexpr float METHOD_OUTPUT = 0.42f;

/// Records the last call; update() always returns METHOD_OUTPUT.
class StubMethod final : public ControlMethod {
 public:
  float update(float y, float r, float dt, bool fresh) override {
    this->updates++;
    this->record_(y, r, dt, fresh);
    return METHOD_OUTPUT;
  }
  void track(float y, float r, float u_applied, float dt, bool fresh) override {
    this->record_(y, r, dt, fresh);
    this->applied = u_applied;
  }
  bool set_output_limits(float u_min, float u_max) override { return this->accept_limits && u_min < u_max; }

  bool accept_limits{true};
  int updates{0};
  float y{NAN}, r{NAN}, dt{NAN}, applied{NAN};
  bool fresh{false};

 protected:
  void record_(float y, float r, float dt, bool fresh) {
    this->y = y;
    this->r = r;
    this->dt = dt;
    this->fresh = fresh;
  }
};

class TestLoop : public ControlLoop {
 public:
  TestLoop(sensor::Sensor *sensor, output::FloatOutput *output) : ControlLoop(sensor, output, &this->stub) {}
  LoopState state() const { return this->state_; }
  /// Moves the previous step this far into the past, as if update() had not run for that long.
  void age_last_step(uint32_t ms) { this->last_step_ms_ -= ms; }
  /// Moves the last valid measurement (or setup, if none came) this far into the past.
  void age_last_value(uint32_t ms) { this->last_valid_ms_ -= ms; }
  StubMethod stub;
};

class TestOutput : public output::FloatOutput {
 public:
  float level{NAN};
  int writes{0};
  /// If set, the next write publishes NaN on this sensor from within the write (an output action that does so).
  sensor::Sensor *nan_on_write{nullptr};

 protected:
  void write_state(float state) override {
    this->level = state;
    this->writes++;
    if (this->nan_on_write != nullptr) {
      sensor::Sensor *sensor = this->nan_on_write;
      this->nan_on_write = nullptr;
      sensor->publish_state(NAN);
    }
  }
};

class NamedSensor : public sensor::Sensor {
 public:
  NamedSensor() { this->configure_entity_("Water", 0, 0); }
};

class ControlLoopTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->loop_.set_configured_setpoint(SETPOINT);
    this->loop_.set_output_limits(0.0f, 1.0f);
    this->loop_.set_initial_output(INITIAL);
    this->loop_.set_failure_output(FAILURE);
  }
  /// A measurement as the sensor's component publishes it: from the main loop, with the loop clock at now.
  void publish_(float value) {
    LoopBlockingGuard guard{nullptr, nullptr, millis()};
    this->sensor_.publish_state(value);
  }
  /// setup(), a valid measurement and one step: the loop is in AUTO.
  void start_auto_() {
    this->loop_.setup();
    this->publish_(40.0f);
    this->loop_.update();
    ASSERT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
  }

  NamedSensor sensor_;
  TestOutput output_;
  TestLoop loop_{&this->sensor_, &this->output_};
};

TEST_F(ControlLoopTest, StartWritesInitialOutputUntilAValidMeasurement) {
  this->loop_.setup();
  EXPECT_FLOAT_EQ(this->output_.level, INITIAL);
  this->loop_.update();
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_START);
  EXPECT_FLOAT_EQ(this->output_.level, INITIAL);
  EXPECT_EQ(this->loop_.stub.updates, 0);
  EXPECT_FLOAT_EQ(this->loop_.stub.applied, INITIAL);  // the method follows the start output
}

TEST_F(ControlLoopTest, ValidMeasurementHandsOverToTheMethod) {
  this->start_auto_();
  EXPECT_FLOAT_EQ(this->output_.level, METHOD_OUTPUT);
  EXPECT_FLOAT_EQ(this->loop_.stub.y, 40.0f);
  EXPECT_FLOAT_EQ(this->loop_.stub.r, SETPOINT);
  EXPECT_TRUE(this->loop_.stub.fresh);
  this->loop_.update();  // no new measurement: the same sample again
  EXPECT_EQ(this->loop_.stub.updates, 2);
  EXPECT_FALSE(this->loop_.stub.fresh);
  EXPECT_FLOAT_EQ(this->loop_.stub.y, 40.0f);
}

TEST_F(ControlLoopTest, MeasurementBeforeSetupIsUsed) {
  this->publish_(45.0f);
  this->loop_.setup();
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
  EXPECT_FLOAT_EQ(this->loop_.stub.y, 45.0f);
}

TEST_F(ControlLoopTest, RestartWithAValidMeasurementStartsFromTheInitialOutput) {
  // A restart while the plant runs: the sensor is valid at once, the method still starts from the start output.
  this->publish_(45.0f);
  this->loop_.setup();
  EXPECT_FLOAT_EQ(this->output_.level, INITIAL);
  EXPECT_FLOAT_EQ(this->loop_.stub.applied, INITIAL);
  EXPECT_EQ(this->loop_.stub.updates, 0);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
  EXPECT_EQ(this->loop_.stub.updates, 1);
  EXPECT_FLOAT_EQ(this->output_.level, METHOD_OUTPUT);
}

TEST_F(ControlLoopTest, NanEntersFaultWithFailureOutputAndNeedsTwoValidValues) {
  this->start_auto_();
  this->publish_(NAN);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
  EXPECT_FLOAT_EQ(this->loop_.stub.applied, FAILURE);  // tracked, for a bumpless return
  EXPECT_TRUE(this->loop_.status_has_warning());
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
  this->publish_(41.5f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
  EXPECT_FLOAT_EQ(this->output_.level, METHOD_OUTPUT);
  EXPECT_FALSE(this->loop_.status_has_warning());
}

TEST_F(ControlLoopTest, NanAfterOneValidValueStartsCountingAgain) {
  this->start_auto_();
  this->publish_(NAN);
  this->loop_.update();
  this->publish_(41.0f);
  this->publish_(NAN);
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
}

TEST_F(ControlLoopTest, NanThenValueBeforeTakeoverIsAFault) {
  this->loop_.setup();
  this->publish_(NAN);
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
  EXPECT_EQ(this->loop_.stub.updates, 0);
}

TEST_F(ControlLoopTest, NanThenTwoValuesBetweenStepsStillWritesTheFailureOutput) {
  // Two valid values would be enough to return, but FAULT lasts at least one step: the failure output reaches the
  // actuator once, and the return comes in the following step.
  this->start_auto_();
  this->publish_(NAN);
  this->publish_(41.0f);
  this->publish_(41.5f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
  EXPECT_FLOAT_EQ(this->output_.level, METHOD_OUTPUT);
}

TEST_F(ControlLoopTest, FlappingSensorAlternatesOncePerStep) {
  // NaN, value, value before every step: each step changes the state once, and AUTO never follows FAULT without the
  // failure output written in between.
  this->start_auto_();
  auto flap_and_step = [this]() {
    this->publish_(NAN);
    this->publish_(41.0f);
    this->publish_(41.5f);
    int writes = this->output_.writes;
    this->loop_.update();
    EXPECT_EQ(this->output_.writes, writes + 1);
  };
  for (int k = 0; k < 3; k++) {
    flap_and_step();
    EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
    EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
    flap_and_step();
    EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
    EXPECT_FLOAT_EQ(this->output_.level, METHOD_OUTPUT);
  }
}

TEST_F(ControlLoopTest, SeveralNansBetweenStepsEnterFaultOnce) {
  this->start_auto_();
  int writes = this->output_.writes;
  this->publish_(NAN);
  this->publish_(NAN);
  this->publish_(NAN);
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_EQ(this->output_.writes, writes);  // the step writes, not the callback
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, writes + 1);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
}

TEST_F(ControlLoopTest, NanInFaultAfterTimeoutResetsTheCount) {
  // After a timeout one value would be enough; a NaN since then asks for two again.
  this->loop_.set_sensor_timeout(200);
  this->start_auto_();
  this->loop_.age_last_value(300);
  this->loop_.update();
  ASSERT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  this->publish_(NAN);
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  this->publish_(41.5f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
}

TEST_F(ControlLoopTest, TimeoutAndNanInOneStepNeedTwoValues) {
  this->loop_.set_sensor_timeout(200);
  this->start_auto_();
  this->loop_.age_last_value(300);
  this->publish_(NAN);  // FAULT here; the timeout of the next step changes nothing
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  this->publish_(41.5f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
}

TEST_F(ControlLoopTest, NanBeforeSetupWritesTheFailureOutputInTheFirstStep) {
  this->publish_(NAN);  // the sensor already has a state when the loop starts
  this->loop_.setup();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, INITIAL);  // setup() writes the start output, the step the failure output
  this->loop_.update();
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
}

TEST_F(ControlLoopTest, NanPublishedFromTheOutputWriteIsWrittenNextStep) {
  // An output action publishes NaN while the loop writes its first automatic output. The loop must not count that
  // write as the FAULT output: the next step writes the failure output, even with two valid values in between.
  this->loop_.setup();
  this->publish_(40.0f);
  this->output_.nan_on_write = &this->sensor_;
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, METHOD_OUTPUT);
  this->publish_(41.0f);
  this->publish_(41.5f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
}

TEST_F(ControlLoopTest, UnchangedOutputIsNotRewritten) {
  this->loop_.setup();
  EXPECT_EQ(this->output_.writes, 1);  // the start output
  this->loop_.update();
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, 1);  // START, same value
  this->publish_(40.0f);
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, 2);  // AUTO
  this->loop_.update();
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, 2);  // the method returns the same value
  this->publish_(NAN);
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, 3);  // FAULT
  this->loop_.update();
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, 3);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
}

TEST_F(ControlLoopTest, StateChangeWritesTheSameValueOnce) {
  // The failure output equals the last automatic output: entering FAULT still writes it once, and so does the return.
  this->loop_.set_failure_output(METHOD_OUTPUT);
  this->start_auto_();
  int writes = this->output_.writes;
  this->publish_(NAN);
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, writes + 1);
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, writes + 1);
  this->publish_(41.5f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
  EXPECT_EQ(this->output_.writes, writes + 2);
  this->loop_.update();
  EXPECT_EQ(this->output_.writes, writes + 2);
}

TEST_F(ControlLoopTest, FailureHoldKeepsTheLastOutput) {
  this->loop_.set_failure_output(NAN);
  this->start_auto_();
  this->publish_(NAN);
  this->loop_.update();
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, METHOD_OUTPUT);
  EXPECT_FLOAT_EQ(this->loop_.stub.applied, METHOD_OUTPUT);
}

TEST_F(ControlLoopTest, NoMeasurementWithinTheTimeoutIsAFault) {
  this->loop_.set_sensor_timeout(200);
  this->loop_.setup();
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_START);
  this->loop_.age_last_value(300);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
  EXPECT_TRUE(std::isnan(this->loop_.stub.y));
  // Only late, never invalid: one value is enough to take over.
  this->publish_(42.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
}

TEST_F(ControlLoopTest, MeasurementTooOldIsAFaultAndOneNewValueRecovers) {
  this->loop_.set_sensor_timeout(200);
  this->start_auto_();
  this->loop_.age_last_value(300);  // the sensor stops publishing
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, FAILURE);
  EXPECT_TRUE(std::isnan(this->loop_.stub.y));  // the old value is not used
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
}

TEST_F(ControlLoopTest, SensorTimeoutCountsOnTheLoopClock) {
  // The step reads the time its dispatch started, like the measurement: 300 ms later on that clock is a timeout, even
  // though millis() has hardly moved.
  this->loop_.set_sensor_timeout(200);
  this->start_auto_();
  {
    LoopBlockingGuard guard{nullptr, nullptr, millis() + 300};
    this->loop_.update();
  }
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  LoopBlockingGuard back{nullptr, nullptr, millis()};  // the loop clock back to now for the other tests
}

TEST_F(ControlLoopTest, TimeStepIsMeasured) {
  this->start_auto_();
  delay(30);
  this->loop_.update();
  EXPECT_GE(this->loop_.stub.dt, 0.025f);
  EXPECT_LT(this->loop_.stub.dt, 1.0f);
}

TEST_F(ControlLoopTest, LongTimeStepIsMeasuredInMilliseconds) {
  // Beyond 60 s micros() could have wrapped; the step comes from the millisecond loop clock.
  this->start_auto_();
  this->loop_.age_last_step(90000);
  this->loop_.update();
  EXPECT_NEAR(this->loop_.stub.dt, 90.0f, 1.0f);
}

/// A failure output and what FAULT writes with it: after AUTO, and before the controller took over (or with rejected
/// parameters, when it never does). With hold (NAN) the last output stays.
struct FailureCase {
  const char *name;
  float failure_output;
  float after_auto;
  float before_takeover;
};

class ControlLoopFailureTest : public ControlLoopTest, public ::testing::WithParamInterface<FailureCase> {
 protected:
  void SetUp() override {
    ControlLoopTest::SetUp();
    this->loop_.set_failure_output(this->GetParam().failure_output);
  }
};

INSTANTIATE_TEST_SUITE_P(FailureOutput, ControlLoopFailureTest,
                         ::testing::Values(FailureCase{"Value", FAILURE, FAILURE, FAILURE},
                                           FailureCase{"Hold", NAN, METHOD_OUTPUT, INITIAL}),
                         [](const ::testing::TestParamInfo<FailureCase> &info) { return info.param.name; });

TEST_P(ControlLoopFailureTest, NanThenValueBetweenStepsInAutoIsAFault) {
  // The sensor is faster than the loop: the NaN is followed by a valid value before the next step.
  this->start_auto_();
  this->publish_(NAN);
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);  // at once, not in the next step
  EXPECT_TRUE(this->loop_.status_has_warning());
  this->publish_(41.0f);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, this->GetParam().after_auto);
  EXPECT_FLOAT_EQ(this->loop_.stub.applied, this->GetParam().after_auto);
  EXPECT_EQ(this->loop_.stub.updates, 1);  // only the step of start_auto_()
  this->publish_(41.5f);                   // the second valid value
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_AUTO);
}

TEST_P(ControlLoopFailureTest, NanBeforeTakeoverIsAFault) {
  this->loop_.setup();
  this->publish_(NAN);
  this->loop_.update();
  EXPECT_EQ(this->loop_.state(), LoopState::LOOP_STATE_FAULT);
  EXPECT_FLOAT_EQ(this->output_.level, this->GetParam().before_takeover);
  EXPECT_FLOAT_EQ(this->loop_.stub.applied, this->GetParam().before_takeover);
  EXPECT_EQ(this->loop_.stub.updates, 0);
}

TEST_P(ControlLoopFailureTest, RejectedParametersFailSetup) {
  // The loop never runs, so the actuator keeps the failure output, or the start output with hold.
  this->loop_.stub.accept_limits = false;
  this->loop_.set_output_limits(0.0f, 1.0f);
  this->loop_.setup();
  EXPECT_TRUE(this->loop_.is_failed());
  EXPECT_FLOAT_EQ(this->output_.level, this->GetParam().before_takeover);
  EXPECT_EQ(this->output_.writes, 1);
}

}  // namespace
}  // namespace esphome::control_loop::testing
