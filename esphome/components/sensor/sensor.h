#pragma once

#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_SENSOR_FILTER
#include "esphome/components/sensor/filter.h"
#endif

#include <cmath>
#include <initializer_list>
#include <iterator>
#include <memory>

namespace esphome::sensor {

class Sensor;

void log_sensor(const char *tag, const char *prefix, const char *type, Sensor *obj);

#define LOG_SENSOR(prefix, type, obj) log_sensor(TAG, prefix, LOG_STR_LITERAL(type), obj)
/// Log every sensor of obj's SUB_SENSORS() list.
#define LOG_SUB_SENSORS(obj) (obj)->dump_sub_sensors_(TAG)

#define SUB_SENSOR(name) \
 protected: \
  sensor::Sensor *name##_sensor_{nullptr}; \
\
 public: \
  ESPHOME_SUB_SENSORS_SETTER_(name)

#ifdef USE_ESP8266
using SubSensorLabels = const char *;  // one flash string with a NUL after each label
#else
using SubSensorLabels = const char *const *;  // one pointer per label, so identical strings can share storage
#endif
/// Log the count sensors of a SUB_SENSORS() list; used by its dump method. count must be at least 1.
void log_sub_sensors(const char *tag, SubSensorLabels labels, Sensor *const *sensors, size_t count);

/**
 * Declare sub-sensors as SUB_SENSOR(name) would; LOG_SUB_SENSORS(this) in dump_config() then logs each one as
 * LOG_SENSOR("  ", label, ...) does. One list per class, of up to 128 entries; the members share storage with the
 * array sub_sensors_.
 *
 *   SUB_SENSORS((voltage, "Voltage"), (current, "Current"))
 *
 * An entry that only some builds have goes through a component macro that expands to its arguments or to nothing:
 * MY_HUB_EXTRA((extra, "Extra"), (more, "More")), with #define MY_HUB_EXTRA(...) __VA_ARGS__ under #ifdef.
 */
#define SUB_SENSORS(...) ESPHOME_SUB_SENSORS_(ESPHOME_SUB_SENSORS_SEQ_(__VA_ARGS__))
#define ESPHOME_SUB_SENSORS_(LIST) \
\
 protected: \
  union { \
    struct { \
      ESPHOME_SUB_SENSORS_EACH_(MEMBER, LIST) \
    }; \
    sensor::Sensor *sub_sensors_[0 ESPHOME_SUB_SENSORS_EACH_(COUNT, LIST)]{}; \
  }; \
  void dump_sub_sensors_(const char *tag) const { \
    ESPHOME_SUB_SENSORS_LABELS_(ESPHOME_SUB_SENSORS_EACH_(LABEL, LIST)) \
    sensor::log_sub_sensors(tag, LABELS, this->sub_sensors_, std::size(this->sub_sensors_)); \
  } \
\
 public: \
  ESPHOME_SUB_SENSORS_EACH_(SETTER, LIST)

#define ESPHOME_SUB_SENSORS_MEMBER_(name, label) sensor::Sensor *name##_sensor_;
#define ESPHOME_SUB_SENSORS_COUNT_(name, label) +1  // NOLINT(bugprone-macro-parentheses)
#define ESPHOME_SUB_SENSORS_SETTER_(name, ...) \
  void set_##name##_sensor(sensor::Sensor *s) { this->name##_sensor_ = s; }
#ifdef USE_ESP8266
// A PROGMEM array, not PSTR(): the linker splits a PSTR() at each NUL and merges the pieces with other strings.
#define ESPHOME_SUB_SENSORS_LABELS_(...) static constexpr char LABELS[] PROGMEM = __VA_ARGS__;
#define ESPHOME_SUB_SENSORS_LABEL_(name, label) label "\0"
#else
#define ESPHOME_SUB_SENSORS_LABELS_(...) static constexpr const char *const LABELS[] = {__VA_ARGS__};
#define ESPHOME_SUB_SENSORS_LABEL_(name, label) label,
#endif

// Apply ESPHOME_SUB_SENSORS_<what>_ to each entry of the sequence LIST, (a, "A")(b, "B"): the _A and _B macros
// handle one entry each and name the other for the next, and the empty () after the last entry ends the walk.
#define ESPHOME_SUB_SENSORS_EACH_(what, LIST) ESPHOME_SUB_SENSORS_##what##_A LIST()
#define ESPHOME_SUB_SENSORS_MEMBER_A(...) \
  __VA_OPT__(ESPHOME_SUB_SENSORS_MEMBER_(__VA_ARGS__) ESPHOME_SUB_SENSORS_MEMBER_B)
#define ESPHOME_SUB_SENSORS_MEMBER_B(...) \
  __VA_OPT__(ESPHOME_SUB_SENSORS_MEMBER_(__VA_ARGS__) ESPHOME_SUB_SENSORS_MEMBER_A)
#define ESPHOME_SUB_SENSORS_COUNT_A(...) __VA_OPT__(ESPHOME_SUB_SENSORS_COUNT_(__VA_ARGS__) ESPHOME_SUB_SENSORS_COUNT_B)
#define ESPHOME_SUB_SENSORS_COUNT_B(...) __VA_OPT__(ESPHOME_SUB_SENSORS_COUNT_(__VA_ARGS__) ESPHOME_SUB_SENSORS_COUNT_A)
#define ESPHOME_SUB_SENSORS_LABEL_A(...) __VA_OPT__(ESPHOME_SUB_SENSORS_LABEL_(__VA_ARGS__) ESPHOME_SUB_SENSORS_LABEL_B)
#define ESPHOME_SUB_SENSORS_LABEL_B(...) __VA_OPT__(ESPHOME_SUB_SENSORS_LABEL_(__VA_ARGS__) ESPHOME_SUB_SENSORS_LABEL_A)
#define ESPHOME_SUB_SENSORS_SETTER_A(...) \
  __VA_OPT__(ESPHOME_SUB_SENSORS_SETTER_(__VA_ARGS__) ESPHOME_SUB_SENSORS_SETTER_B)
#define ESPHOME_SUB_SENSORS_SETTER_B(...) \
  __VA_OPT__(ESPHOME_SUB_SENSORS_SETTER_(__VA_ARGS__) ESPHOME_SUB_SENSORS_SETTER_A)

// Turn the comma list into that sequence, dropping empty entries (optional ones this build leaves out). Each step
// names the next through AGAIN_ (), which only expands on the next rescan; EXPAND_ rescans 128 times. This pass
// only copies the entries, so its rescans stay cheap.
#define ESPHOME_SUB_SENSORS_SEQ_(...) __VA_OPT__(ESPHOME_SUB_SENSORS_EXPAND_(ESPHOME_SUB_SENSORS_STEP_(__VA_ARGS__)))
#define ESPHOME_SUB_SENSORS_STEP_(entry, ...) \
  entry __VA_OPT__(ESPHOME_SUB_SENSORS_AGAIN_ ESPHOME_SUB_SENSORS_PARENS_(__VA_ARGS__))
#define ESPHOME_SUB_SENSORS_AGAIN_() ESPHOME_SUB_SENSORS_STEP_
#define ESPHOME_SUB_SENSORS_PARENS_ ()
#define ESPHOME_SUB_SENSORS_EXPAND_(...) ESPHOME_SSX3_(ESPHOME_SSX3_(__VA_ARGS__))
#define ESPHOME_SSX3_(...) ESPHOME_SSX2_(ESPHOME_SSX2_(ESPHOME_SSX2_(ESPHOME_SSX2_(__VA_ARGS__))))
#define ESPHOME_SSX2_(...) ESPHOME_SSX1_(ESPHOME_SSX1_(ESPHOME_SSX1_(ESPHOME_SSX1_(__VA_ARGS__))))
#define ESPHOME_SSX1_(...) ESPHOME_SSX0_(ESPHOME_SSX0_(ESPHOME_SSX0_(ESPHOME_SSX0_(__VA_ARGS__))))
#define ESPHOME_SSX0_(...) __VA_ARGS__

/// Declare set_<name>_sensor(idx, sensor), storing into this->array[idx].field; the class declares the array.
#define SUB_SENSOR_INDEXED(name, array, field) \
 public: \
  void set_##name##_sensor(uint8_t idx, sensor::Sensor *sensor) { this->array[idx].field = sensor; }

/**
 * Sensor state classes
 */
enum StateClass : uint8_t {
  STATE_CLASS_NONE = 0,
  STATE_CLASS_MEASUREMENT = 1,
  STATE_CLASS_TOTAL_INCREASING = 2,
  STATE_CLASS_TOTAL = 3,
  STATE_CLASS_MEASUREMENT_ANGLE = 4
};
constexpr uint8_t STATE_CLASS_LAST = static_cast<uint8_t>(STATE_CLASS_MEASUREMENT_ANGLE);

const LogString *state_class_to_string(StateClass state_class);

/** Base-class for all sensors.
 *
 * A sensor has unit of measurement and can use publish_state to send out a new value with the specified accuracy.
 */
class Sensor : public EntityBase {
 public:
  explicit Sensor();

  /// Get the accuracy in decimals, using the manual override if set.
  int8_t get_accuracy_decimals();
  /// Manually set the accuracy in decimals.
  void set_accuracy_decimals(int8_t accuracy_decimals);
  /// Check if the accuracy in decimals has been manually set.
  bool has_accuracy_decimals() const { return this->sensor_flags_.has_accuracy_override; }

  /// Get the state class, using the manual override if set.
  StateClass get_state_class();
  /// Manually set the state class.
  void set_state_class(StateClass state_class);

  /**
   * Get whether force update mode is enabled.
   *
   * If the sensor is in force_update mode, the frontend is required to save all
   * state changes to the database when they are published, even if the state is the
   * same as before.
   */
  bool get_force_update() const { return sensor_flags_.force_update; }
  /// Set force update mode.
  void set_force_update(bool force_update) { sensor_flags_.force_update = force_update; }

#ifdef USE_SENSOR_FILTER
  /// Add a filter to the filter chain. Will be appended to the back.
  void add_filter(Filter *filter);

  /** Add a list of vectors to the back of the filter chain.
   *
   * This may look like:
   *
   * sensor->add_filters({
   *   new RoundFilter(1),
   *   new SlidingWindowMovingAverageFilter(15, 15, 1), // average over last 15 values
   * });
   */
  void add_filters(std::initializer_list<Filter *> filters);

  /// Clear the filters and replace them by filters.
  void set_filters(std::initializer_list<Filter *> filters);

  /// Clear the entire filter chain.
  void clear_filters();
#endif

  /// Getter-syntax for .state.
  float get_state() const { return this->state; }
  /// Get the last state received by publish_state(), before any filters were applied.
  float get_raw_state() const {
#ifdef USE_SENSOR_FILTER
    return this->raw_state_;
#else
    return this->state;  // No filters compiled in, raw == filtered
#endif
  }

  /** Publish a new state to the front-end.
   *
   * The value is passed through the filter chain (when filters are compiled in) before landing in
   * the `state` member and triggering the state callback. The pre-filter value is available via
   * get_raw_state().
   *
   * @param state The state as a floating point number.
   */
  void publish_state(float state);

  // ========== INTERNAL METHODS ==========
  // (In most use cases you won't need these)
  /// Add a callback that will be called every time a filtered value arrives.
  template<typename F> void add_on_state_callback(F &&callback) { this->callback_.add(std::forward<F>(callback)); }
  /// Add a callback that will be called every time the sensor sends a raw value.
  /// When USE_SENSOR_FILTER is not enabled, delegates to the regular callback
  /// since raw state equals filtered state without filter support compiled in.
  template<typename F> void add_on_raw_state_callback(F &&callback) {
#ifdef USE_SENSOR_FILTER
    this->raw_callback_.add(std::forward<F>(callback));
#else
    this->callback_.add(std::forward<F>(callback));
#endif
  }

  /** This member variable stores the last state that has passed through all filters.
   *
   * On startup, when no state is available yet, this is NAN (not-a-number) and the validity
   * can be checked using has_state().
   *
   * This is exposed through a member variable for ease of use in esphome lambdas.
   */
  float state;

  void internal_send_state_to_frontend(float state);

 protected:
#ifdef USE_SENSOR_FILTER
  float raw_state_{NAN};                           ///< The last state passed to publish_state(), before filters.
  LazyCallbackManager<void(float)> raw_callback_;  ///< Storage for raw state callbacks.
#endif
  EntityCallbackManager<void(float)> callback_;  ///< Storage for filtered state callbacks.

#ifdef USE_SENSOR_FILTER
  Filter *filter_list_{nullptr};  ///< Store all active filters.
#endif

  // Group small members together to avoid padding
  int8_t accuracy_decimals_{-1};              ///< Accuracy in decimals (-1 = not set)
  StateClass state_class_{STATE_CLASS_NONE};  ///< State class (STATE_CLASS_NONE = not set)

  // Bit-packed flags for sensor-specific settings
  struct SensorFlags {
    uint8_t has_accuracy_override : 1;
    uint8_t has_state_class_override : 1;
    uint8_t force_update : 1;
    uint8_t reserved : 5;  // Reserved for future use
  } sensor_flags_{};
};

/** Read another sensor as an input, such as the temperature a gas sensor compensates for.
 *
 * @return The state of `sensor` when it lies in [min, max] (both included); NAN when `sensor` is null, its
 *         state is NAN (as it is before the first publish) or its state is out of range.
 *         The caller decides whether to skip or fall back, and what to log.
 */
inline float source_value(const Sensor *sensor, float min, float max) {
  if (sensor == nullptr)
    return NAN;
  const float value = sensor->state;
  // isnan first: callers test the result with isnan, and the compiler can reuse this check
  if (std::isnan(value) || value < min || value > max)
    return NAN;
  return value;
}

}  // namespace esphome::sensor
