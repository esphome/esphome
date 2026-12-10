#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/defines.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

namespace esphome::magnetic_variation {

/// The magnetic variation (declination) at a position from the World Magnetic Model 2025, in degrees, east positive.
/// It is worked out again only once the position has moved by the update distance, the altitude by 1 km, or the date
/// by 30 days.
class MagneticVariationSensor final : public sensor::Sensor, public Component {
 public:
  void set_latitude_sensor(sensor::Sensor *sensor) { this->latitude_sensor_ = sensor; }
  void set_longitude_sensor(sensor::Sensor *sensor) { this->longitude_sensor_ = sensor; }
  void set_altitude_sensor(sensor::Sensor *sensor) { this->altitude_sensor_ = sensor; }
#ifdef USE_TIME
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
#endif
  /// In meters
  void set_update_distance(float distance) { this->update_distance_ = distance; }

  void setup() override;
  void loop() override;
  void dump_config() override;

  /// The variation in degrees, east positive, at a latitude and longitude in degrees, an altitude in meters above the
  /// ellipsoid, and a date as a decimal year; a date outside 2025.0 to 2030.0 is taken at the nearer end. NAN at a
  /// pole.
  static float calculate(float latitude, float longitude, float altitude, float year);

 protected:
  /// The date as a decimal year, from the time source if it has the time, else the build time
  float year_() const;

  sensor::Sensor *latitude_sensor_{nullptr};
  sensor::Sensor *longitude_sensor_{nullptr};
  sensor::Sensor *altitude_sensor_{nullptr};
#ifdef USE_TIME
  time::RealTimeClock *time_{nullptr};
#endif
  float update_distance_{10000.0f};
  // The inputs of the last calculation
  float latitude_{NAN};
  float longitude_{NAN};
  float altitude_{0.0f};
  float year_calculated_{NAN};
};

}  // namespace esphome::magnetic_variation
