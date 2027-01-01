// Unit tests for the ADRC core.

#include <gtest/gtest.h>

#include "esphome/components/adrc_loop/adrc.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace esphome::adrc_loop::testing {
namespace {

// ---------------------------------------------------------------------------------------------------------------
// Helpers

/// ADRC with access to protected state for white-box checks, plus the dead time buffer it needs (slots of 1 s by
/// default).
class TestADRC : public ADRC {
 public:
  TestADRC(float b0, float wc, float wo, uint16_t input_delay = 0, float slot_time = 1.0f) : buffer_(input_delay) {
    this->set_gains(b0, wc, wo);
    this->set_output_limits(0.0f, 1.0f);
    if (input_delay > 0)
      this->set_input_delay(this->buffer_.data(), input_delay, slot_time);
  }
  TestADRC(const TestADRC &) = delete;
  TestADRC &operator=(const TestADRC &) = delete;

  float output() const { return this->u_; }
  float z1() const { return this->z1_; }
  float z2() const { return this->z2_; }
  float slot_rest() const { return this->slot_rest_; }
  float pending_dt() const { return this->pending_dt_; }
  float bump() const { return this->bump_; }
  /// The clamped control law from the estimate as it is now (as update() computes it after its observer step).
  float law(float r) const { return this->clamp_((this->wc_ * (r - this->z1_) - this->z2_) * this->inv_b0_); }
  /// True if every dead time buffer entry equals u.
  bool delay_all(float u) const {
    for (uint16_t i = 0; i < this->delay_len_; i++) {
      if (this->delay_buf_[i] != u)
        return false;
    }
    return this->delay_len_ > 0;
  }
  /// Advances the dead time buffer with the held output u over dt; returns what reached the plant.
  float advance(float u, float dt) {
    this->u_ = u;
    return this->delay_advance_(dt);
  }

 protected:
  std::vector<float> buffer_;
};

/// Test plant: dy/dt = d + b * u(t - dead_time), forward Euler with step h.
struct Plant {
  float y;
  float d;
  float b;
  std::vector<float> delay;  // dead time in samples
  size_t pos = 0;

  Plant(float y0, float d0, float b0, size_t dead_samples = 0, float u0 = 0.0f)
      : y(y0), d(d0), b(b0), delay(dead_samples, u0) {}

  void step(float u, float h) {
    float u_eff = u;
    if (!delay.empty()) {
      u_eff = delay[pos];
      delay[pos] = u;
      pos = (pos + 1) % delay.size();
    }
    y += h * (d + b * u_eff);
  }
};

/// Step response metrics: overshoot beyond r (in the direction of the step) and last time |y - r| > tol.
struct StepResult {
  float overshoot;
  float settle_time;
  float final_error;
};

StepResult run_step(ADRC &c, Plant &p, float r, float t_end, float tol, float h = 1.0f) {
  StepResult res{0.0f, 0.0f, 0.0f};
  float dir = (r > p.y) ? 1.0f : -1.0f;
  for (float t = 0.0f; t < t_end;) {  // simulated time, summed in float like the sample times the hub measures
    float u = c.update(p.y, r, h, true);
    p.step(u, h);
    float over = dir * (p.y - r);
    if (over > res.overshoot)
      res.overshoot = over;
    if (std::fabs(p.y - r) > tol)
      res.settle_time = t + h;
    t += h;
  }
  res.final_error = p.y - r;
  return res;
}

/// Runs controller and plant for `seconds` with sample time h and setpoint r.
void run(ADRC &c, Plant &p, float r, float seconds, float h = 1.0f) {
  for (float t = 0.0f; t < seconds;) {
    p.step(c.update(p.y, r, h, true), h);
    t += h;
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Golden values from an independent reference of the same algorithm (a Python script, kept outside ESPHome): the
// observer z1 += h * (z2 + b0 * u - 2 * wo * (z1 - y)), z2 -= h * wo^2 * (z1 - y) with one forward Euler step per
// sample (h * wo <= 0.4 here, so the core takes no sub-steps either), the control law u = (wc * (r - z1) - z2) / b0
// clamped to 0..1, and the observer fed the clamped output. Computed in double and rounded to 1e-6, with b0 = -0.1,
// wc = 0.05, wo = 0.2, on the plant dy/dt = 0.05 - 0.1 * u (also forward Euler, same step) from y = 60 with r = 65;
// each row is the state after step k. The core runs in float, which deviates by about 5e-5.

struct GoldenRow {
  int k;
  double y, u, z2;
};

// GOLDEN: steps of 1 s
const GoldenRow GOLDEN[] = {
    {0, 60.05, 0.0, 0.0},
    {30, 61.55, 0.0, 0.049567},
    {60, 63.05, 0.0, 0.049999},
    {90, 64.420318, 0.198362, 0.04876},
    {120, 64.880852, 0.434205, 0.049412},  // NOLINT(modernize-use-std-numbers): a golden value, not log10(e)
    {150, 64.976463, 0.486886, 0.049874},
    {180, 64.99538, 0.497422, 0.049975},
    {210, 64.999094, 0.499494, 0.049995},
    {240, 64.999822, 0.499901, 0.049999},
    {270, 64.999965, 0.499981, 0.05},
};

// GOLDEN_DELAY5: input delay of 5 steps (the plant has none, so this checks the buffer)
const GoldenRow GOLDEN_DELAY5[] = {
    {0, 60.05, 0.0, 0.0},
    {30, 61.55, 0.0, 0.049567},
    {60, 63.05, 0.0, 0.049999},
    {90, 64.432403, 0.164362, 0.044446},
    {120, 64.96202, 0.431371, 0.045232},
    {150, 65.027667, 0.501733, 0.048879},
    {180, 65.011266, 0.505322, 0.049983},
    {210, 65.001583, 0.501537, 0.050073},
    {240, 64.999708, 0.500108, 0.050024},
    {270, 64.999799, 0.499927, 0.050002},
};

// GOLDEN_UNEVEN: dt cycling 1, 0.5, 2, 1.5 s
const GoldenRow GOLDEN_UNEVEN[] = {
    {0, 60.05, 0.0, 0.0},
    {30, 61.925, 0.0, 0.049939},
    {60, 63.8, 0.0, 0.05},
    {90, 64.826025, 0.400175, 0.048754},
    {120, 64.979152, 0.487491, 0.049805},
    {150, 64.997584, 0.498552, 0.049977},
    {180, 64.999723, 0.499832, 0.049997},
    {210, 64.999968, 0.499981, 0.05},
    {240, 64.999996, 0.499998, 0.05},
    {270, 65.0, 0.5, 0.05},
};

/// Runs the core on the golden plant and compares y, u and z2 with each row (1e-4); input_delay in steps, uneven:
/// dt cycles through UNEVEN_DT instead of 1 s.
template<size_t N> void check_golden(const GoldenRow (&rows)[N], uint16_t input_delay, bool uneven) {
  static const float UNEVEN_DT[] = {1.0f, 0.5f, 2.0f, 1.5f};
  TestADRC c(-0.1f, 0.05f, 0.2f, input_delay);
  float y = 60.0f;
  size_t row = 0;
  for (int k = 0; k <= rows[N - 1].k; k++) {
    float h = uneven ? UNEVEN_DT[k % 4] : 1.0f;
    float u = c.update(y, 65.0f, h, true);
    y += h * (0.05f - 0.1f * u);
    if (row < N && rows[row].k == k) {
      EXPECT_NEAR(y, rows[row].y, 1e-4);
      EXPECT_NEAR(u, rows[row].u, 1e-4);
      EXPECT_NEAR(c.z2(), rows[row].z2, 1e-4);
      row++;
    }
  }
  EXPECT_TRUE(row == N);
}

TEST(ADRCTest, GoldenValues) { check_golden(GOLDEN, 0, false); }
TEST(ADRCTest, GoldenValuesWithInputDelay) { check_golden(GOLDEN_DELAY5, 5, false); }
TEST(ADRCTest, GoldenValuesWithUnevenDt) { check_golden(GOLDEN_UNEVEN, 0, true); }

// ---------------------------------------------------------------------------------------------------------------
// Control behaviour. Plant as in the golden values: dy/dt = 0.05 - 0.1 * u, steady state at u = 0.5 for any y.

TEST(ADRCTest, StepResponse) {
  // Closed loop should behave roughly like a first-order lag with time constant 1 / wc = 20 s.
  TestADRC c(-0.1f, 0.05f, 0.2f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f);
  StepResult res = run_step(c, p, 63.0f, 400.0f, 0.02f);
  EXPECT_LT(res.overshoot, 0.05f);
  EXPECT_LT(res.settle_time, 150.0f);
  EXPECT_NEAR(res.final_error, 0.0, 1e-3);
}

TEST(ADRCTest, DisturbanceStepIsRejected) {
  TestADRC c(-0.1f, 0.05f, 0.2f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f);
  p.d = 0.07f;
  float max_dev = 0.0f;
  for (int k = 0; k < 400; k++) {
    p.step(c.update(p.y, 65.0f, 1.0f, true), 1.0f);
    max_dev = std::fmax(max_dev, std::fabs(p.y - 65.0f));
  }
  EXPECT_LT(max_dev, 0.5f);
  EXPECT_NEAR(p.y, 65.0, 1e-3);
  EXPECT_NEAR(c.z2(), 0.07, 1e-4);
  EXPECT_NEAR(c.output(), 0.7, 1e-3);
}

TEST(ADRCTest, SaturationWithoutWindup) {
  TestADRC c(-0.1f, 0.05f, 0.2f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f);
  // Disturbance larger than the maximum output can remove: output saturates, y drifts up.
  p.d = 0.15f;
  run(c, p, 65.0f, 300.0f);
  EXPECT_NEAR(c.output(), 1.0, 0.0);
  // The observer sees the clamped output and still estimates the true disturbance.
  EXPECT_NEAR(c.z2(), 0.15, 1e-3);
  EXPECT_NEAR(c.z1(), p.y, 0.05);
  // Disturbance gone: y comes back to r without a windup undershoot.
  p.d = 0.05f;
  StepResult res = run_step(c, p, 65.0f, 600.0f, 0.02f);
  EXPECT_LT(res.overshoot, 0.1f);  // y comes from above, so this is the dip below r
  EXPECT_NEAR(res.final_error, 0.0, 1e-3);
}

/// Controller b0 off by `factor` from the true plant gain -0.1: setpoint step, then a disturbance step.
void check_wrong_b0(float factor) {
  TestADRC c(-0.1f * factor, 0.05f, 0.2f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f);
  StepResult res = run_step(c, p, 63.0f, 600.0f, 0.02f);
  p.d = 0.07f;
  float max_dev = 0.0f;
  for (int k = 0; k < 600; k++) {
    p.step(c.update(p.y, 63.0f, 1.0f, true), 1.0f);
    max_dev = std::fmax(max_dev, std::fabs(p.y - 63.0f));
  }
  EXPECT_LT(res.overshoot, 0.5f);
  EXPECT_LT(res.settle_time, 400.0f);
  EXPECT_LT(max_dev, 1.0f);
  EXPECT_NEAR(p.y, 63.0, 1e-2);
}

TEST(ADRCTest, WrongB0TimesTwoStaysStable) { check_wrong_b0(2.0f); }
TEST(ADRCTest, WrongB0TimesHalfStaysStable) { check_wrong_b0(0.5f); }

// ---------------------------------------------------------------------------------------------------------------
// Dead time

/// Wood-stove-like tuning: wc = 0.02 1/s, wo = 4 * wc, plant dead time 20 s, setpoint step 65 -> 62.
/// With half_nan, every other measurement is NaN.
StepResult dead_time_step(uint16_t input_delay, bool half_nan) {
  TestADRC c(-0.1f, 0.02f, 0.08f, input_delay);
  Plant p(65.0f, 0.05f, -0.1f, 20, 0.0f);
  run(c, p, 65.0f, 1500.0f);
  StepResult res{0.0f, 0.0f, 0.0f};
  for (int k = 0; k < 1500; k++) {
    float y = (half_nan && (k % 2) != 0) ? NAN : p.y;
    p.step(c.update(y, 62.0f, 1.0f, true), 1.0f);
    res.overshoot = std::fmax(res.overshoot, 62.0f - p.y);
    if (std::fabs(p.y - 62.0f) > 0.05f)
      res.settle_time = static_cast<float>(k + 1);
  }
  res.final_error = p.y - 62.0f;
  return res;
}

TEST(ADRCTest, DeadTimeWithInputDelay) {
  StepResult with = dead_time_step(20, false);
  StepResult without = dead_time_step(0, false);
  EXPECT_LT(with.overshoot, 0.3f);
  EXPECT_LT(with.settle_time, 600.0f);
  EXPECT_NEAR(with.final_error, 0.0, 1e-2);
  EXPECT_LT(with.overshoot, without.overshoot);
}

TEST(ADRCTest, DeadTimeBufferAdvancesOnNan) {
  // Every other measurement NaN: the buffer must still advance with the time, otherwise a delay of 20 slots would
  // cover 40 s and the loop would limit-cycle.
  StepResult res = dead_time_step(20, true);
  EXPECT_LT(res.overshoot, 0.1f);
  EXPECT_LT(res.settle_time, 600.0f);
  EXPECT_NEAR(res.final_error, 0.0, 1e-2);
}

/// Time grid: the buffer advances by the elapsed time in whole slots, not by calls.
TEST(ADRCTest, DelayGridAdvancesByTime) {
  TestADRC c(1.0f, 0.1f, 0.4f, 4);
  EXPECT_TRUE(c.delay_all(0.0f));
  for (int k = 1; k <= 4; k++)
    EXPECT_NEAR(c.advance(static_cast<float>(k), 1.0f), 0.0, 1e-6);  // buffer now 1, 2, 3, 4 (oldest first)
  EXPECT_NEAR(c.advance(5.0f, 2.0f), 1.5, 1e-6);                     // late call: two slots, mean of 1 and 2
  EXPECT_NEAR(c.advance(6.0f, 0.4f), 3.0, 1e-6);  // early call: within the slot, 3 is reaching the plant
  EXPECT_NEAR(c.advance(6.0f, 0.7f), 3.0, 1e-6);  // 1.1 slots: one slot, 0.1 s carried over
  // Jitter around one slot: one slot per call, the rest does not add up.
  for (int k = 0; k < 40; k++)
    c.advance(7.0f, (k % 2) != 0 ? 0.98f : 1.02f);
  EXPECT_TRUE(c.delay_all(7.0f));
  // Longer than the whole buffer: mean over the elapsed time, then everything is the held output.
  for (int k = 0; k < 4; k++)
    c.advance(8.0f, 1.0f);  // buffer 8, 8, 8, 8
  // 8.1 slots, as 0.1 s is still carried over from the 1.1 slots above.
  EXPECT_NEAR(c.advance(0.0f, 8.0f), 4 * 8.0f / 8.1f, 1e-5);
  EXPECT_TRUE(c.delay_all(0.0f));
}

/// A step of half a slot rounds up to one slot and leaves the rest at -0.5 slot; a very short step after it must count
/// as no slot, not as -1 (which as a slot count would be 65535).
TEST(ADRCTest, DeadTimeShortStepAfterHalfSlot) {
  TestADRC c(0.1f, 0.05f, 0.2f, 5);
  c.track(20.0f, 20.0f, 0.3f, 1.0f, true);
  c.update(20.0f, 21.0f, 0.5f, true);
  float u = c.update(20.0f, 21.0f, 1e-9f, true);
  EXPECT_TRUE(std::isfinite(u) && u >= 0.0f && u <= 1.0f);
  EXPECT_GT(c.slot_rest(), -0.75f);
  EXPECT_LT(c.slot_rest(), 0.0f);
}

/// Dead time 20 s with calls that are often late (every fourth comes after 2 s instead of 1 s): on the time grid the
/// delay stays 20 s, so the loop settles as with regular calls.
TEST(ADRCTest, DeadTimeWithLateCalls) {
  TestADRC c(-0.1f, 0.02f, 0.08f, 20);
  Plant p(65.0f, 0.05f, -0.1f, 20, 0.0f);
  run(c, p, 65.0f, 1500.0f);
  float overshoot = 0.0f;
  float u = c.output();
  float since = 0.0f;
  for (int k = 0, call = 0; k < 1500; k++) {
    since += 1.0f;
    bool late = (call % 4) == 3;
    if (since >= (late ? 2.0f : 1.0f)) {
      u = c.update(p.y, 62.0f, since, true);
      since = 0.0f;
      call++;
    }
    p.step(u, 1.0f);
    overshoot = std::fmax(overshoot, 62.0f - p.y);
  }
  EXPECT_NEAR(p.y, 62.0, 2e-2);
  EXPECT_LT(overshoot, 0.3f);
}

/// Dead time with a wrong gain: response time 4 x delay stays stable for a plant gain of half or
/// twice b0.
void check_dead_time_wrong_gain(float factor) {
  const float wc = 1.0f / 80.0f;  // response time 80 s, delay 20 s, steps of 1 s
  TestADRC c(-0.1f, wc, 4.0f * wc, 20);
  Plant p(65.0f, 0.025f, -0.1f * factor, 20, 0.0f);  // disturbance small enough for both gains (u at most 0.5)
  run(c, p, 65.0f, 2000.0f);
  float late = 0.0f;
  for (int k = 0; k < 3000; k++) {
    p.step(c.update(p.y, 62.0f, 1.0f, true), 1.0f);
    if (k >= 2500)
      late = std::fmax(late, std::fabs(p.y - 62.0f));
  }
  EXPECT_LT(late, 0.05f);
}
TEST(ADRCTest, DeadTimeWithGainTimesTwoStaysStable) { check_dead_time_wrong_gain(2.0f); }
TEST(ADRCTest, DeadTimeWithGainTimesHalfStaysStable) { check_dead_time_wrong_gain(0.5f); }

/// A plant that settles by itself, with values from step tests on a real water circuit (pump speed to outlet
/// temperature): dead time 60 s, gain 0.097 and 0.077 K/s, time constant 357 and 666 s for a step up and down. The
/// controller is set from the test: gain 0.1, response time 250 s, delay 60 s. A load of 0.02 K/s, which would move the
/// value by 7 to 13 K at a fixed output, must stay below 3 K and be below 1 K again within 20 min.
void check_step_test_plant(float gain, float time_constant, size_t dead_time) {
  const float wc = 1.0f / 250.0f;
  TestADRC c(-0.1f, wc, 4.0f * wc, 60);
  const float heat = gain * 0.45f;  // settled at 45 % output
  Plant p(65.0f, heat, -gain, dead_time, 0.45f);
  for (int t = 0; t < 1500; t++)  // fixed output, so that the estimate knows the heat before the controller takes over
    c.track(p.y, 65.0f, 0.45f, 1.0f, true);
  float peak = 0.0f, late = 0.0f;
  int back = 0;
  for (int t = 0; t < 6000; t++) {
    const float load = t >= 600 ? 0.02f : 0.0f;
    p.d = heat + load - (p.y - 65.0f) / time_constant;
    p.step(c.update(std::round(p.y * 16.0f) / 16.0f, 65.0f, 1.0f, true), 1.0f);  // sensor steps of 1/16 K
    const float error = std::fabs(p.y - 65.0f);
    peak = std::fmax(peak, error);
    if (error > 1.0f)
      back = t + 1 - 600;
    if (t >= 4200)
      late = std::fmax(late, error);
  }
  EXPECT_LT(peak, 3.0f);
  EXPECT_LT(back, 1200);
  EXPECT_LT(late, 0.1f);
}
TEST(ADRCTest, StepTestPlantRejectsLoad) {
  check_step_test_plant(0.097f, 357.0f, 60);
  check_step_test_plant(0.077f, 666.0f, 60);
}
TEST(ADRCTest, StepTestPlantWithWrongValuesRejectsLoad) {
  check_step_test_plant(0.194f, 357.0f, 60);
  check_step_test_plant(0.0485f, 357.0f, 60);
  check_step_test_plant(0.097f, 357.0f, 90);
}

// ---------------------------------------------------------------------------------------------------------------
// Time steps: sub-steps, sample times above the step limit, jitter, gaps

TEST(ADRCTest, StableAtStepLimitWithWrongB0) {
  // Sample time 0.5 / wo, b0 four times too small (controller gain x4), wo = 3 * wc: just below the stability limit
  // of the sampled loop (h * wo = 0.52). It must settle, not limit-cycle.
  TestADRC c(-0.025f, 0.2f / 3.0f, 0.2f);
  float h = 0.5f / 0.2f;
  Plant p(60.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 5000.0f, h);
  float y_min = 1e9f, y_max = -1e9f;
  for (int k = 0; k < 200; k++) {
    p.step(c.update(p.y, 65.0f, h, true), h);
    y_min = std::fmin(y_min, p.y);
    y_max = std::fmax(y_max, p.y);
  }
  EXPECT_NEAR(y_min, 65.0, 1e-2);
  EXPECT_NEAR(y_max, 65.0, 1e-2);
}

// The update interval limit of the YAML checks (MAX_H_WO in control_loop.py) assumes the plant reacts up to
// twice as strongly as b0 says: at h * wo = 0.68 (wo = 2 * wc) and 0.7 (wo = 4 * wc) that loop must settle.
TEST(ADRCTest, StableAtIntervalLimitWithGainTimesTwo) {
  for (float factor : {2.0f, 4.0f}) {
    TestADRC c(-0.05f, 0.2f / factor, 0.2f);
    float h = (factor == 2.0f ? 0.68f : 0.7f) / 0.2f;
    Plant p(60.0f, 0.05f, -0.1f);
    run(c, p, 65.0f, 5000.0f, h);
    float y_min = 1e9f, y_max = -1e9f;
    for (int k = 0; k < 200; k++) {
      p.step(c.update(p.y, 65.0f, h, true), h);
      y_min = std::fmin(y_min, p.y);
      y_max = std::fmax(y_max, p.y);
    }
    EXPECT_NEAR(y_min, 65.0, 1e-2);
    EXPECT_NEAR(y_max, 65.0, 1e-2);
  }
}

// The dead time limits of the YAML checks (MAX_DELAY_PER_RESPONSE in control_loop.py): the largest delay they allow at
// corners and in the middle of the table, for a plant that reacts twice as strongly as b0 says. test_config_errors.py
// checks that these are the slots the table gives.
TEST(ADRCTest, StableAtDelayLimitWithGainTimesTwo) {
  struct Point {
    float factor, h_wo;
    uint16_t slots;
  };
  for (const Point &k : {Point{2.0f, 0.05f, 15}, Point{2.0f, 0.3f, 1}, Point{4.0f, 0.05f, 26}, Point{4.0f, 0.3f, 3},
                         Point{4.0f, 0.4f, 1}, Point{10.0f, 0.05f, 56}, Point{10.0f, 0.3f, 7}, Point{10.0f, 0.7f, 2}}) {
    const float wc = k.h_wo / k.factor;  // steps of 1 s
    TestADRC c(1.0f, wc, k.h_wo, k.slots);
    c.set_output_limits(-1e30f, 1e30f);  // linear: a limit would hide growth
    c.track(1.0f, 0.0f, 0.0f, 1.0f, true);
    Plant p(1.0f, 0.0f, 2.0f, k.slots, 0.0f);
    const int steps = static_cast<int>(2000.0f / wc);
    float middle = 0.0f, late = 0.0f;
    for (int i = 0; i < steps; i++) {
      p.step(c.update(p.y, 0.0f, 1.0f, true), 1.0f);
      if (i >= steps * 4 / 10 && i < steps / 2)
        middle = std::fmax(middle, std::fabs(p.y));
      if (i >= steps * 9 / 10)
        late = std::fmax(late, std::fabs(p.y));
    }
    EXPECT_TRUE(late < 0.5f * middle || late < 1e-6f)
        << "observer_factor " << k.factor << ", h * wo " << k.h_wo << ": " << middle << " -> " << late;
  }
}

/// The controller gets NaN except for `valid_of` of every `period` calls; dt cycles through dts.
void check_settles(float wo, const float *dts, size_t n_dts, int valid_of, int period) {
  TestADRC c(-0.1f, wo / 4.0f, wo);
  Plant p(60.0f, 0.05f, -0.1f);
  float y_min = 1e9f, y_max = -1e9f;
  for (int k = 0; k < 20000; k++) {
    float dt = dts[k % n_dts];
    bool valid = (k % period) < valid_of;
    p.step(c.update(valid ? p.y : NAN, 65.0f, dt, true), dt);
    if (k >= 19000) {
      y_min = std::fmin(y_min, p.y);
      y_max = std::fmax(y_max, p.y);
    }
  }
  EXPECT_NEAR(y_min, 65.0, 2e-2);
  EXPECT_NEAR(y_max, 65.0, 2e-2);
  EXPECT_NEAR(c.z2(), 0.05, 2e-3);
}

TEST(ADRCTest, SampleTimeAboveStepLimitSettles) {
  // 5 s sample time with wo = 0.2 (h * wo = 1): with one Euler step per sample the loop would limit-cycle; the
  // sub-steps keep it stable. Then a valid value only every 7 or 15 s with wo = 0.08.
  static const float DT5[] = {5.0f};
  check_settles(0.2f, DT5, 1, 1, 1);
  static const float DT3[] = {3.0f};
  check_settles(0.2f, DT3, 1, 1, 1);
  static const float DT1[] = {1.0f};
  check_settles(0.08f, DT1, 1, 1, 7);
  check_settles(0.08f, DT1, 1, 1, 15);
}

TEST(ADRCTest, JitterAroundStepLimitSettles) {
  // Sample time at the sub-step length plus a few ms jitter: must not switch behaviour around the limit.
  static const float JITTER[] = {2.49f, 2.51f};
  check_settles(0.2f, JITTER, 2, 1, 1);
}

TEST(ADRCTest, PeriodicNanPatternsSettle) {
  static const float DT1[] = {1.0f};
  check_settles(0.2f, DT1, 1, 2, 4);
  check_settles(0.12f, DT1, 1, 1, 5);
}

TEST(ADRCTest, NanMeasurementHoldsOutputAndKeepsTime) {
  // Controller a gets a value every 2 s; controller b every second, but every other value is NaN. b predicts over
  // the skipped time with the held output and then corrects over its own 1 s step, so both estimates stay close.
  TestADRC a(-0.1f, 0.05f, 0.2f), b(-0.1f, 0.05f, 0.2f);
  Plant p(60.0f, 0.05f, -0.1f);
  for (int k = 0; k < 40; k += 2) {
    float ua = a.update(p.y, 65.0f, 2.0f, true);
    float ub = b.update(p.y, 65.0f, 1.0f, true);
    // A NaN setpoint is held in the same way.
    float ub2 = (k % 4) == 0 ? b.update(NAN, 65.0f, 1.0f, true) : b.update(p.y, NAN, 1.0f, true);
    EXPECT_NEAR(ub2, ub, 0.0);
    EXPECT_NEAR(ub, ua, 1e-6);
    p.step(ua, 2.0f);
  }
  EXPECT_NEAR(b.pending_dt(), 1.0, 0.0);
  b.update(p.y, 65.0f, 1.0f, true);
  a.update(p.y, 65.0f, 2.0f, true);
  EXPECT_NEAR(b.z1(), a.z1(), 0.1);
  EXPECT_NEAR(b.z2(), a.z2(), 0.002);
  EXPECT_NEAR(b.z2(), 0.05, 0.002);
}

/// Waiting for the first measurement (NaN at boot) is not integrated: the first estimate starts from it alone.
TEST(ADRCTest, NoTimeBeforeTheFirstMeasurement) {
  TestADRC c(-0.1f, 0.02f, 0.08f);
  for (int k = 0; k < 30; k++)
    c.track(NAN, 65.0f, 1.0f, 1.0f, true);
  EXPECT_NEAR(c.pending_dt(), 0.0, 0.0);
  c.track(65.0f, 65.0f, 1.0f, 1.0f, true);
  // One step of 1 s from z1 = y and the disturbance that the output of 1 holds: nothing moves.
  EXPECT_NEAR(c.z1(), 65.0, 1e-5);
  EXPECT_NEAR(c.z2(), 0.1, 1e-6);
}

/// During a sensor gap the output changes. The observer accounts for the output the plant got in the gap and does
/// not correct with the late measurement over the whole gap: afterwards its estimate is about the same as that of a
/// twin that got every measurement.
TEST(ADRCTest, GapPredictsWithTheOutputInIt) {
  const float wc = 0.1f;
  TestADRC gap(0.5f, wc, 4.0f * wc, 3), twin(0.5f, wc, 4.0f * wc, 3);  // dead time 3 s, steps of 1 s
  Plant p(20.0f, -0.25f, 0.5f, 3, 0.0f), q(20.0f, -0.25f, 0.5f, 3, 0.0f);
  run(gap, p, 30.0f, 400.0f);
  run(twin, q, 30.0f, 400.0f);
  for (int k = 0; k < 7; k++) {  // 7 s, shorter than the restart limit of 20 s; the output is set to 1
    gap.track(NAN, 30.0f, 1.0f, 1.0f, true);
    twin.track(q.y, 30.0f, 1.0f, 1.0f, true);
    p.step(1.0f, 1.0f);
    q.step(1.0f, 1.0f);
  }
  gap.track(p.y, 30.0f, 1.0f, 1.0f, true);
  twin.track(q.y, 30.0f, 1.0f, 1.0f, true);
  EXPECT_NEAR(gap.z2(), twin.z2(), 0.02);
  EXPECT_NEAR(gap.z1(), twin.z1(), 0.15);  // the twin's z1 has been corrected every step
}

TEST(ADRCTest, GapRestartsObserver) {
  TestADRC c(-0.1f, 0.05f, 0.2f, 5);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f);
  float z2 = c.z2();
  // Sensor away for 60 s, longer than 16 sub-steps of 0.5 / wo = 40 s, while the plant gets the held output.
  float u_held = c.output();
  for (int k = 0; k < 60; k++) {
    c.update(NAN, 65.0f, 1.0f, true);
    p.step(u_held, 1.0f);
  }
  p.y += 3.0f;  // something happened meanwhile
  c.update(p.y, 65.0f, 1.0f, true);
  EXPECT_NEAR(c.z1(), p.y, 0.0);  // restarted from the measurement
  EXPECT_NEAR(c.z2(), z2, 0.0);   // disturbance estimate kept
  EXPECT_TRUE(c.delay_all(u_held));
  run(c, p, 65.0f, 400.0f);
  EXPECT_NEAR(p.y, 65.0, 1e-2);
}

TEST(ADRCTest, GapLimitFromBothSides) {
  // 16 sub-steps of 0.5 / wo = 40 s: a shorter step corrects the estimate, a longer one restarts it from y.
  for (float dt : {39.0f, 41.0f}) {
    TestADRC c(-0.1f, 0.05f, 0.2f);
    Plant p(65.0f, 0.05f, -0.1f);
    run(c, p, 65.0f, 600.0f);
    float z2 = c.z2();
    c.update(75.0f, 65.0f, dt, true);
    EXPECT_EQ(c.z2() == z2, dt > 40.0f) << dt;
  }
}

TEST(ADRCTest, OverflowedSampleKeepsItsTime) {
  // A glitch after a skipped sample: the next valid one covers both.
  TestADRC c(-0.1f, 1.0f, 4.0f);
  c.update(65.0f, 65.0f, 0.1f, true);
  c.update(NAN, 65.0f, 0.2f, true);
  c.update(3e38f, 65.0f, 0.1f, true);
  EXPECT_NEAR(c.pending_dt(), 0.3f, 1e-6);
}

TEST(ADRCTest, GapFillsDelayBuffer) {
  // Different outputs in the buffer, then one step longer than the restart limit: the buffer holds the held output.
  TestADRC c(-0.1f, 0.05f, 0.2f, 4);
  static const float U[] = {0.1f, 0.9f, 0.3f, 0.7f, 0.4f};
  for (float u : U)
    c.track(65.0f, 65.0f, u, 1.0f, true);
  EXPECT_FALSE(c.delay_all(0.4f));
  c.update(65.0f, 65.0f, 60.0f, true);
  EXPECT_TRUE(c.delay_all(0.4f));
}

TEST(ADRCTest, IgnoresNonPositiveDt) {
  TestADRC c(-0.1f, 0.05f, 0.2f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f);
  float u = c.output(), z1 = c.z1(), z2 = c.z2();
  EXPECT_NEAR(c.update(70.0f, 65.0f, 0.0f, true), u, 0.0);
  EXPECT_NEAR(c.update(70.0f, 65.0f, -1.0f, true), u, 0.0);
  EXPECT_NEAR(c.update(70.0f, 65.0f, NAN, true), u, 0.0);
  EXPECT_NEAR(c.update(70.0f, 65.0f, INFINITY, true), u, 0.0);
  EXPECT_NEAR(c.z1(), z1, 0.0);
  EXPECT_NEAR(c.z2(), z2, 0.0);
  EXPECT_NEAR(c.pending_dt(), 0.0, 0.0);
}

TEST(ADRCTest, HugeFiniteMeasurementDoesNotPoisonState) {
  // A single glitch far out of range but finite (a misread register), with a fast observer (wo 4 /s, 100 ms steps):
  // its correction overflows float. The sample is dropped as a NaN would be and the loop holds the setpoint.
  for (float big : {3e38f, -3e38f, std::numeric_limits<float>::max(), 1e37f}) {
    TestADRC c(-0.1f, 1.0f, 4.0f);
    Plant p(65.0f, 0.05f, -0.1f);
    run(c, p, 65.0f, 600.0f, 0.1f);
    float z2 = c.z2();
    EXPECT_TRUE(std::isfinite(c.update(big, 65.0f, 0.1f, true)));
    EXPECT_TRUE(std::isfinite(c.z1()) && std::isfinite(c.z2()));
    run(c, p, 65.0f, 600.0f, 0.1f);
    EXPECT_NEAR(c.z2(), z2, 1e-3);
    EXPECT_NEAR(p.y, 65.0f, 1e-2);
  }
  // Two in a row: the estimate itself is out of range and starts over from the measurement.
  TestADRC c(-0.1f, 1.0f, 4.0f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f, 0.1f);
  c.update(3e38f, 65.0f, 0.1f, true);
  c.update(3e38f, 65.0f, 0.1f, true);
  EXPECT_NEAR(c.z1(), 3e38f, 0.0);
  EXPECT_NEAR(c.z2(), 0.0f, 0.0);
  run(c, p, 65.0f, 600.0f, 0.1f);
  EXPECT_NEAR(p.y, 65.0f, 1e-2);
}

TEST(ADRCTest, HugeFiniteMeasurementWhileTrackingIsDropped) {
  // The same glitch in track(): the estimate stays as it was, and the applied output is still taken over.
  TestADRC c(-0.1f, 1.0f, 4.0f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f, 0.1f);
  float z1 = c.z1(), z2 = c.z2();
  c.track(3e38f, 65.0f, 0.4f, 0.1f, true);
  EXPECT_NEAR(c.output(), 0.4f, 0.0f);
  EXPECT_NEAR(c.z1(), z1, 0.0f);
  EXPECT_NEAR(c.z2(), z2, 0.0f);
}

TEST(ADRCTest, FiniteOutlierIsLearnedWithSlowObserver) {
  // The limit of the overflow guard: with a slow observer (wood stove: b0 -0.1, wc 0.025, wo 0.1, 1 s steps) even
  // 3e38 does not overflow the estimate. A single finite outlier is then learned like a real value: the output sits at
  // a limit for minutes until the estimate has decayed. The core cannot tell a glitch from a real value; the sensor
  // needs a filter for that. This test documents how long it takes.
  for (float big : {1e10f, 1e20f, 3e38f, -3e38f}) {
    TestADRC c(-0.1f, 0.025f, 0.1f);
    Plant p(65.0f, 0.05f, -0.1f);
    run(c, p, 65.0f, 3600.0f);
    float u = c.update(big, 65.0f, 1.0f, true);
    EXPECT_TRUE(std::isfinite(c.z1()) && std::isfinite(c.z2()));
    p.step(u, 1.0f);
    int at_limit = (u <= 0.0f || u >= 1.0f) ? 1 : 0;
    for (int t = 1; t < 7200; t++) {
      u = c.update(p.y, 65.0f, 1.0f, true);
      p.step(u, 1.0f);
      if (u <= 0.0f || u >= 1.0f)
        at_limit++;
    }
    EXPECT_GE(at_limit, 60);       // at least a minute at a limit
    EXPECT_NEAR(p.y, 65.0f, 0.5);  // and back at the setpoint within two hours
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Configuration

TEST(ADRCTest, RejectsInvalidConfiguration) {
  ADRC c;
  EXPECT_FALSE(c.set_gains(0.0f, 0.05f, 0.2f));
  EXPECT_FALSE(c.set_gains(NAN, 0.05f, 0.2f));
  EXPECT_FALSE(c.set_gains(-1e-39f, 0.05f, 0.2f));  // 1 / b0 is not finite
  EXPECT_FALSE(c.set_gains(-0.1f, 0.0f, 0.2f));
  EXPECT_FALSE(c.set_gains(-0.1f, 0.05f, -1.0f));
  EXPECT_FALSE(c.set_gains(-0.1f, INFINITY, 0.2f));
  EXPECT_TRUE(c.set_gains(-0.1f, 0.05f, 0.2f));
  EXPECT_FALSE(c.set_output_limits(1.0f, 1.0f));
  EXPECT_FALSE(c.set_output_limits(1.0f, 0.0f));
  EXPECT_FALSE(c.set_output_limits(NAN, 1.0f));
  EXPECT_TRUE(c.set_output_limits(0.2f, 1.0f));
  EXPECT_NEAR(c.update(NAN, 65.0f, 1.0f, true), 0.2f, 0.0);  // not started yet: the output follows u_min
  float buffer[5];
  EXPECT_FALSE(c.set_input_delay(nullptr, 5, 1.0f));
  EXPECT_FALSE(c.set_input_delay(buffer, 5, 0.0f));
  EXPECT_FALSE(c.set_input_delay(buffer, 5, NAN));
  EXPECT_TRUE(c.set_input_delay(nullptr, 0, 0.0f));
  EXPECT_EQ(c.get_input_delay(), 0);
  EXPECT_TRUE(c.set_input_delay(buffer, 5, 1.0f));
  EXPECT_EQ(c.get_input_delay(), 5);
}

TEST(ADRCTest, DelayBufferFilledAtStart) {
  // Before the first update the buffer follows u_min.
  TestADRC c(-0.1f, 0.05f, 0.2f, 4);
  EXPECT_TRUE(c.delay_all(0.0f));
  c.set_output_limits(0.3f, 1.0f);
  EXPECT_TRUE(c.delay_all(0.3f));
  // Warm start with track(): u_applied counts as applied before, so the whole buffer holds it.
  TestADRC w(-0.1f, 0.05f, 0.2f, 4);
  w.track(65.0f, 65.0f, 0.7f, 1.0f, true);
  EXPECT_TRUE(w.delay_all(0.7f));
  // A warm start value from track() survives set_output_limits() before the first valid sample.
  TestADRC v(-0.1f, 0.05f, 0.2f, 4);
  v.track(NAN, 65.0f, 0.7f, 1.0f, true);
  v.set_output_limits(0.1f, 0.9f);
  EXPECT_NEAR(v.output(), 0.7f, 0.0);
  EXPECT_NEAR(v.update(65.0f, 65.0f, 1.0f, true), 0.7f, 1e-6);
}

// ---------------------------------------------------------------------------------------------------------------
// Bumpless transfer after track()

TEST(ADRCTest, TrackObserverUsesPreviouslyAppliedOutput) {
  // While tracking, the observer integrates with the output applied during the last interval, not the new one.
  // Compared with the observer equations written out (b0 = -0.1, wo = 0.2, h = 1).
  TestADRC c(-0.1f, 0.05f, 0.2f);
  static const float U[] = {0.3f, 0.9f, 0.1f, 0.6f, 0.6f, 0.0f, 1.0f, 0.4f};
  // Warm start: the first u_applied counts as applied before, and z2 starts where the control law gives it.
  float y = 64.0f, z1 = y, u_prev = U[0], z2 = 0.05f * (65.0f - y) + 0.1f * u_prev;
  for (float u : U) {
    c.track(y, 65.0f, u, 1.0f, true);
    float e = z1 - y;
    z1 += 1.0f * (z2 + -0.1f * u_prev - 2.0f * 0.2f * e);
    z2 -= 1.0f * (0.2f * 0.2f * e);
    u_prev = u;
    y += 0.05f - 0.1f * u;
  }
  EXPECT_NEAR(c.z1(), z1, 1e-5);
  EXPECT_NEAR(c.z2(), z2, 1e-6);
  EXPECT_NEAR(c.output(), 0.4f, 0.0);
}

/// Start at the output that holds the plant: the output stays there, also with long steps (up to wo * h = 0.7), a dead
/// time and a first measurement that goes to track().
TEST(ADRCTest, StartAtTheRightOutputStaysThere) {
  for (float h : {1.0f, 5.0f, 8.75f}) {
    for (uint16_t dead_steps : {0, 3}) {
      for (int tracked : {0, 1}) {
        SCOPED_TRACE(::testing::Message() << "h " << h << " dead_steps " << dead_steps << " tracked " << tracked);
        TestADRC c(-0.1f, 0.02f, 0.08f, dead_steps, h);
        Plant p(65.0f, 0.05f, -0.1f, dead_steps, 0.5f);
        c.track(NAN, 65.0f, 0.5f, h, true);
        for (int k = 0; k < 200; k++) {
          float u = 0.5f;
          if (k < tracked) {
            c.track(p.y, 65.0f, u, h, true);
          } else {
            u = c.update(p.y, 65.0f, h, true);
          }
          ASSERT_NEAR(u, 0.5, 1e-3) << "step " << k;
          p.step(u, h);
        }
      }
    }
  }
}

/// The disturbance at the start: the applied output holds the plant, plus the part for the control error only where the
/// control law would leave that output without it.
TEST(ADRCTest, StartDisturbance) {
  struct Case {
    const char *name;
    float b0, y, r, u, z2;
  };
  static const Case CASES[] = {
      {"at the setpoint", -0.1f, 65.0f, 65.0f, 0.5f, 0.05f},
      {"off the setpoint", -0.1f, 64.0f, 65.0f, 0.5f, 0.07f},
      {"cold, lowers, at its limit", -0.1f, 20.0f, 65.0f, 0.0f, 0.0f},
      {"cold, raises, has to start", 0.1f, 20.0f, 65.0f, 0.0f, 0.9f},
      {"no setpoint", -0.1f, 64.0f, NAN, 0.5f, 0.05f},
      {"overflow", 0.1f, -3e38f, 3e38f, 0.5f, -0.05f},
  };
  for (const auto &t : CASES) {
    SCOPED_TRACE(t.name);
    TestADRC c(t.b0, 0.02f, 0.08f);
    c.track(t.y, t.r, t.u, 1e-6f, true);  // a step too short to move the estimate
    EXPECT_NEAR(c.z2(), t.z2, 1e-5);
  }
  // An applied output beyond the limits: the plant got all of it, and the law stays at its limit.
  TestADRC beyond(-0.1f, 0.02f, 0.08f);
  beyond.set_output_limits(0.0f, 0.6f);
  beyond.track(66.0f, 65.0f, 1.0f, 1e-6f, true);
  EXPECT_NEAR(beyond.z2(), 0.1, 1e-5);
  // Without track() no output is known to hold the plant: the estimate starts at 0.
  TestADRC untracked(-0.1f, 0.02f, 0.08f);
  EXPECT_NEAR(untracked.update(66.0f, 65.0f, 1e-6f, true), 0.2, 1e-5);
  EXPECT_NEAR(untracked.z2(), 0.0, 1e-5);
}

/// A first measurement that overflows the estimate is dropped; the next one starts it, at the applied output.
TEST(ADRCTest, StartAfterAnOverflowedFirstSample) {
  TestADRC c(-0.1f, 10.0f, 40.0f);  // steps of 0.05 s are split into sub-steps, the second one overflows
  c.track(NAN, 65.0f, 0.5f, 0.05f, true);
  EXPECT_NEAR(c.update(3e37f, 65.0f, 0.05f, true), 0.5, 1e-6);
  EXPECT_NEAR(c.z1(), 0.0, 0.0);  // dropped
  EXPECT_NEAR(c.update(65.0f, 65.0f, 0.05f, true), 0.5, 1e-3);
  EXPECT_NEAR(c.z1(), 65.0, 1e-3);
  EXPECT_NEAR(c.z2(), 0.05, 1e-3);
  // Off the setpoint as well: the time of the dropped sample does not count, as with a NaN before the first value.
  TestADRC dropped(0.1f, 10.0f, 40.0f), nan(0.1f, 10.0f, 40.0f);
  for (TestADRC *t : {&dropped, &nan})
    t->track(NAN, 65.0f, 0.5f, 0.05f, true);
  dropped.update(3e37f, 65.0f, 0.05f, true);
  nan.update(NAN, 65.0f, 0.05f, true);
  EXPECT_NEAR(dropped.update(60.0f, 65.0f, 0.05f, true), nan.update(60.0f, 65.0f, 0.05f, true), 1e-6);
  EXPECT_NEAR(dropped.z1(), nan.z1(), 1e-4);
  EXPECT_NEAR(dropped.z2(), nan.z2(), 1e-4);
}

TEST(ADRCTest, TrackIsBumpless) {
  // Output held at 0.8 (more than the 0.5 the steady state needs), so y falls away from r = 65.
  TestADRC c(-0.1f, 0.02f, 0.08f);
  Plant p(65.0f, 0.05f, -0.1f);
  for (int k = 0; k < 100; k++) {
    c.track(p.y, 65.0f, 0.8f, 1.0f, true);
    p.step(0.8f, 1.0f);
  }
  EXPECT_NEAR(c.z2(), 0.05, 2e-3);  // the observer followed the plant
  // Back to update(): the first output continues from 0.8, then moves smoothly.
  float u_first = c.update(p.y, 65.0f, 1.0f, true);
  float u_prev = u_first, max_step = std::fabs(u_first - 0.8f);
  p.step(u_first, 1.0f);
  for (int k = 0; k < 600; k++) {
    float u = c.update(p.y, 65.0f, 1.0f, true);
    max_step = std::fmax(max_step, std::fabs(u - u_prev));
    u_prev = u;
    p.step(u, 1.0f);
  }
  EXPECT_NEAR(u_first, 0.8, 1e-6);
  EXPECT_LT(max_step, 0.05f);
  EXPECT_NEAR(p.y, 65.0, 1e-2);
}

TEST(ADRCTest, TrackWithNanSensorThenAutoIsBumpless) {
  // The sensor reads NaN and the loop drives its failure output (1.0); when the sensor is back, the first output
  // continues from 1.0.
  TestADRC c(-0.1f, 0.02f, 0.08f);
  Plant p(65.0f, 0.05f, -0.1f);
  run(c, p, 65.0f, 600.0f);
  for (int k = 0; k < 30; k++) {
    c.track(NAN, 65.0f, 1.0f, 1.0f, true);
    p.step(1.0f, 1.0f);
  }
  EXPECT_NEAR(c.output(), 1.0, 0.0);
  float u_first = c.update(p.y, 65.0f, 1.0f, true);
  EXPECT_NEAR(u_first, 1.0, 1e-6);
  // The first update() covers the 30 s as well, but the offset fades over its own step only, and so in the next.
  float bump0 = 1.0f - c.law(65.0f), fade = 1.0f - c.get_wc() * 1.0f;
  EXPECT_NEAR(c.bump(), bump0 * fade, 1e-6);
  p.step(u_first, 1.0f);
  c.update(p.y, 65.0f, 1.0f, true);
  EXPECT_NEAR(c.bump(), bump0 * fade * fade, 1e-6);
  // Also 0.8, then 0.2 with the sensor NaN: update() starts from 0.2, not 0.8.
  TestADRC d(-0.1f, 0.02f, 0.08f);
  Plant q(65.0f, 0.05f, -0.1f);
  for (int k = 0; k < 50; k++) {
    d.track(q.y, 65.0f, 0.8f, 1.0f, true);
    q.step(0.8f, 1.0f);
  }
  d.track(NAN, 65.0f, 0.2f, 1.0f, true);
  q.step(0.2f, 1.0f);
  EXPECT_NEAR(d.update(q.y, 65.0f, 1.0f, true), 0.2, 1e-6);
  // A non-finite applied output is ignored: the last one stays.
  d.track(q.y, 65.0f, NAN, 1.0f, true);
  EXPECT_TRUE(std::isfinite(d.output()));
}

// Return after a sensor timeout: the loop tracks NaN with its failure output, and the first new value goes to
// update(), whose step covers the whole time without values. The observer needs that time; the offset to the control
// law did not exist then and must fade per update() over its own dt only, or the second output jumps.
struct ReturnCase {
  const char *name = "";
  float largest = 0.0f;         // largest step after the first output may not exceed this + 0.005
  float fault = 0.0f;           // seconds without values
  float failure = 0.0f;         // output meanwhile; NAN: hold the last one
  float dt = 1.0f;              // update interval
  float delay = 2.0f;           // dead time in seconds, plant and buffer (0: none)
  float u_max = 1.0f;           // max_output
  float loss = 0.06f;           // heat loss in K/s (output 0.3 holds the setpoint)
  float loss_in_fault = NAN;    // loss from the failure on
  float r_in_fault = NAN;       // setpoint from the failure on
  float r_at_return = NAN;      // setpoint from the first update() on
  float first_dt = NAN;         // dt of the first update() (an extra step)
  float second_dt = NAN;        // dt of the second update()
  bool value_in_fault = false;  // after NaN: the first valid value is tracked, the second goes to update()
  int faults = 1;               // failures in a row, 3 s of update() between them
  float manual_after = NAN;     // after 3 s of update(): track() with this output for 5 s, then update()
};

/// update() after track() for `steps` steps: the first output is the tracked one (clamped), the offset fades by
/// (1 - wc dt) per update() over its own dt, and each output is the clamped control law plus the offset so far.
/// Returns the largest step after the first output.
float check_auto(TestADRC &c, Plant &p, float r, const ReturnCase &k, int steps) {
  const float own = std::clamp(c.output(), 0.0f, k.u_max);
  float u_prev = own, largest = 0.0f;
  for (int i = 0; i < steps; i++) {
    float h = k.dt;
    if (i == 0 && std::isfinite(k.first_dt))
      h = k.first_dt;
    if (i == 1 && std::isfinite(k.second_dt))
      h = k.second_dt;
    float fade = std::max(0.0f, 1.0f - c.get_wc() * h);
    float before = c.bump();
    float u = c.update(p.y, r, h, true);
    float law = c.law(r);
    if (i == 0) {
      EXPECT_NEAR(u, own, 1e-6);
      EXPECT_NEAR(c.bump(), (own - law) * fade, 1e-6);
    } else {
      EXPECT_NEAR(c.bump(), before * fade, 1e-6);
      EXPECT_NEAR(u, std::clamp(law + before, 0.0f, k.u_max), 1e-6);
      largest = std::max(largest, std::fabs(u - u_prev));
    }
    p.step(u, h);
    u_prev = u;
  }
  return largest;
}

void check_return(const ReturnCase &k) {
  SCOPED_TRACE(k.name);
  const float b = 0.2f, wc = 1.0f / 15.0f, dt = k.dt;
  auto slots = static_cast<uint16_t>(std::lround(k.delay / dt));
  TestADRC c(b, wc, 4.0f * wc, slots, dt);
  c.set_output_limits(0.0f, k.u_max);
  float r = 50.0f;
  Plant p(r, -k.loss, b, slots, 0.3f);
  run(c, p, r, 600.0f, dt);
  float largest = 0.0f;
  for (int f = 0; f < k.faults; f++) {
    if (f == 0) {
      if (std::isfinite(k.loss_in_fault))
        p.d = -k.loss_in_fault;
      if (std::isfinite(k.r_in_fault))
        r = k.r_in_fault;
    }
    float fail = std::isnan(k.failure) ? c.output() : k.failure;
    const int n = static_cast<int>(std::lround(k.fault / dt));
    for (int i = 0; i < n; i++) {
      if (i == n - 1 && k.value_in_fault) {
        c.track(p.y, r, fail, dt, true);
        EXPECT_NEAR(c.pending_dt(), 0.0, 0.0);
      } else {
        c.track(NAN, r, fail, dt, true);
      }
      p.step(fail, dt);
    }
    if (std::isfinite(k.r_at_return))
      r = k.r_at_return;
    bool more = f + 1 < k.faults || std::isfinite(k.manual_after);
    largest = check_auto(c, p, r, k, static_cast<int>(std::lround((more ? 3.0f : 60.0f) / dt)));
  }
  if (std::isfinite(k.manual_after)) {
    for (int i = 0; static_cast<float>(i) * dt < 5.0f; i++) {
      c.track(p.y, r, k.manual_after, dt, true);
      p.step(k.manual_after, dt);
    }
    largest = check_auto(c, p, r, k, static_cast<int>(std::lround(60.0f / dt)));
  }
  EXPECT_LT(largest, k.largest + 0.005f);
}

TEST(ADRCTest, TimeoutReturnFadesTheOffsetPerStep) {
  std::vector<ReturnCase> cases;
  auto add = [&cases](const char *name, float fault, float largest) -> ReturnCase & {
    cases.emplace_back();
    cases.back().name = name;
    cases.back().fault = fault;
    cases.back().largest = largest;
    return cases.back();
  };
  add("one step", 1.0f, 0.0707f);  // h = 2 dt
  add("5 s", 5.0f, 0.0625f);
  add("10 s", 10.0f, 0.0692f);
  add("60 s, beyond max_dt", 60.0f, 0.0667f);  // the estimate restarts from y
  add("300 s", 300.0f, 0.0667f);
  add("failure output 100 %", 10.0f, 0.0667f).failure = 1.0f;
  add("hold", 10.0f, 0.0f).failure = NAN;
  add("hold, load changed", 10.0f, 0.1009f).failure = NAN;
  cases.back().loss_in_fault = 0.02f;
  add("control law at max_output", 10.0f, 0.0400f).u_max = 0.6f;
  cases.back().loss = 0.15f;
  add("failure output beyond max_output", 10.0f, 0.0400f).u_max = 0.6f;
  cases.back().failure = 1.0f;
  add("30 s, max_dt", 30.0f, 0.1093f);
  add("no delay", 10.0f, 0.0718f).delay = 0.0f;
  add("update interval 0.1 s", 5.0f, 0.0047f).dt = 0.1f;
  add("three failures", 3.0f, 0.0522f).faults = 3;
  add("then manual", 3.0f, 0.0066f).manual_after = 0.3f;
  add("setpoint raised meanwhile", 10.0f, 0.0667f).r_in_fault = 55.0f;
  add("setpoint lowered with the return", 10.0f, 0.0200f).r_at_return = 45.0f;
  cases.back().failure = NAN;
  add("extra step returns", 10.0f, 0.0657f).first_dt = 0.001f;
  add("extra step after the return", 10.0f, 0.0574f).second_dt = 0.001f;
  for (const auto &k : cases)
    check_return(k);
}

// After NaN the first valid value is tracked and takes the skipped time; the first update() has h = dt.
TEST(ADRCTest, NanReturnFadesTheOffsetPerStep) {
  const float faults[] = {2.0f, 10.0f, 300.0f}, largest[] = {0.0720f, 0.0607f, 0.0667f};
  for (int i = 0; i < 3; i++) {
    ReturnCase k;
    k.name = "NaN";
    k.fault = faults[i];
    k.largest = largest[i];
    k.value_in_fault = true;
    check_return(k);
  }
}

// An invalid sample while the offset fades holds the output and the offset; the next valid one fades it over its own
// dt only.
TEST(ADRCTest, NanWhileOffsetFadesKeepsTheOffset) {
  TestADRC c(-0.1f, 0.02f, 0.08f);
  Plant p(65.0f, 0.05f, -0.1f);
  for (int k = 0; k < 100; k++) {
    c.track(p.y, 65.0f, 0.9f, 1.0f, true);
    p.step(0.9f, 1.0f);
  }
  float u = 0.0f;
  for (int k = 0; k < 3; k++) {
    u = c.update(p.y, 65.0f, 1.0f, true);
    p.step(u, 1.0f);
  }
  float bump = c.bump();
  EXPECT_GT(std::fabs(bump), 0.1f);
  for (int k = 0; k < 30; k++) {
    EXPECT_NEAR(c.update(NAN, 65.0f, 1.0f, true), u, 0.0);
    p.step(u, 1.0f);
  }
  EXPECT_NEAR(c.bump(), bump, 0.0);
  float next = c.update(p.y, 65.0f, 1.0f, true);
  EXPECT_NEAR(c.bump(), bump * (1.0f - 0.02f), 1e-6);
  EXPECT_NEAR(next, c.law(65.0f) + bump, 1e-6);
}

// A step that itself comes late (the main loop was held) covers real time with the offset: it fades over it, at
// wc dt >= 1 all of it.
TEST(ADRCTest, LateStepFadesTheOffsetOverItsTime) {
  TestADRC c(0.2f, 1.0f / 15.0f, 4.0f / 15.0f);
  Plant p(50.0f, -0.06f, 0.2f);
  run(c, p, 50.0f, 600.0f);
  for (int k = 0; k < 10; k++) {
    c.track(NAN, 50.0f, 0.0f, 1.0f, true);
    p.step(0.0f, 1.0f);
  }
  float u = c.update(p.y, 50.0f, 1.0f, true);
  p.step(u, 1.0f);
  EXPECT_GT(std::fabs(c.bump()), 0.1f);
  for (float late : {5.0f, 20.0f}) {
    float before = c.bump();
    p.step(u, late);
    u = c.update(p.y, 50.0f, late, true);
    EXPECT_NEAR(c.bump(), before * std::max(0.0f, 1.0f - c.get_wc() * late), 1e-6);
  }
  EXPECT_NEAR(c.bump(), 0.0, 0.0);
}

TEST(ADRCTest, TrackAcceptsOutputBeyondLimits) {
  // The failure output is 100 % although the controller is limited to 0.6.
  TestADRC c(-0.1f, 0.05f, 0.2f);
  c.set_output_limits(0.0f, 0.6f);
  Plant p(65.0f, 0.05f, -0.1f);
  for (int k = 0; k < 300; k++) {
    c.track(p.y, 65.0f, 1.0f, 1.0f, true);
    p.step(1.0f, 1.0f);
  }
  EXPECT_NEAR(c.z2(), 0.05f, 1e-3);  // the disturbance, estimated with the output the plant really got
  // y is now far below r, the control law wants u_min. The output starts at the limit and leaves it at once.
  float u1 = c.update(p.y, 65.0f, 1.0f, true);
  float u2 = c.update(p.y, 65.0f, 1.0f, true);
  EXPECT_NEAR(u1, 0.6f, 1e-6);
  EXPECT_LT(u2, u1);
  // update() never returns a value outside the limits, also when the sample is not used right after track().
  c.track(p.y, 65.0f, 1.0f, 1.0f, true);
  EXPECT_NEAR(c.update(NAN, 65.0f, 1.0f, true), 0.6f, 0.0);
  EXPECT_NEAR(c.update(p.y, 65.0f, 0.0f, true), 0.6f, 0.0);
  // An absurd setpoint right after track() must not leave a non-finite offset behind.
  c.track(p.y, 65.0f, 0.3f, 1.0f, true);
  c.update(p.y, 3e38f, 1.0f, true);
  for (int k = 0; k < 600; k++)
    p.step(c.update(p.y, 65.0f, 1.0f, true), 1.0f);
  EXPECT_NEAR(p.y, 65.0, 1e-2);
}

TEST(ADRCTest, NanAfterTrackUsesClampedOutput) {
  // track() with 1.0 beyond u_max = 0.6, then the sensor fails: the plant gets the clamped 0.6 from then on, so
  // observer and dead time buffer must see 0.6, just as if track(NaN, 0.6) had been called.
  TestADRC a(-0.1f, 0.05f, 0.2f, 3), b(-0.1f, 0.05f, 0.2f, 3);
  a.set_output_limits(0.0f, 0.6f);
  b.set_output_limits(0.0f, 0.6f);
  a.track(65.0f, 65.0f, 1.0f, 1.0f, true);
  b.track(65.0f, 65.0f, 1.0f, 1.0f, true);
  for (int k = 0; k < 10; k++) {
    EXPECT_NEAR(a.update(NAN, 65.0f, 1.0f, true), 0.6f, 0.0);
    b.track(NAN, 65.0f, 0.6f, 1.0f, true);
  }
  a.update(64.0f, 65.0f, 1.0f, true);
  b.update(64.0f, 65.0f, 1.0f, true);
  EXPECT_NEAR(a.z1(), b.z1(), 0.0);
  EXPECT_NEAR(a.z2(), b.z2(), 0.0);
  EXPECT_NEAR(a.output(), b.output(), 0.0);
}

}  // namespace
}  // namespace esphome::adrc_loop::testing
