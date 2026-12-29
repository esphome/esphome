// Unit tests for the PID core.

#include <gtest/gtest.h>

#include "esphome/components/pid_loop/pid.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace esphome::pid_loop::testing {
namespace {

// ---------------------------------------------------------------------------------------------------------------
// Helpers

/// PID with access to protected state for white-box checks.
class TestPID : public PID {
 public:
  TestPID(float kp, float ki, float kd = 0.0f, float tf = 0.0f, float u_min = 0.0f, float u_max = 1.0f) {
    this->set_gains(kp, ki, kd, tf);
    this->set_output_limits(u_min, u_max);
  }
  float output() const { return this->u_; }
  float tf() const { return this->tf_; }
  float tt() const { return this->tt_; }
  void set_tt(float tt) { this->tt_ = tt; }
  float i() const { return this->i_; }
  float d() const { return this->d_; }
  float max_dt() const { return this->max_dt_; }
  float pending_dt() const { return this->pending_dt_; }
  bool tracking() const { return this->tracking_; }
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

/// Deterministic noise, uniform in [-a, a] (std a / sqrt(3)).
struct Noise {
  uint32_t state = 12345;
  float next(float a) {
    state = state * 1664525u + 1013904223u;
    return a * (2.0f * static_cast<float>(state >> 8) / 16777216.0f - 1.0f);
  }
};

/// Runs controller and plant for `seconds` with sample time h and setpoint r.
void run(PID &c, Plant &p, float r, float seconds, float h = 1.0f) {
  for (float t = 0.0f; t < seconds;) {  // simulated time, summed in float like the sample times the hub measures
    p.step(c.update(p.y, r, h, true), h);
    t += h;
  }
}

/// Stove-like tuning (SIMC): integrating plant b = -0.1 K/s per unit, dead time 25 s.
constexpr float STOVE_KP = -0.156f;
constexpr float STOVE_KI = STOVE_KP / 200.0f;  // Ti = 200 s

// ---------------------------------------------------------------------------------------------------------------
// Golden values: the same algorithm in double precision (rounded to 1e-6), run on the plant in check_golden() from
// y = 60 with r = 65. Each row is the state after step k.

struct GoldenRow {
  int k;
  double y, u, i;
};

// PID_GOLDEN_PI: kp=-0.5, ki=-0.005, plant dy/dt = 0.05 - 0.1 * u (forward Euler)
const GoldenRow PID_GOLDEN_PI[] = {
    {0, 60.05, 0.0, 0.032258},
    {40, 62.05, 0.0, 0.905698},
    {80, 63.913719, 0.179003, 0.732602},
    {120, 64.624304, 0.408704, 0.599192},
    {160, 64.841214, 0.468898, 0.549037},
    {200, 64.921941, 0.487035, 0.526315},
    {240, 64.958227, 0.493682, 0.514672},
    {280, 64.976737, 0.496634, 0.508315},
    {320, 64.986823, 0.498129, 0.504744},
    {360, 64.992483, 0.498941, 0.502714},
};

// PID_GOLDEN_PID: kd=-2 (tf = Td / 10 = 0.4 s)
const GoldenRow PID_GOLDEN_PID[] = {
    {0, 60.05, 0.0, 0.032258},
    {40, 62.05, 0.0, 0.847147},
    {80, 63.913933, 0.165554, 0.650145},
    {120, 64.702351, 0.394056, 0.524543},
    {160, 64.94278, 0.469842, 0.493335},
    {200, 65.005695, 0.493432, 0.489539},
    {240, 65.015748, 0.499901, 0.49207},
    {280, 65.012753, 0.501147, 0.495005},
    {320, 65.008235, 0.501025, 0.497106},
    {360, 65.004832, 0.500685, 0.498398},
};

// PID_GOLDEN_UNEVEN: kd=-2, dt cycling 1, 0.5, 2, 1.5 s
const GoldenRow PID_GOLDEN_UNEVEN[] = {
    {0, 60.05, 0.0, 0.032258},
    {40, 62.55, 0.0, 0.836669},
    {80, 64.421603, 0.325542, 0.56551},
    {120, 64.912391, 0.462215, 0.495448},
    {160, 65.008406, 0.494423, 0.488711},
    {200, 65.016753, 0.500654, 0.492497},
    {240, 65.010932, 0.501151, 0.496027},
    {280, 65.005751, 0.500742, 0.498084},
    {320, 65.002766, 0.500389, 0.499119},
    {360, 65.001269, 0.500186, 0.499606},
};

template<size_t N> void check_golden(const GoldenRow (&rows)[N], float kd, bool uneven) {
  static const float UNEVEN_DT[] = {1.0f, 0.5f, 2.0f, 1.5f};
  TestPID c(-0.5f, -0.005f, kd);
  float y = 60.0f;
  size_t row = 0;
  for (int k = 0; k <= rows[N - 1].k; k++) {
    float h = uneven ? UNEVEN_DT[k % 4] : 1.0f;
    float u = c.update(y, 65.0f, h, true);
    y += h * (0.05f - 0.1f * u);
    if (row < N && rows[row].k == k) {
      EXPECT_NEAR(y, rows[row].y, 1e-4);
      EXPECT_NEAR(u, rows[row].u, 1e-4);
      EXPECT_NEAR(c.i(), rows[row].i, 1e-4);
      row++;
    }
  }
  EXPECT_TRUE(row == N);
}

TEST(PIDTest, GoldenValues) { check_golden(PID_GOLDEN_PI, 0.0f, false); }
TEST(PIDTest, GoldenValuesWithDerivative) { check_golden(PID_GOLDEN_PID, -2.0f, false); }
TEST(PIDTest, GoldenValuesWithUnevenDt) { check_golden(PID_GOLDEN_UNEVEN, -2.0f, true); }

// ---------------------------------------------------------------------------------------------------------------
// Control behaviour

TEST(PIDTest, StepWithDeadTimeSettles) {
  // Stove-like loop: integrating plant with 25 s dead time, SIMC tuning; start in equilibrium 5 K below the setpoint.
  TestPID c(STOVE_KP, STOVE_KI);
  Plant p(60.0f, 0.05f, -0.1f, 25, 0.5f);
  c.track(p.y, 60.0f, 0.5f, 1.0f, true);
  float overshoot = 0.0f, settle = 0.0f;
  for (int t = 1; t <= 3000; t++) {
    p.step(c.update(p.y, 65.0f, 1.0f, true), 1.0f);
    overshoot = std::fmax(overshoot, p.y - 65.0f);
    if (std::fabs(p.y - 65.0f) > 0.1f)
      settle = static_cast<float>(t);
  }
  EXPECT_TRUE(overshoot < 1.0f);
  EXPECT_TRUE(settle < 1500.0f);
  EXPECT_NEAR(p.y, 65.0f, 0.01f);
  EXPECT_NEAR(c.output(), 0.5f, 0.01f);
}

TEST(PIDTest, DisturbanceStepIsRejected) {
  TestPID c(STOVE_KP, STOVE_KI);
  Plant p(65.0f, 0.05f, -0.1f, 25, 0.5f);
  c.track(p.y, 65.0f, 0.5f, 1.0f, true);
  run(c, p, 65.0f, 200.0f);
  p.d += 0.02f;  // more heat: needs u = 0.7
  float peak = 0.0f;
  for (int t = 0; t < 3000; t++) {
    p.step(c.update(p.y, 65.0f, 1.0f, true), 1.0f);
    peak = std::fmax(peak, p.y - 65.0f);
  }
  EXPECT_TRUE(peak < 3.0f);
  EXPECT_NEAR(p.y, 65.0f, 0.01f);
  EXPECT_NEAR(c.output(), 0.7f, 0.01f);
  EXPECT_NEAR(c.i(), 0.7f, 0.01f);  // the integral carries the new operating point
}

void check_plant_gain(float factor) {
  // Tuned for b = -0.1, plant has b * factor: still settles without growing oscillation.
  TestPID c(STOVE_KP, STOVE_KI);
  Plant p(60.0f, 0.05f * factor, -0.1f * factor, 25, 0.5f);  // operating point u = 0.5
  c.track(p.y, 60.0f, 0.5f, 1.0f, true);
  run(c, p, 65.0f, 3000.0f);
  float max_dev = 0.0f;
  for (int t = 0; t < 1000; t++) {
    p.step(c.update(p.y, 65.0f, 1.0f, true), 1.0f);
    max_dev = std::fmax(max_dev, std::fabs(p.y - 65.0f));
  }
  EXPECT_TRUE(max_dev < 0.05f);
}

TEST(PIDTest, PlantGainTimesTwoStaysStable) { check_plant_gain(2.0f); }
TEST(PIDTest, PlantGainTimesHalfStaysStable) { check_plant_gain(0.5f); }

struct StepPair {
  float overshoot;
  float settle;
};

/// Fire scenario: so much heat that the pump saturates for 900 s, with D and sensor noise. Returns the peak above r
/// and the share of samples at u_max while y > r + 2 K.
struct FireResult {
  float peak;
  float at_max;
};

FireResult fire(float tracking_time) {
  TestPID c(STOVE_KP, STOVE_KI, STOVE_KP * 10.0f);  // Td = 10 s, tf = 1 s
  if (tracking_time > 0.0f)
    c.set_tt(tracking_time);
  Plant p(65.0f, 0.05f, -0.1f, 25, 0.5f);
  Noise n;
  c.track(p.y, 65.0f, 0.5f, 1.0f, true);
  run(c, p, 65.0f, 300.0f);
  FireResult res{0.0f, 0.0f};
  int hot = 0, hot_at_max = 0;
  for (int t = 0; t < 2400; t++) {
    p.d = (t < 900) ? 0.15f : 0.05f;  // needs u = 1.5 while burning
    float u = c.update(p.y + n.next(0.17f), 65.0f, 1.0f, true);
    p.step(u, 1.0f);
    res.peak = std::fmax(res.peak, p.y - 65.0f);
    if (t < 900 && p.y > 67.0f) {
      hot++;
      if (u == 1.0f)
        hot_at_max++;
    }
  }
  res.at_max = hot > 0 ? static_cast<float>(hot_at_max) / static_cast<float>(hot) : 0.0f;
  EXPECT_NEAR(p.y, 65.0f, 0.5f);
  return res;
}

TEST(PIDTest, NoiseAtLimitDoesNotRatchet) {
  // Back-calculation with the default tracking time keeps the pump at full speed while the stove overheats; holding I
  // exactly at the limit (tracking time ~ 0) lets noise in D pull I down, so the pump slows down too early.
  FireResult def = fire(0.0f);
  FireResult clamp = fire(1e-3f);
  EXPECT_TRUE(def.at_max > 0.97f);
  EXPECT_TRUE(def.peak < clamp.peak - 1.0f);
}

/// 1000 s at the lower limit (setpoint out of reach: the stove cools down with the pump off), then the fire needs
/// u = 0.5 again. Returns the overshoot above r and the time until y stays within 0.5 K.
StepPair saturate_and_recover(float tracking_time) {
  TestPID c(STOVE_KP, STOVE_KI);
  if (tracking_time > 0.0f)
    c.set_tt(tracking_time);
  Plant p(65.0f, 0.05f, -0.1f, 25, 0.5f);
  c.track(p.y, 65.0f, 0.5f, 1.0f, true);
  run(c, p, 65.0f, 200.0f);
  p.d = -0.05f;
  run(c, p, 65.0f, 1000.0f);
  EXPECT_NEAR(c.output(), 0.0f, 1e-6);
  EXPECT_TRUE(c.i() >= -2.0f && c.i() <= 3.0f);  // band: output range +- 2 * span
  p.d = 0.05f;
  StepPair res{0.0f, 0.0f};
  for (int t = 1; t <= 3000; t++) {
    p.step(c.update(p.y, 65.0f, 1.0f, true), 1.0f);
    res.overshoot = std::fmax(res.overshoot, p.y - 65.0f);
    if (std::fabs(p.y - 65.0f) > 0.5f)
      res.settle = static_cast<float>(t);
  }
  EXPECT_NEAR(p.y, 65.0f, 0.05f);
  return res;
}

TEST(PIDTest, SaturationWithoutWindup) {
  StepPair def = saturate_and_recover(0.0f);
  StepPair none = saturate_and_recover(1e6f);  // back-calculation practically off, only the band on I
  EXPECT_TRUE(def.overshoot < 0.5f);
  EXPECT_TRUE(def.settle < 1300.0f);  // y has to climb 50 K at 0.05 K/s: about 1000 s at least
  EXPECT_TRUE(none.overshoot > 5.0f);
}

TEST(PIDTest, DerivativeOnMeasurementOnly) {
  TestPID c(-0.5f, -0.005f, -2.0f);
  c.update(60.0f, 60.0f, 1.0f, true);
  c.update(60.0f, 60.0f, 1.0f, true);
  EXPECT_NEAR(c.d(), 0.0f, 1e-9);
  c.update(60.0f, 70.0f, 1.0f, true);  // setpoint step: P jumps, D does not
  EXPECT_NEAR(c.d(), 0.0f, 1e-9);
  c.update(61.0f, 70.0f, 1.0f, true);  // y rises by 1: D = -kd * dy / (tf + h) = 2 / 1.4
  EXPECT_NEAR(c.d(), 2.0f / 1.4f, 1e-5);
}

TEST(PIDTest, DerivativeFilterLimitsShortSteps) {
  // A repeated sensor value 1 ms later with a small change must not produce a spike of kd * dy / 1 ms.
  TestPID c(-0.5f, -0.005f, -2.0f);  // tf = 0.4 s
  EXPECT_NEAR(c.tf(), 0.4f, 1e-6);
  c.update(60.0f, 60.0f, 1.0f, true);
  c.update(60.1f, 60.0f, 0.001f, true);
  EXPECT_NEAR(c.d(), 2.0f * 0.1f / 0.401f, 1e-4);  // bounded by kd * dy / tf
  // Very long step: the derivative fades instead of growing.
  TestPID c2(-0.5f, -0.005f, -2.0f);
  c2.update(60.0f, 60.0f, 1.0f, true);
  c2.update(70.0f, 60.0f, 600.0f, true);
  EXPECT_TRUE(std::fabs(c2.d()) < 0.04f);
}

TEST(PIDTest, DerivativeOnlyOnFreshSamples) {
  // Loop every 1 s, sensor every 10 s (ramp 0.1 K per sample). With fresh = false for repeated samples the derivative
  // equals that of a loop running at the sensor rate; marking every step fresh gives a spike at each new sample.
  TestPID slow(-0.5f, -0.005f, -20.0f, 0.0f, -2.0f, 2.0f);
  TestPID fast(-0.5f, -0.005f, -20.0f, 0.0f, -2.0f, 2.0f);
  TestPID naive(-0.5f, -0.005f, -20.0f, 0.0f, -2.0f, 2.0f);
  float peak_fast = 0.0f, peak_naive = 0.0f;
  auto step = [&](float y, bool fresh) {
    fast.update(y, 60.0f, 1.0f, fresh);
    naive.update(y, 60.0f, 1.0f, true);
    peak_fast = std::fmax(peak_fast, std::fabs(fast.d()));
    peak_naive = std::fmax(peak_naive, std::fabs(naive.d()));
  };
  for (int k = 0; k <= 20; k++) {
    float y = 60.0f + 0.1f * static_cast<float>(k);
    slow.update(y, 60.0f, 10.0f, true);
    step(y, true);  // the new sample
    EXPECT_NEAR(fast.d(), slow.d(), 1e-5);
    for (int s = 1; s < 10; s++)
      step(y, false);
  }
  EXPECT_TRUE(peak_fast < 0.25f);   // kd * dy / dt = 20 * 0.1 / 10 = 0.2 in steady ramp
  EXPECT_TRUE(peak_naive > 0.35f);  // spike: the whole step of 0.1 K seen within 1 s (tf = 4 s)
}

TEST(PIDTest, DerivativeWithSensorSlowerThanMaxDt) {
  // Ti = 100 s (max_dt = 50 s), Td = 40 s, loop every 1 s, sensor every 60 s: the integral's gap limit does not apply
  // to the derivative, which equals that of a loop running at the sensor rate.
  TestPID fast(-0.5f, -0.005f, -20.0f, 0.0f, -2.0f, 2.0f);
  TestPID slow(-0.5f, -0.005f, -20.0f, 0.0f, -2.0f, 2.0f);
  for (int k = 0; k < 10; k++) {
    float y = 60.0f + 0.1f * static_cast<float>(k);
    slow.update(y, 60.0f, 60.0f, true);
    for (int s = 0; s < 60; s++)
      fast.update(y, 60.0f, 1.0f, s == 0);
    EXPECT_NEAR(fast.d(), slow.d(), 1e-6);
  }
  EXPECT_NEAR(fast.d(), 20.0f * 0.1f / 60.0f, 2e-3);  // -kd * dy / dt, with the sign of the gains
}

TEST(PIDTest, DerivativeWithSlowSensorWithoutKp) {
  // I + D without kp: the gap limit is two update intervals (2 s), the sensor publishes every 5 s on a ramp of
  // 0.02 per second. The derivative still sees the ramp.
  TestPID c(0.0f, 0.01f, 2.0f, 2.0f, -1.0f, 1.0f);
  ASSERT_TRUE(c.set_gains(0.0f, 0.01f, 2.0f, 2.0f, 2.0f));
  for (int k = 0; k < 20; k++) {
    float y = 20.0f + 0.1f * static_cast<float>(k);
    for (int s = 0; s < 5; s++)
      c.update(y, 25.0f, 1.0f, s == 0);
  }
  EXPECT_NEAR(c.d(), -2.0f * 0.1f / 5.0f, 1e-3);
}

/// Output of a PD controller (I is the fixed offset 0 with these limits) while an on-change sensor goes quiet.
struct QuietRun {
  float before;     // output at the last fresh sample
  float max_jump;   // largest change of the output from one quiet step to the next
  float late_jump;  // the same from the third quiet step on
  float after;      // output after an hour without a new value
};

QuietRun run_quiet(TestPID &c) {
  // The value rises 0.1 per second for 20 s, then stays at 52 (no new value, as a sensor with a delta filter does).
  QuietRun out{};
  for (int k = 0; k <= 20; k++)
    out.before = c.update(50.0f + 0.1f * static_cast<float>(k), 55.0f, 1.0f, true);
  float u_prev = out.before;
  for (int s = 1; s <= 3600; s++) {
    float u = c.update(52.0f, 55.0f, 1.0f, false);
    float jump = std::fabs(u - u_prev);
    out.max_jump = std::fmax(out.max_jump, jump);
    if (s >= 3)
      out.late_jump = std::fmax(out.late_jump, jump);
    u_prev = u;
  }
  out.after = u_prev;
  return out;
}

TEST(PIDTest, RepeatedSampleFadesTheDerivative) {
  // PD: kp 0.1, kd 2 (tf 2 s). The ramp gives D = -0.2; held forever, the output would stay 0.2 below P = 0.3.
  TestPID pd(0.1f, 0.0f, 2.0f, 0.0f, -1.0f, 1.0f);
  QuietRun r = run_quiet(pd);
  EXPECT_NEAR(r.before, 0.3f - 0.2f, 0.02f);
  EXPECT_NEAR(r.after, 0.3f, 1e-3);  // D fades like 1 / time, no lasting offset
  EXPECT_TRUE(r.max_jump < 0.11f);   // at most half of D in the first quiet step, then smooth
  EXPECT_TRUE(r.late_jump < 0.04f);
  // PID, Ti = 200 s (max_dt = 100 s): no jump when the old gap limit would have been reached.
  TestPID pid(0.1f, 0.1f / 200.0f, 2.0f, 0.0f, -1.0f, 1.0f);
  r = run_quiet(pid);
  EXPECT_TRUE(r.max_jump < 0.11f);
  EXPECT_TRUE(r.late_jump < 0.04f);
}

TEST(PIDTest, FreshSampleAfterQuietStartsFromTheFadedDerivative) {
  // kd 10, tf 10 s, sensor every 1 s on a ramp, then quiet for 20 s, then one more value in the same direction. The
  // filter must continue from the faded derivative: the new value may add at most its own slope kd * dy / hd.
  TestPID c(0.0f, 0.0f, 10.0f, 10.0f, -100.0f, 100.0f);  // output = D
  for (int k = 0; k <= 10; k++)
    c.update(50.0f + 0.1f * static_cast<float>(k), 50.0f, 1.0f, true);
  float before = 0.0f;
  for (int s = 0; s < 20; s++)
    before = c.update(51.0f, 50.0f, 1.0f, false);
  float after = c.update(51.1f, 50.0f, 1.0f, true);
  EXPECT_TRUE(std::fabs(after) <= std::fabs(before) + 10.0f * 0.1f / 21.0f + 1e-6f);
}

TEST(PIDTest, TrackWithRepeatedSamplesKeepsDerivativeTiming) {
  // Manual mode with a loop faster than the sensor: track() handles fresh like update(), so after switching back the
  // derivative matches a loop at the sensor rate and the output continues from the applied value.
  TestPID fast(-0.5f, -0.005f, -20.0f, 0.0f, -2.0f, 2.0f);
  TestPID slow(-0.5f, -0.005f, -20.0f, 0.0f, -2.0f, 2.0f);
  for (int k = 0; k <= 5; k++) {
    float y = 60.0f + 0.1f * static_cast<float>(k);
    slow.track(y, 60.0f, 0.4f, 10.0f, true);
    for (int s = 0; s < 10; s++)
      fast.track(y, 60.0f, 0.4f, 1.0f, s == 0);
  }
  EXPECT_NEAR(fast.d(), slow.d(), 1e-5);
  float u = fast.update(60.5f, 60.0f, 1.0f, false);
  EXPECT_NEAR(u, 0.4f, 1e-5);
}

TEST(PIDTest, PureIntegralController) {
  // Pure I on a self-regulating heater: dy/dt = (20 + 50 * u - y) / 100 s (an integrating plant would oscillate).
  TestPID c(0.0f, 0.0001f);
  EXPECT_NEAR(c.tt(), 0.0f, 0.0);
  EXPECT_TRUE(std::isinf(c.max_dt()));
  float y = 20.0f;
  for (int t = 0; t < 5000; t++)
    y += (20.0f + 50.0f * c.update(y, 45.0f, 1.0f, true) - y) / 100.0f;
  EXPECT_NEAR(y, 45.0f, 0.05f);
  EXPECT_NEAR(c.output(), 0.5f, 0.01f);
}

TEST(PIDTest, ProportionalOnlyHasNoBackCalculation) {
  // ki = 0: I is a fixed offset (u_min after start) and is not pulled by saturation.
  TestPID c(-0.08f, 0.0f, 0.0f, 0.0f, 0.2f, 1.0f);
  EXPECT_TRUE(std::isinf(c.max_dt()));
  for (int t = 0; t < 100; t++)
    c.update(90.0f, 60.0f, 1.0f, true);  // saturated at u_max
  EXPECT_NEAR(c.output(), 1.0f, 0.0);
  EXPECT_NEAR(c.i(), 0.2f, 0.0);
  EXPECT_NEAR(c.update(62.0f, 60.0f, 1.0f, true), 0.2f + 0.16f, 1e-6);
}

TEST(PIDTest, ProportionalOnlySignedLimitsHasNoBias) {
  // Signed limits (-1..1): the fixed offset of a P controller is the value nearest to 0, so the output is kp * e and
  // zero error gives no action on either side (u_min = -1 would give full lowering).
  TestPID c(0.1f, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f);
  EXPECT_NEAR(c.output(), 0.0f, 0.0);
  EXPECT_NEAR(c.update(20.0f, 20.0f, 1.0f, true), 0.0f, 0.0);
  EXPECT_NEAR(c.update(21.0f, 20.0f, 1.0f, true), -0.1f, 1e-6);
  EXPECT_NEAR(c.update(18.0f, 20.0f, 1.0f, true), 0.2f, 1e-6);
}

// ---------------------------------------------------------------------------------------------------------------
// Invalid input and gaps

TEST(PIDTest, NanMeasurementHoldsOutputAndKeepsTime) {
  TestPID a(-0.5f, -0.005f), b(-0.5f, -0.005f);
  a.update(64.0f, 65.0f, 1.0f, true);
  b.update(64.0f, 65.0f, 1.0f, true);
  float held = a.output();
  for (int k = 0; k < 3; k++) {
    EXPECT_NEAR(a.update(NAN, 65.0f, 1.0f, true), held, 0.0);
  }
  EXPECT_NEAR(a.update(64.5f, NAN, 1.0f, true), held, 0.0);  // NaN setpoint as well
  EXPECT_NEAR(a.pending_dt(), 4.0f, 1e-6);
  // The next valid sample covers the skipped time: same as one step of 5 s.
  float ua = a.update(64.5f, 65.0f, 1.0f, true);
  float ub = b.update(64.5f, 65.0f, 5.0f, true);
  EXPECT_NEAR(ua, ub, 1e-6);
  EXPECT_NEAR(a.i(), b.i(), 1e-6);
}

TEST(PIDTest, GapIntegratesAtMostMaxDt) {
  TestPID c(STOVE_KP, STOVE_KI, STOVE_KP * 10.0f);
  EXPECT_NEAR(c.max_dt(), 100.0f, 1e-3);  // 0.5 * Ti
  c.update(60.0f, 65.0f, 1.0f, true);
  c.update(60.5f, 65.0f, 1.0f, true);
  float i = c.i();
  float d = c.d();
  EXPECT_TRUE(d != 0.0f);
  for (int k = 0; k < 600; k++)
    c.update(NAN, 65.0f, 1.0f, true);  // 10 min sensor failure
  c.update(67.0f, 65.0f, 1.0f, true);  // above the setpoint: the output is not saturated
  // The derivative is the filtered mean slope over the whole gap: small, no restart needed.
  float hd = 601.0f;
  float d_gap = (c.tf() * d - STOVE_KP * 10.0f * (67.0f - 60.5f)) / (c.tf() + hd);
  EXPECT_NEAR(c.d(), d_gap, 1e-6);
  float v = STOVE_KP * (65.0f - 67.0f) + d_gap + i;
  ASSERT_GT(v, 0.0f);  // no back-calculation
  ASSERT_LT(v, 1.0f);
  EXPECT_NEAR(c.output(), v, 1e-6);
  EXPECT_NEAR(c.i(), i + STOVE_KI * (65.0f - 67.0f) * 100.0f, 1e-6);  // the 601 s step integrated as 100 s
}

/// A step later than max_dt (0.5 * Ti) still integrates, as max_dt.
struct LateStepCase {
  const char *name;
  float ki;    // with kp = 1: Ti = 1 / ki
  float step;  // seconds
  float integrated;
};

class PIDLateStepTest : public ::testing::TestWithParam<LateStepCase> {};

INSTANTIATE_TEST_SUITE_P(PIDTest, PIDLateStepTest,
                         ::testing::Values(LateStepCase{"InTime", 0.01f, 30.0f, 30.0f},             // Ti 100 s: in full
                                           LateStepCase{"Late", 0.01f, 120.0f, 50.0f},              // Ti 100 s
                                           LateStepCase{"BusyLoopShortTi", 10.0f, 0.2f, 0.05f},     // Ti 100 ms
                                           LateStepCase{"OnePassShortTi", 20.0f, 0.016f, 0.016f}),  // Ti 50 ms
                         [](const ::testing::TestParamInfo<LateStepCase> &info) { return info.param.name; });

TEST_P(PIDLateStepTest, IntegratesAtMostMaxDt) {
  const LateStepCase &p = this->GetParam();
  TestPID c(1.0f, p.ki, 0.0f, 0.0f, -10.0f, 10.0f);  // wide limits: never saturated, no back-calculation
  EXPECT_NEAR(c.update(19.5f, 20.0f, p.step, true), 0.5f, 1e-6);
  EXPECT_NEAR(c.i(), p.ki * 0.5f * p.integrated, 1e-6);
}

TEST(PIDTest, IgnoresNonPositiveDt) {
  TestPID c(-0.5f, -0.005f);
  float u = c.update(64.0f, 65.0f, 1.0f, true);
  float i = c.i();
  EXPECT_NEAR(c.update(10.0f, 65.0f, 0.0f, true), u, 0.0);
  EXPECT_NEAR(c.update(10.0f, 65.0f, -1.0f, true), u, 0.0);
  EXPECT_NEAR(c.update(10.0f, 65.0f, NAN, true), u, 0.0);
  EXPECT_NEAR(c.i(), i, 0.0);
  EXPECT_NEAR(c.pending_dt(), 0.0f, 0.0);
  // track() takes the applied output anyway: the plant gets it.
  for (float dt : {0.0f, -1.0f, NAN, INFINITY}) {
    c.track(10.0f, 65.0f, 0.5f, dt, true);
    EXPECT_NEAR(c.output(), 0.5f, 0.0);
  }
}

TEST(PIDTest, OutlierDoesNotPullIntegralFar) {
  // Settled at u = 0.5, then one absurd but finite reading (broken driver). I stays in its band and the output is back
  // near the operating point within a few minutes.
  TestPID c(STOVE_KP, STOVE_KI);
  Plant p(65.0f, 0.05f, -0.1f, 25, 0.5f);
  c.track(p.y, 65.0f, 0.5f, 1.0f, true);
  run(c, p, 65.0f, 2000.0f);
  for (float outlier : {85.0f, 850.0f, 3e37f}) {
    p.step(c.update(outlier, 65.0f, 1.0f, true), 1.0f);
    EXPECT_TRUE(c.i() >= -2.0f && c.i() <= 3.0f);
    run(c, p, 65.0f, 600.0f);
    EXPECT_NEAR(c.output(), 0.5f, 0.05f);
    EXPECT_NEAR(p.y, 65.0f, 0.5f);
  }
  // P overflows: the sample is rejected like NaN.
  TestPID big(-10.0f, -0.1f);
  big.update(65.0f, 65.0f, 1.0f, true);
  EXPECT_NEAR(big.update(3e38f, 65.0f, 1.0f, true), big.output(), 0.0);
  EXPECT_TRUE(std::isfinite(big.i()));
  // After a rejected sample the derivative restarts instead of differentiating across it.
  TestPID big_d(-10.0f, -0.1f, -10.0f);
  big_d.update(65.0f, 65.0f, 1.0f, true);
  big_d.update(3e38f, 65.0f, 1.0f, true);
  big_d.update(66.0f, 65.0f, 1.0f, true);
  EXPECT_NEAR(big_d.d(), 0.0f, 0.0);
  // track() rejects an overflowing sample as well, so no infinite term is stored.
  big_d.track(3e38f, 65.0f, 0.5f, 1.0f, true);
  EXPECT_NEAR(big_d.output(), 0.5f, 0.0);
  EXPECT_TRUE(std::isfinite(big_d.d()));
}

// ---------------------------------------------------------------------------------------------------------------
// Output limits

/// Self-regulating plant: settles at 20 + 100 * u.
struct Room {
  float y{45.0f};
  void step(float u, float dt) { this->y += dt * 0.5f * (u - (this->y - 20.0f) / 100.0f); }
};

TEST(PIDTest, OutputStaysWithinLimits) {
  TestPID c(0.05f, 0.001f, 0.0f, 0.0f, 0.1f, 0.8f);
  Room p;
  bool inside = true, hit_min = false, hit_max = false;
  for (int i = 0; i < 600; i++) {
    // Setpoint far above, then far below: the output must reach both limits and never leave them.
    float u = c.update(p.y, i < 300 ? 90.0f : 0.0f, 1.0f, true);
    inside = inside && u >= 0.1f && u <= 0.8f && c.output() == u;
    hit_min = hit_min || u == 0.1f;
    hit_max = hit_max || u == 0.8f;
    p.step(u, 1.0f);
  }
  EXPECT_TRUE(inside);
  EXPECT_TRUE(hit_min && hit_max);
}

TEST(PIDTest, StartsNearestToZero) {
  // The lower limit for positive limits, 0 for signed ones, the upper limit for negative ones.
  const float limits[3][3] = {{0.1f, 0.8f, 0.1f}, {-1.0f, 1.0f, 0.0f}, {-0.8f, -0.2f, -0.2f}};
  for (const auto &l : limits) {
    TestPID c(0.05f, 0.001f, 0.0f, 0.0f, l[0], l[1]);
    EXPECT_NEAR(c.output(), l[2], 0.0);
  }
}

TEST(PIDTest, SignedLimitsWithoutWindup) {
  // Limits -1..1: held at either limit for a long time, the output leaves it within a few steps once the setpoint can
  // be reached again, so neither end winds up.
  TestPID c(0.05f, 0.001f, 0.0f, 0.0f, -1.0f, 1.0f);
  Room p;
  for (float side : {1.0f, -1.0f}) {
    // Out of reach: the output sits at the limit for 2000 s.
    for (int i = 0; i < 2000; i++)
      p.step(c.update(p.y, 20.0f + side * 200.0f, 1.0f, true), 1.0f);
    EXPECT_NEAR(c.output(), side, 0.0);
    // Then a setpoint that needs 60 % on this side: the output leaves the limit at once.
    int steps = 0;
    while (steps < 100 && c.output() == side) {
      p.step(c.update(p.y, 20.0f + side * 60.0f, 1.0f, true), 1.0f);
      steps++;
    }
    EXPECT_TRUE(steps <= 3);
  }
}

TEST(PIDTest, RejectedLimitsKeepTheOldOnes) {
  TestPID c(0.05f, 0.001f, 0.0f, 0.0f, 0.1f, 0.8f);
  EXPECT_TRUE(!c.set_output_limits(0.8f, 0.2f));
  EXPECT_TRUE(!c.set_output_limits(0.5f, 0.5f));
  EXPECT_TRUE(!c.set_output_limits(NAN, 1.0f));
  EXPECT_TRUE(!c.set_output_limits(0.0f, INFINITY));
  // A setpoint the plant cannot reach drives the output to the old upper limit.
  Room p;
  float u = 0.0f;
  for (int i = 0; i < 1000; i++) {
    u = c.update(p.y, 500.0f, 1.0f, true);
    p.step(u, 1.0f);
  }
  EXPECT_NEAR(u, 0.8f, 0.0);
  EXPECT_TRUE(c.set_output_limits(0.0f, 0.5f));
  EXPECT_NEAR(c.update(p.y, 500.0f, 1.0f, true), 0.5f, 0.0);
}

// ---------------------------------------------------------------------------------------------------------------
// Configuration

TEST(PIDTest, RejectsInvalidConfiguration) {
  PID c;
  EXPECT_TRUE(!c.set_gains(NAN, 0.0f));
  EXPECT_TRUE(!c.set_gains(1.0f, INFINITY));
  EXPECT_TRUE(!c.set_gains(0.0f, 0.0f, 0.0f));          // no gain at all
  EXPECT_TRUE(!c.set_gains(-1.0f, 0.01f));              // mixed signs
  EXPECT_TRUE(!c.set_gains(1.0f, 0.01f, -1.0f));        // mixed signs
  EXPECT_TRUE(!c.set_gains(1.0f, 0.01f, 1.0f, -1.0f));  // tf < 0
  EXPECT_TRUE(!c.set_gains(0.0f, 0.01f, 1.0f));         // kd without kp needs tf
  EXPECT_TRUE(c.set_gains(0.0f, 0.01f, 1.0f, 2.0f));
  EXPECT_TRUE(!c.set_gains(1e30f, 1e-30f));  // Ti overflows
  EXPECT_TRUE(c.set_gains(-1.0f, -0.01f, -1.0f));
  EXPECT_TRUE(!c.set_gains(1.0f, 0.01f, 0.0f, 0.0f, -1.0f));  // max_dt < 0
  EXPECT_TRUE(!c.set_gains(1.0f, 0.01f, 0.0f, 0.0f, NAN));
}

TEST(PIDTest, DefaultsFollowTheGains) {
  TestPID c(-0.5f, -0.005f);  // Ti = 100 s
  EXPECT_NEAR(c.tt(), 30.0f, 1e-4);
  EXPECT_NEAR(c.max_dt(), 50.0f, 1e-4);
  c.set_gains(-0.5f, -0.005f, -5.0f);  // Td = 10 s: sqrt(Ti * Td) = 31.6 > 0.3 Ti
  EXPECT_NEAR(c.tt(), std::sqrt(1000.0f), 1e-3);
  EXPECT_NEAR(c.tf(), 1.0f, 1e-6);
  c.set_gains(-0.5f, -0.005f, -100.0f);  // Td = 200 s > Ti: tt capped at Ti
  EXPECT_NEAR(c.tt(), 100.0f, 1e-3);
  c.set_gains(-0.5f, -0.005f, -5.0f, 3.0f);
  EXPECT_NEAR(c.tf(), 3.0f, 0.0);
  EXPECT_TRUE(c.set_gains(-1.0f, -0.001f, 0.0f, 0.0f, 20.0f));
  EXPECT_NEAR(c.max_dt(), 20.0f, 0.0);
  EXPECT_NEAR(c.tf(), 0.0f, 0.0);
  EXPECT_TRUE(c.set_gains(-1.0f, -0.001f));  // max_dt 0: the default
  EXPECT_NEAR(c.tt(), 300.0f, 1e-3);
  EXPECT_NEAR(c.max_dt(), 500.0f, 1e-3);
}

TEST(PIDTest, OutputLimitsBeforeStart) {
  TestPID c(-0.5f, -0.005f, 0.0f, 0.0f, 0.2f, 1.0f);
  EXPECT_NEAR(c.output(), 0.2f, 0.0);
  EXPECT_NEAR(c.i(), 0.2f, 0.0);
  // A warm start from track() survives a later set_output_limits().
  TestPID w(-0.5f, -0.005f);
  w.track(65.0f, 65.0f, 0.6f, 1.0f, true);
  w.set_output_limits(0.1f, 1.0f);
  EXPECT_NEAR(w.update(65.0f, 65.0f, 1.0f, true), 0.6f, 1e-6);
}

// ---------------------------------------------------------------------------------------------------------------
// Bumpless transfer after track()

TEST(PIDTest, TrackIsBumpless) {
  // In equilibrium at u = 0.6, then manual 1.0 for T seconds: the first update() continues from 1.0 for every T.
  for (int seconds : {5, 30, 120, 600}) {
    TestPID c(STOVE_KP, STOVE_KI);
    Plant p(65.0f, 0.06f, -0.1f, 25, 0.6f);
    c.track(p.y, 65.0f, 0.6f, 1.0f, true);
    run(c, p, 65.0f, 500.0f);
    for (int t = 0; t < seconds; t++) {
      c.track(p.y, 65.0f, 1.0f, 1.0f, true);
      p.step(1.0f, 1.0f);
    }
    float u = c.update(p.y, 65.0f, 1.0f, true);
    EXPECT_NEAR(u, 1.0f, 1e-5);
    EXPECT_TRUE(!c.tracking());
  }
}

TEST(PIDTest, TrackWithLargeErrorStaysSmooth) {
  // track() with 25 K error: I is set far outside its band. It may only move back towards the band, so the output
  // does not jump to the other limit one step later.
  TestPID c(STOVE_KP, STOVE_KI);
  for (int t = 0; t < 30; t++)
    c.track(40.0f, 65.0f, 1.0f, 1.0f, true);
  float u1 = c.update(40.0f, 65.0f, 1.0f, true);
  float u2 = c.update(40.0f, 65.0f, 1.0f, true);
  float u3 = c.update(40.0f, 65.0f, 1.0f, true);
  EXPECT_NEAR(u1, 1.0f, 1e-5);
  EXPECT_TRUE(u2 > 0.95f && u3 > 0.9f && u3 <= u2);
  // The mirror case: pump off by hand while the stove is 25 K too hot (I far below the band).
  TestPID m(STOVE_KP, STOVE_KI);
  for (int t = 0; t < 30; t++)
    m.track(90.0f, 65.0f, 0.0f, 1.0f, true);
  float m1 = m.update(90.0f, 65.0f, 1.0f, true);
  float m2 = m.update(90.0f, 65.0f, 1.0f, true);
  float m3 = m.update(90.0f, 65.0f, 1.0f, true);
  EXPECT_NEAR(m1, 0.0f, 1e-5);
  EXPECT_TRUE(m2 < 0.05f && m3 < 0.1f && m3 >= m2);
}

TEST(PIDTest, TrackKeepsDerivativeRunning) {
  // In manual mode the derivative follows the measurement, so it is up to date when automatic mode starts.
  TestPID c(-0.5f, -0.005f, -2.0f);  // tf = 0.4 s
  float y = 60.0f;
  for (int t = 0; t < 60; t++) {
    c.track(y, 65.0f, 0.8f, 1.0f, true);
    y += 0.1f;
  }
  EXPECT_NEAR(c.d(), 2.0f * 0.1f, 1e-4);  // steady slope: D = -kd * dy/dt
  EXPECT_NEAR(c.update(y, 65.0f, 1.0f, true), 0.8f, 1e-5);
  EXPECT_NEAR(c.d(), 2.0f * 0.1f, 1e-4);
}

TEST(PIDTest, TrackWithNanSensorThenAutoIsBumpless) {
  // Sensor fails, the safety layer drives 100 % via track(); when the sensor is back, update() starts from 100 %.
  TestPID c(STOVE_KP, STOVE_KI, STOVE_KP * 10.0f);
  c.track(65.0f, 65.0f, 0.5f, 1.0f, true);
  for (int t = 0; t < 100; t++)
    c.update(65.0f, 65.0f, 1.0f, true);
  for (int t = 0; t < 120; t++)
    c.track(NAN, 65.0f, 1.0f, 1.0f, true);
  EXPECT_NEAR(c.output(), 1.0f, 0.0);
  EXPECT_NEAR(c.update(NAN, 65.0f, 1.0f, true), 1.0f, 0.0);  // still no sensor: held
  EXPECT_NEAR(c.update(70.0f, 65.0f, 1.0f, true), 1.0f, 1e-5);
}

TEST(PIDTest, TrackAcceptsOutputBeyondLimits) {
  TestPID c(-0.5f, -0.005f, 0.0f, 0.0f, 0.2f, 1.0f);
  c.track(65.0f, 65.0f, 1.2f, 1.0f, true);
  EXPECT_NEAR(c.output(), 1.2f, 0.0);
  EXPECT_NEAR(c.update(NAN, 65.0f, 1.0f, true), 1.0f, 0.0);  // held output is clamped
  EXPECT_NEAR(c.update(65.0f, 65.0f, 1.0f, true), 1.0f, 1e-6);
  c.track(65.0f, 65.0f, NAN, 1.0f, true);  // NaN u_applied keeps the output
  EXPECT_NEAR(c.output(), 1.0f, 0.0);
}

/// The first update() after an output beyond the limits continues from the limit the plant gets, not from that output.
TEST(PIDTest, IntegralContinuesFromTheClampedOutput) {
  TestPID c(-0.5f, -0.005f, 0.0f, 0.0f, 0.2f, 1.0f);
  c.track(65.0f, 65.0f, 1.2f, 1.0f, true);
  EXPECT_NEAR(c.update(65.0f, 65.0f, 1.0f, true), 1.0f, 1e-6);
  EXPECT_NEAR(c.i(), 1.0f, 1e-6);
}

/// The time of a sample that overflowed is not lost: the next valid one covers it.
TEST(PIDTest, OverflowedSampleKeepsItsTime) {
  TestPID c(10.0f, 0.1f);
  c.update(20.0f, 20.0f, 1.0f, true);
  c.update(3e38f, 20.0f, 2.0f, true);
  EXPECT_NEAR(c.pending_dt(), 2.0f, 0.0);
}

/// A P controller has no integral that could take a bumpless shift back: after track() (here a start output of 0 with
/// the room 6 K too cold) the output follows the error alone, and keeps no offset.
TEST(PIDTest, TrackWithoutIntegralKeepsNoBias) {
  TestPID c(0.2f, 0.0f);
  c.track(15.0f, 21.0f, 0.0f, 1.0f, true);
  EXPECT_NEAR(c.update(15.0f, 21.0f, 1.0f, true), 1.0f, 1e-6);  // 0.2 * 6, clamped: jumps to the P output
  EXPECT_NEAR(c.update(20.0f, 21.0f, 1.0f, true), 0.2f, 1e-6);  // u = kp * e, no offset from the start
  EXPECT_NEAR(c.i(), 0.0f, 1e-6);
}

/// The time spent tracking (sensor NaN at boot, output held) is not integrated by the first update() afterwards.
TEST(PIDTest, FirstUpdateAfterTrackIntegratesOnlyItsStep) {
  TestPID c(0.01f, 0.0005f);  // Ti 20 s, max_dt 10 s
  for (int k = 0; k < 8; k++)
    c.track(NAN, 30.0f, 0.0f, 1.0f, true);  // 8 s without a measurement
  float u = c.update(20.0f, 30.0f, 1.0f, true);
  // Continues from 0; I moves by ki * e * dt = 0.005 only, not by the 9 s since the last valid sample.
  EXPECT_NEAR(u, 0.0f, 1e-6);
  EXPECT_NEAR(c.i(), -0.1f + 0.005f, 1e-6);
}

}  // namespace
}  // namespace esphome::pid_loop::testing
