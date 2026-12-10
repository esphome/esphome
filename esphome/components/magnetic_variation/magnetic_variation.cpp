#include "magnetic_variation.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cmath>
#include <cstdint>
#include <numbers>

namespace esphome::magnetic_variation {

ESPHOME_LOG_TAG(TAG, "magnetic_variation");

// Altitude and date changes that need a new calculation: about 0.01 and 0.03 degrees in most places
static constexpr float UPDATE_ALTITUDE = 1000.0f;
static constexpr float UPDATE_YEARS = 30.0f / 365.25f;
static constexpr float METERS_PER_DEGREE = 111195.0f;
static constexpr float SECONDS_PER_YEAR = 31556952.0f;

// WMM2025 (NOAA NCEI, epoch 2025.0): degree n, order m, g and h in nT, and their yearly changes, in order of n then m
struct Coefficient {
  uint8_t n;
  uint8_t m;
  float g;
  float h;
  float g_dot;
  float h_dot;
};
static constexpr float EPOCH = 2025.0f;
static constexpr int DEGREE = 12;
// clang-format off
static constexpr Coefficient COEFFICIENTS[] = {
    {1, 0, -29351.8f, 0.0f, 12.0f, 0.0f},
    {1, 1, -1410.8f, 4545.4f, 9.7f, -21.5f},
    {2, 0, -2556.6f, 0.0f, -11.6f, 0.0f},
    {2, 1, 2951.1f, -3133.6f, -5.2f, -27.7f},
    {2, 2, 1649.3f, -815.1f, -8.0f, -12.1f},
    {3, 0, 1361.0f, 0.0f, -1.3f, 0.0f},
    {3, 1, -2404.1f, -56.6f, -4.2f, 4.0f},
    {3, 2, 1243.8f, 237.5f, 0.4f, -0.3f},
    {3, 3, 453.6f, -549.5f, -15.6f, -4.1f},
    {4, 0, 895.0f, 0.0f, -1.6f, 0.0f},
    {4, 1, 799.5f, 278.6f, -2.4f, -1.1f},
    {4, 2, 55.7f, -133.9f, -6.0f, 4.1f},
    {4, 3, -281.1f, 212.0f, 5.6f, 1.6f},
    {4, 4, 12.1f, -375.6f, -7.0f, -4.4f},
    {5, 0, -233.2f, 0.0f, 0.6f, 0.0f},
    {5, 1, 368.9f, 45.4f, 1.4f, -0.5f},
    {5, 2, 187.2f, 220.2f, 0.0f, 2.2f},
    {5, 3, -138.7f, -122.9f, 0.6f, 0.4f},
    {5, 4, -142.0f, 43.0f, 2.2f, 1.7f},
    {5, 5, 20.9f, 106.1f, 0.9f, 1.9f},
    {6, 0, 64.4f, 0.0f, -0.2f, 0.0f},
    {6, 1, 63.8f, -18.4f, -0.4f, 0.3f},
    {6, 2, 76.9f, 16.8f, 0.9f, -1.6f},
    {6, 3, -115.7f, 48.8f, 1.2f, -0.4f},
    {6, 4, -40.9f, -59.8f, -0.9f, 0.9f},
    {6, 5, 14.9f, 10.9f, 0.3f, 0.7f},
    {6, 6, -60.7f, 72.7f, 0.9f, 0.9f},
    {7, 0, 79.5f, 0.0f, -0.0f, 0.0f},
    {7, 1, -77.0f, -48.9f, -0.1f, 0.6f},
    {7, 2, -8.8f, -14.4f, -0.1f, 0.5f},
    {7, 3, 59.3f, -1.0f, 0.5f, -0.8f},
    {7, 4, 15.8f, 23.4f, -0.1f, 0.0f},
    {7, 5, 2.5f, -7.4f, -0.8f, -1.0f},
    {7, 6, -11.1f, -25.1f, -0.8f, 0.6f},
    {7, 7, 14.2f, -2.3f, 0.8f, -0.2f},
    {8, 0, 23.2f, 0.0f, -0.1f, 0.0f},
    {8, 1, 10.8f, 7.1f, 0.2f, -0.2f},
    {8, 2, -17.5f, -12.6f, 0.0f, 0.5f},
    {8, 3, 2.0f, 11.4f, 0.5f, -0.4f},
    {8, 4, -21.7f, -9.7f, -0.1f, 0.4f},
    {8, 5, 16.9f, 12.7f, 0.3f, -0.5f},
    {8, 6, 15.0f, 0.7f, 0.2f, -0.6f},
    {8, 7, -16.8f, -5.2f, -0.0f, 0.3f},
    {8, 8, 0.9f, 3.9f, 0.2f, 0.2f},
    {9, 0, 4.6f, 0.0f, -0.0f, 0.0f},
    {9, 1, 7.8f, -24.8f, -0.1f, -0.3f},
    {9, 2, 3.0f, 12.2f, 0.1f, 0.3f},
    {9, 3, -0.2f, 8.3f, 0.3f, -0.3f},
    {9, 4, -2.5f, -3.3f, -0.3f, 0.3f},
    {9, 5, -13.1f, -5.2f, 0.0f, 0.2f},
    {9, 6, 2.4f, 7.2f, 0.3f, -0.1f},
    {9, 7, 8.6f, -0.6f, -0.1f, -0.2f},
    {9, 8, -8.7f, 0.8f, 0.1f, 0.4f},
    {9, 9, -12.9f, 10.0f, -0.1f, 0.1f},
    {10, 0, -1.3f, 0.0f, 0.1f, 0.0f},
    {10, 1, -6.4f, 3.3f, 0.0f, 0.0f},
    {10, 2, 0.2f, 0.0f, 0.1f, -0.0f},
    {10, 3, 2.0f, 2.4f, 0.1f, -0.2f},
    {10, 4, -1.0f, 5.3f, -0.0f, 0.1f},
    {10, 5, -0.6f, -9.1f, -0.3f, -0.1f},
    {10, 6, -0.9f, 0.4f, 0.0f, 0.1f},
    {10, 7, 1.5f, -4.2f, -0.1f, 0.0f},
    {10, 8, 0.9f, -3.8f, -0.1f, -0.1f},
    {10, 9, -2.7f, 0.9f, -0.0f, 0.2f},
    {10, 10, -3.9f, -9.1f, -0.0f, -0.0f},
    {11, 0, 2.9f, 0.0f, 0.0f, 0.0f},
    {11, 1, -1.5f, 0.0f, -0.0f, -0.0f},
    {11, 2, -2.5f, 2.9f, 0.0f, 0.1f},
    {11, 3, 2.4f, -0.6f, 0.0f, -0.0f},
    {11, 4, -0.6f, 0.2f, 0.0f, 0.1f},
    {11, 5, -0.1f, 0.5f, -0.1f, -0.0f},
    {11, 6, -0.6f, -0.3f, 0.0f, -0.0f},
    {11, 7, -0.1f, -1.2f, -0.0f, 0.1f},
    {11, 8, 1.1f, -1.7f, -0.1f, -0.0f},
    {11, 9, -1.0f, -2.9f, -0.1f, 0.0f},
    {11, 10, -0.2f, -1.8f, -0.1f, 0.0f},
    {11, 11, 2.6f, -2.3f, -0.1f, 0.0f},
    {12, 0, -2.0f, 0.0f, 0.0f, 0.0f},
    {12, 1, -0.2f, -1.3f, 0.0f, -0.0f},
    {12, 2, 0.3f, 0.7f, -0.0f, 0.0f},
    {12, 3, 1.2f, 1.0f, -0.0f, -0.1f},
    {12, 4, -1.3f, -1.4f, -0.0f, 0.1f},
    {12, 5, 0.6f, -0.0f, -0.0f, -0.0f},
    {12, 6, 0.6f, 0.6f, 0.1f, -0.0f},
    {12, 7, 0.5f, -0.1f, -0.0f, -0.0f},
    {12, 8, -0.1f, 0.8f, 0.0f, 0.0f},
    {12, 9, -0.4f, 0.1f, 0.0f, -0.0f},
    {12, 10, -0.2f, -1.0f, -0.1f, -0.0f},
    {12, 11, -1.3f, 0.1f, -0.0f, 0.0f},
    {12, 12, -0.7f, 0.2f, -0.1f, -0.1f},
};
// clang-format on
static_assert(sizeof(COEFFICIENTS) / sizeof(COEFFICIENTS[0]) == DEGREE * (DEGREE + 3) / 2);

float MagneticVariationSensor::calculate(float latitude, float longitude, float altitude, float year) {
  // WGS 84 ellipsoid and the model's reference radius, in km
  constexpr double a = 6378.137, b = 6356.7523142, re = 6371.2;
  constexpr double a2 = a * a, b2 = b * b, c2 = a2 - b2, a4 = a2 * a2, b4 = b2 * b2, c4 = a4 - b4;

  const double dt = clamp(year, EPOCH, EPOCH + 5.0f) - EPOCH;
  // Geodetic to spherical
  const double lat = latitude * std::numbers::pi / 180.0, lon = longitude * std::numbers::pi / 180.0,
               alt = altitude / 1000.0;
  const double slat = std::sin(lat), clat = std::cos(lat);
  const double slat2 = slat * slat, clat2 = clat * clat;
  const double q = std::sqrt(a2 - c2 * slat2);
  const double q1 = alt * q;
  const double q2 = ((q1 + a2) / (q1 + b2)) * ((q1 + a2) / (q1 + b2));
  const double ct = slat / std::sqrt(q2 * clat2 + slat2);
  const double st = std::sqrt(1.0 - ct * ct);
  if (st < 1e-9)
    return NAN;
  const double r = std::sqrt(alt * alt + 2.0 * q1 + (a4 - c4 * slat2) / (q * q));
  const double d = std::sqrt(a2 * clat2 + b2 * slat2);
  const double ca = (alt + d) / r;
  const double sa = c2 * clat * slat / (r * d);

  double sp[DEGREE + 1], cp[DEGREE + 1];
  sp[0] = 0.0;
  cp[0] = 1.0;
  sp[1] = std::sin(lon);
  cp[1] = std::cos(lon);
  for (int m = 2; m <= DEGREE; m++) {
    sp[m] = sp[1] * cp[m - 1] + cp[1] * sp[m - 1];
    cp[m] = cp[1] * cp[m - 1] - sp[1] * sp[m - 1];
  }

  // Unnormalized associated Legendre functions and their derivatives, by order m, for degrees n, n - 1 and n - 2
  double p[DEGREE + 1] = {}, p1[DEGREE + 1] = {1.0}, p2[DEGREE + 1] = {};
  double dp[DEGREE + 1] = {}, dp1[DEGREE + 1] = {}, dp2[DEGREE + 1] = {};
  const double aor = re / r;
  double ar = aor * aor;
  double br = 0.0, bt = 0.0, bp = 0.0;
  // The Schmidt semi-normalization factor for order 0 of degree n
  double norm0 = 1.0;
  const Coefficient *coefficient = COEFFICIENTS;
  for (int n = 1; n <= DEGREE; n++) {
    ar *= aor;
    norm0 *= double(2 * n - 1) / n;
    double norm = norm0;
    for (int m = 0; m <= n; m++, coefficient++) {
      if (m > 0)
        norm *= std::sqrt(double((n - m + 1) * (m == 1 ? 2 : 1)) / double(n + m));
      if (n == m) {
        p[m] = st * p1[m - 1];
        dp[m] = st * dp1[m - 1] + ct * p1[m - 1];
      } else if (n == 1) {
        p[m] = ct * p1[m];
        dp[m] = ct * dp1[m] - st * p1[m];
      } else {
        const double k = double((n - 1) * (n - 1) - m * m) / double((2 * n - 1) * (2 * n - 3));
        const double pm2 = m > n - 2 ? 0.0 : p2[m];
        const double dpm2 = m > n - 2 ? 0.0 : dp2[m];
        p[m] = ct * p1[m] - k * pm2;
        dp[m] = ct * dp1[m] - st * p1[m] - k * dpm2;
      }
      const double g = (coefficient->g + dt * coefficient->g_dot) * norm;
      const double h = (coefficient->h + dt * coefficient->h_dot) * norm;
      const double t1 = g * cp[m] + h * sp[m];
      const double t2 = g * sp[m] - h * cp[m];
      const double par = ar * p[m];
      bt -= ar * t1 * dp[m];
      bp += m * t2 * par;
      br += (n + 1) * t1 * par;
    }
    for (int m = 0; m <= DEGREE; m++) {
      p2[m] = p1[m];
      dp2[m] = dp1[m];
      p1[m] = m <= n ? p[m] : 0.0;
      dp1[m] = m <= n ? dp[m] : 0.0;
    }
  }
  bp /= st;
  const double bx = -bt * ca - br * sa;
  return static_cast<float>(std::atan2(bp, bx) * 180.0 / std::numbers::pi);
}

void MagneticVariationSensor::setup() {
  auto request = [this](float) { this->enable_loop(); };
  this->latitude_sensor_->add_on_state_callback(request);
  this->longitude_sensor_->add_on_state_callback(request);
  if (this->altitude_sensor_ != nullptr)
    this->altitude_sensor_->add_on_state_callback(request);
}

void MagneticVariationSensor::loop() {
  this->disable_loop();
  const float latitude = this->latitude_sensor_->get_state();
  const float longitude = this->longitude_sensor_->get_state();
  if (std::isnan(latitude) || std::isnan(longitude))
    return;
  float altitude = this->altitude_sensor_ != nullptr ? this->altitude_sensor_->get_state() : 0.0f;
  if (std::isnan(altitude))
    altitude = 0.0f;
  const float year = this->year_();
  if (!std::isnan(this->latitude_)) {
    // Distance by the equirectangular approximation: near enough over a few km
    const float north = (latitude - this->latitude_) * METERS_PER_DEGREE;
    float east_degrees = std::fabs(longitude - this->longitude_);
    if (east_degrees > 180.0f)
      east_degrees = 360.0f - east_degrees;
    const float east = east_degrees * METERS_PER_DEGREE * std::cos(latitude * std::numbers::pi_v<float> / 180.0f);
    if (north * north + east * east < this->update_distance_ * this->update_distance_ &&
        std::fabs(altitude - this->altitude_) < UPDATE_ALTITUDE &&
        std::fabs(year - this->year_calculated_) < UPDATE_YEARS)
      return;
  }
  this->latitude_ = latitude;
  this->longitude_ = longitude;
  this->altitude_ = altitude;
  this->year_calculated_ = year;
  this->publish_state(calculate(latitude, longitude, altitude, year));
}

float MagneticVariationSensor::year_() const {
  time_t now = App.get_build_time();
#ifdef USE_TIME
  if (this->time_ != nullptr) {
    const ESPTime utc = this->time_->utcnow();
    if (utc.is_valid())
      now = utc.timestamp;
  }
#endif
  return 1970.0f + static_cast<float>(now) / SECONDS_PER_YEAR;
}

void MagneticVariationSensor::dump_config() {
  LOG_SENSOR("", "Magnetic Variation", this);
  ESP_LOGCONFIG(TAG,
                "  Model: WMM2025\n"
                "  Update distance: %.0f m",
                this->update_distance_);
}

}  // namespace esphome::magnetic_variation
