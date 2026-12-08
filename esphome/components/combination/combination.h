#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::combination {

class CombinationComponent : public Component, public sensor::Sensor {
 public:
  /// @brief Logs all source sensor's names
  virtual void log_source_sensors() = 0;

 protected:
  static constexpr uint32_t NEW_VALUE_DEFER_ID = 0;

  /// @brief Logs the sensor for use in dump_config
  /// @param combo_type Name of the combination operation
  void log_config_(const LogString *combo_type);

  /// Recomputes on the next loop after `sensor` updates, once per loop however many sources update
  template<typename T> static void defer_on_update(T *self, sensor::Sensor *sensor) {
    sensor->add_on_state_callback(
        [self](float value) { self->defer(NEW_VALUE_DEFER_ID, [self, value]() { self->handle_new_value(value); }); });
  }
};

/// @brief Base class for operations that do not require an extra parameter to compute the combination
class CombinationNoParameterComponent : public CombinationComponent {
 public:
  /// @brief Adds a callback to each source sensor
  void setup() override;

  void set_sensor_storage(std::span<Sensor *> storage) { this->sensors_.init(storage); }
  void add_source(Sensor *sensor);

  /// @brief Computes the combination
  /// @param value Newest sensor measurement
  virtual void handle_new_value(float value) = 0;

  /// @brief Logs all source sensor's names in sensors_
  void log_source_sensors() override;

 protected:
  /// Smallest and largest finite source state; infinity and -infinity when there is none
  void finite_min_max_(float &min_value, float &max_value) const;

  StaticFixedVector<Sensor *> sensors_;
};

// Base class for operations that require one parameter to compute the combination
class CombinationOneParameterComponent : public CombinationComponent {
 public:
  struct SensorSource {
    sensor::Sensor *sensor;
    TemplatableFn<float, float> compute;
    CombinationOneParameterComponent *parent;
  };

  void set_source_storage(std::span<SensorSource> storage) { this->sensor_sources_.init(storage); }
  void add_source(Sensor *sensor, TemplatableFn<float, float> compute) {
    this->sensor_sources_.push_back({sensor, compute, this});
  }

  /// @brief Logs all source sensors' names in sensor_sources_
  void log_source_sensors() override;

 protected:
  StaticFixedVector<SensorSource> sensor_sources_;
};

/// @brief One-parameter operations that recompute from all sources on the next loop after any source updates
class DeferredOneParameterComponent : public CombinationOneParameterComponent {
 public:
  /// @brief Adds a callback to each source sensor
  void setup() override;

  /// @brief Computes the combination
  /// @param value Newest sensor measurement
  virtual void handle_new_value(float value) = 0;
};

#define COMBINATION_SUB_SENSORS(SENSOR) SENSOR(std_dev, "Standard Deviation Sensor:")

class KalmanCombinationComponent final : public CombinationOneParameterComponent {
  // Optional sensor for publishing the current error
  SUB_SENSORS(COMBINATION_SUB_SENSORS)

 public:
  void dump_config() override;
  void setup() override;

  void set_process_std_dev(float process_std_dev) {
    this->update_variance_value_ = process_std_dev * process_std_dev * 0.001f;
  }

 protected:
  void update_variance_();
  void correct_(float value, float stddev);

  // Tick of the last update
  uint32_t last_update_{0};
  // Change of the variance, per ms
  float update_variance_value_{0.f};

  // Best guess for the state and its variance
  float state_{NAN};
  float variance_{INFINITY};
};

class LinearCombinationComponent final : public DeferredOneParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("linear")); }

  void handle_new_value(float value) override;
};

class WeightedMeanCombinationComponent final : public DeferredOneParameterComponent {
 public:
  void setup() override;
  void dump_config() override { this->log_config_(LOG_STR("weighted_mean")); }

  void handle_new_value(float value) override;
};

class MaximumCombinationComponent final : public CombinationNoParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("max")); }

  void handle_new_value(float value) override;
};

class MeanCombinationComponent final : public CombinationNoParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("mean")); }

  void handle_new_value(float value) override;
};

class MedianCombinationComponent final : public CombinationNoParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("median")); }

  void handle_new_value(float value) override;
};

class MinimumCombinationComponent final : public CombinationNoParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("min")); }

  void handle_new_value(float value) override;
};

class MostRecentCombinationComponent final : public CombinationNoParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("most_recently_updated")); }

  void handle_new_value(float value) override;
};

class RangeCombinationComponent final : public CombinationNoParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("range")); }

  void handle_new_value(float value) override;
};

class SumCombinationComponent final : public CombinationNoParameterComponent {
 public:
  void dump_config() override { this->log_config_(LOG_STR("sum")); }

  void handle_new_value(float value) override;
};

}  // namespace esphome::combination
