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
#include <memory>

namespace esphome::sensor {

class Sensor;

void log_sensor(const char *tag, const char *prefix, const char *type, Sensor *obj);

#define LOG_SENSOR(prefix, type, obj) log_sensor(TAG, prefix, LOG_STR_LITERAL(type), obj)

#define SUB_SENSOR(name) \
 protected: \
  sensor::Sensor *name##_sensor_{nullptr}; \
\
 public: \
  ESPHOME_SUB_SENSOR_SETTER_(name)
#define ESPHOME_SUB_SENSOR_SETTER_(name) \
  void set_##name##_sensor(sensor::Sensor *sensor) { this->name##_sensor_ = sensor; }

/// Log the count sensors of a SUB_SENSORS() run; used by its dump method. count must be at least 1.
#ifdef USE_ESP8266
/// labels is one flash string with a NUL after each label.
void log_sub_sensors(const char *tag, const char *labels, Sensor *const *sensors, size_t count);
#else
/// One label pointer per sensor, so each label can share storage with an identical string.
void log_sub_sensors(const char *tag, const char *const *labels, Sensor *const *sensors, size_t count);
#endif

/**
 * Declare a run of sub-sensors, each as SUB_SENSOR(name) would, plus dump_sub_sensors_(TAG), which logs them all
 * with LOG_SENSOR("  ", label, ...) output in one call:
 *
 *   SUB_SENSORS((voltage, "Voltage"),  //
 *               (current, "Current"),  //
 *               (power, "Power"))
 *   ...
 *   this->dump_sub_sensors_(TAG);
 *
 * The named members share storage with the array sub_sensors_ that the dump walks (a GNU anonymous struct in a
 * union, as GCC and Clang allow). Up to 48 entries, one run per class.
 */
#define SUB_SENSORS(...) \
\
 protected: \
  union { \
    struct { \
      ESPHOME_SUB_SENSORS_EACH_(ESPHOME_SUB_SENSORS_MEMBER_, __VA_ARGS__) \
    }; \
    sensor::Sensor *sub_sensors_[ESPHOME_SUB_SENSORS_NARG_(__VA_ARGS__)]{}; \
  }; \
  void dump_sub_sensors_(const char *tag) const { \
    ESPHOME_SUB_SENSORS_LABEL_TABLE_(__VA_ARGS__) \
    sensor::log_sub_sensors(tag, LABELS, this->sub_sensors_, \
                            sizeof(this->sub_sensors_) / sizeof(this->sub_sensors_[0])); \
  } \
\
 public: \
  ESPHOME_SUB_SENSORS_EACH_(ESPHOME_SUB_SENSORS_SETTER_, __VA_ARGS__)

#define ESPHOME_SUB_SENSORS_MEMBER_(name, label) sensor::Sensor *name##_sensor_;
#define ESPHOME_SUB_SENSORS_SETTER_(name, label) ESPHOME_SUB_SENSOR_SETTER_(name)
#ifdef USE_ESP8266
// A PROGMEM array, not PSTR(): PSTR() lands in a mergeable string section, where the linker splits the blob at each
// NUL and merges the pieces with other strings, so the labels after the first would no longer follow each other.
#define ESPHOME_SUB_SENSORS_PACKED_(name, label) label "\0"
#define ESPHOME_SUB_SENSORS_LABEL_TABLE_(...) \
  static const char LABELS[] PROGMEM = ESPHOME_SUB_SENSORS_EACH_(ESPHOME_SUB_SENSORS_PACKED_, __VA_ARGS__);
#else
#define ESPHOME_SUB_SENSORS_LABEL_(name, label) label,
#define ESPHOME_SUB_SENSORS_LABEL_TABLE_(...) \
  static constexpr const char *const LABELS[] = {ESPHOME_SUB_SENSORS_EACH_(ESPHOME_SUB_SENSORS_LABEL_, __VA_ARGS__)};
#endif

// Count the entries and apply m to each; bounded to 48 entries.
#define ESPHOME_SUB_SENSORS_CAT_(a, b) a##b
#define ESPHOME_SUB_SENSORS_XCAT_(a, b) ESPHOME_SUB_SENSORS_CAT_(a, b)
#define ESPHOME_SUB_SENSORS_PICK_(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, _17, _18, \
                                  _19, _20, _21, _22, _23, _24, _25, _26, _27, _28, _29, _30, _31, _32, _33, _34, _35, \
                                  _36, _37, _38, _39, _40, _41, _42, _43, _44, _45, _46, _47, _48, n, ...) \
  n
#define ESPHOME_SUB_SENSORS_NARG_(...) \
  ESPHOME_SUB_SENSORS_PICK_(__VA_ARGS__, 48, 47, 46, 45, 44, 43, 42, 41, 40, 39, 38, 37, 36, 35, 34, 33, 32, 31, 30, \
                            29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, \
                            6, 5, 4, 3, 2, 1)
#define ESPHOME_SUB_SENSORS_EACH_(m, ...) \
  ESPHOME_SUB_SENSORS_XCAT_(ESPHOME_SUB_SENSORS_EACH_, ESPHOME_SUB_SENSORS_NARG_(__VA_ARGS__))(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_1(m, x) m x
#define ESPHOME_SUB_SENSORS_EACH_2(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_1(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_3(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_2(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_4(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_3(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_5(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_4(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_6(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_5(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_7(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_6(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_8(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_7(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_9(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_8(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_10(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_9(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_11(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_10(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_12(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_11(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_13(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_12(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_14(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_13(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_15(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_14(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_16(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_15(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_17(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_16(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_18(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_17(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_19(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_18(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_20(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_19(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_21(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_20(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_22(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_21(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_23(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_22(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_24(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_23(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_25(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_24(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_26(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_25(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_27(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_26(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_28(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_27(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_29(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_28(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_30(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_29(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_31(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_30(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_32(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_31(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_33(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_32(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_34(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_33(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_35(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_34(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_36(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_35(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_37(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_36(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_38(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_37(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_39(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_38(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_40(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_39(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_41(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_40(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_42(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_41(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_43(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_42(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_44(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_43(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_45(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_44(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_46(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_45(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_47(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_46(m, __VA_ARGS__)
#define ESPHOME_SUB_SENSORS_EACH_48(m, x, ...) m x ESPHOME_SUB_SENSORS_EACH_47(m, __VA_ARGS__)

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
