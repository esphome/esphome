#pragma once

// Shared base for the Hi-Link 60 GHz radars that speak the TinyFrame serial protocol: the LD6002B and
// the LD6004. The LD6001A uses AT commands and another report format and is a separate component.
#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/ld600x/ld600x_frame.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/sensor/sensor_with_dedup.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

#include <array>
#include <cmath>

namespace esphome::ld600x {

static constexpr uint8_t AREA_COUNT = 4;
// Interference areas own ids 0..AREA_COUNT-1 and detection areas the next four, so
// this is the whole id space TYPE_SET_AREA accepts.
static constexpr uint8_t AREA_ID_COUNT = AREA_COUNT * LD600X_AREA_KINDS;
static constexpr uint16_t DEFAULT_MAX_DATA_LEN = 1024;
static constexpr uint16_t DEFAULT_MAX_DATA_LEN_POINT_CLOUD = 4096;
// Largest protocol payload is TYPE_SET_AREA: int32 area id + 6 floats = 28 bytes.
static constexpr size_t CMD_MAX_DATA_LEN = 28;

static constexpr uint8_t LD600X_MODEL_KIND_BASE = 0x80;

enum AreaKind : uint8_t { AREA_KIND_INTERFERENCE, AREA_KIND_DETECTION, AREA_KIND_DWELL };
enum AreaAxis : uint8_t {
  AREA_AXIS_X_MIN,
  AREA_AXIS_X_MAX,
  AREA_AXIS_Y_MIN,
  AREA_AXIS_Y_MAX,
  AREA_AXIS_Z_MIN,
  AREA_AXIS_Z_MAX,
  AREA_AXIS_COUNT,
};

enum ButtonType : uint8_t {
  BUTTON_APPLY_AREA,
  BUTTON_AUTO_INTERFERENCE,
  BUTTON_GET_AREAS,
  BUTTON_CLEAR_INTERFERENCE,
  BUTTON_RESET_DETECTION_AREA,
  BUTTON_GET_DELAY,
  BUTTON_GET_SENSITIVITY,
  BUTTON_GET_TRIGGER_SPEED,
  BUTTON_GET_Z_RANGE,
  BUTTON_GET_INSTALLATION,
  BUTTON_GET_LOW_POWER_MODE,
  BUTTON_GET_LOW_POWER_SLEEP_TIME,
  BUTTON_RESET_UNATTENDED,
};

#ifdef USE_SENSOR
struct TargetSensors {
  sensor::Sensor *x{nullptr};
  sensor::Sensor *y{nullptr};
  sensor::Sensor *z{nullptr};
  sensor::Sensor *dop_idx{nullptr};
  // A cluster id names a person, so like the counts it is published on change, not per frame.
  sensor::SensorWithDedup<int32_t> cluster_id;
};

// Indexed by AreaAxis.
using AreaSensors = std::array<sensor::Sensor *, AREA_AXIS_COUNT>;
#endif

// Index of one area in the tables that hold every area of every kind.
static constexpr uint8_t area_index(uint8_t kind, uint8_t area) { return kind * AREA_COUNT + area; }

struct AreaConfig {
  float x_min{NAN};
  float x_max{NAN};
  float y_min{NAN};
  float y_max{NAN};
  float z_min{NAN};
  float z_max{NAN};
};

struct VersionPref {
  char value[20];
};

class LD600XComponent : public Component, public uart::UARTDevice {
 public:
  // The tag comes from LOG_STR, so it stays in flash on ESP8266 like an ESPHOME_LOG_TAG. It keeps the
  // model's own name on every log line, so a logger `logs:` filter on `ld6002b` keeps working.
  explicit LD600XComponent(const LogString *log_tag) : log_tag_(LOG_STR_ARG(log_tag)) {}

  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_frame_buffer(uint8_t *buffer, uint16_t capacity) { this->parser_.init(buffer, capacity); }

#ifdef USE_SENSOR
  SUB_SENSOR_WITH_DEDUP(target_count, uint32_t)
  SUB_SENSOR_WITH_DEDUP(point_count, uint32_t)

  void set_target_x_sensor(uint8_t target, sensor::Sensor *sensor) {
    if (target >= LD600X_MAX_TARGETS)
      return;
    this->targets_[target].x = sensor;
  }
  void set_target_y_sensor(uint8_t target, sensor::Sensor *sensor) {
    if (target >= LD600X_MAX_TARGETS)
      return;
    this->targets_[target].y = sensor;
  }
  void set_target_z_sensor(uint8_t target, sensor::Sensor *sensor) {
    if (target >= LD600X_MAX_TARGETS)
      return;
    this->targets_[target].z = sensor;
  }
  void set_target_doppler_index_sensor(uint8_t target, sensor::Sensor *sensor) {
    if (target >= LD600X_MAX_TARGETS)
      return;
    this->targets_[target].dop_idx = sensor;
  }
  void set_target_cluster_id_sensor(uint8_t target, sensor::Sensor *sensor) {
    if (target >= LD600X_MAX_TARGETS)
      return;
    this->targets_[target].cluster_id.set_sensor(sensor);
  }
  void set_area_sensor(uint8_t kind, uint8_t area, uint8_t axis, sensor::Sensor *sensor) {
    if (kind < LD600X_AREA_KINDS && area < AREA_COUNT && axis < AREA_AXIS_COUNT)
      this->areas_[area_index(kind, area)][axis] = sensor;
  }
#endif

#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(target)
  void set_target_presence_binary_sensor(uint8_t target, binary_sensor::BinarySensor *sensor) {
    if (target >= LD600X_MAX_TARGETS)
      return;
    this->target_presence_[target] = sensor;
  }
  void set_area_presence_binary_sensor(uint8_t area, binary_sensor::BinarySensor *sensor) {
    if (area >= AREA_COUNT)
      return;
    this->area_presence_[area] = sensor;
  }
#endif

#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(work_mode)
  SUB_TEXT_SENSOR(ota_version)
#endif

#ifdef USE_NUMBER
  SUB_NUMBER(hold_delay)
  SUB_NUMBER(z_min)
  SUB_NUMBER(z_max)
  SUB_NUMBER(low_power_sleep_time)

  SUB_NUMBER(area_x_min)
  SUB_NUMBER(area_x_max)
  SUB_NUMBER(area_y_min)
  SUB_NUMBER(area_y_max)
  SUB_NUMBER(area_z_min)
  SUB_NUMBER(area_z_max)
#endif

#ifdef USE_SELECT
  SUB_SELECT(sensitivity)
  SUB_SELECT(trigger_speed)
  SUB_SELECT(installation_mode)
  SUB_SELECT(area_id)
#endif

#ifdef USE_SWITCH
  SUB_SWITCH(point_cloud)
  SUB_SWITCH(target_display)
#endif

  // Each setter picks its setting by entity pointer, so the entities share one generated class. A model
  // with its own entities handles those first and passes the rest down.
#ifdef USE_NUMBER
  // Returns false when the value was rejected or its command not queued, so the number keeps its old value.
  virtual bool set_number_value(number::Number *entity, float value);
#endif
#ifdef USE_SELECT
  // Returns false when the command was not queued, so the select keeps its old option.
  virtual bool set_select_value(select::Select *entity, size_t index);
#endif
#ifdef USE_SWITCH
  // Returns false when the command was not queued, so the switch keeps its old state.
  virtual bool set_switch_state(switch_::Switch *entity, bool state);
#endif
#ifdef USE_BUTTON
  virtual void press_button(uint8_t kind);
#endif

 protected:
  virtual bool handle_model_report(uint16_t type, const uint8_t *data, uint16_t len) { return false; }
  // Whether one of the model's own entities reads the target stream, so boot switches it on.
  virtual bool model_wants_target_stream() const { return false; }
  // Called after every target or area presence report and whenever target presence is cleared.
  virtual void on_presence_update() {}
  // Lets the model hold a frame back (for example to wake the module first) and write it later with
  // write_frame_(). Returns true when it took the frame.
  virtual bool defer_frame_write(uint16_t type, const uint8_t *data, uint8_t len, bool track) { return false; }
  virtual void setup_model() {}
  virtual void dump_model_config() {}

  const char *log_tag_;

  struct PendingCommand {
    uint16_t type{0};
    uint8_t len{0};
    std::array<uint8_t, CMD_MAX_DATA_LEN> data{};
  };

  void handle_frame_(uint16_t type, const uint8_t *data, uint16_t len);
  void handle_target_report_(const uint8_t *data, uint16_t len);
  void handle_point_cloud_(const uint8_t *data, uint16_t len);
  void handle_area_presence_(const uint8_t *data, uint16_t len);
  void handle_area_report_(uint8_t kind, const uint8_t *data, uint16_t len);
  void handle_delay_report_(const uint8_t *data, uint16_t len);
  void handle_sensitivity_report_(const uint8_t *data, uint16_t len);
  void handle_trigger_speed_report_(const uint8_t *data, uint16_t len);
  void handle_z_range_report_(const uint8_t *data, uint16_t len);
  void handle_installation_report_(const uint8_t *data, uint16_t len);
  void handle_low_power_sleep_report_(const uint8_t *data, uint16_t len);
  void handle_version_report_(const uint8_t *data, uint16_t len);
  // Drops every target-derived reading and the slot table they are indexed by.
  void clear_target_state_();
  void clear_area_presence_();
  void restore_deferred_edits_();
  void publish_area_numbers_();
#ifdef USE_SENSOR
  void clear_target_slot_(uint8_t index);
#endif
#ifdef USE_NUMBER
  void publish_number_clamped_(number::Number *number, float value);
#endif
  void update_area_numbers_(const AreaConfig &area);
  void update_area_numbers_for_id_(uint8_t area_id);
  bool queue_area_config_(uint8_t area_id, const AreaConfig &desired);
  void try_apply_pending_area_(uint8_t reported_kind);
  void init_area_id_pref_();
  void save_area_id_pref_(uint8_t value);
  void init_version_pref_();
  void save_version_pref_(const char *value);

  // Returns whether the command was queued: it is dropped, with a log line, when
  // the payload is too long or the ring is full.
  bool queue_command_(uint16_t type, const uint8_t *data, uint8_t len);
  void process_command_queue_();
  void send_command_(uint16_t type, const uint8_t *data, uint8_t len);
  void send_command_internal_(uint16_t type, const uint8_t *data, uint8_t len, bool track);
  void write_frame_(uint16_t type, const uint8_t *data, uint8_t len, bool track);
  // Returns whether the command reached the queue; see queue_command_.
  bool send_control_command_(uint32_t command);
  // Writes the candidate range; the caller stores it only on true. Returns false when it was not
  // queued: crossed bounds or a full queue. A bound held until the other one is known counts as accepted.
  bool send_z_range_(float z_min, float z_max);
#ifdef USE_NUMBER
  // Writes a whole-number setting as a uint32; returns false for a fractional value or a full queue.
  bool queue_u32_setting_(uint16_t type, float value);
#endif
  void apply_area_config_();

#ifdef USE_SENSOR
  std::array<TargetSensors, LD600X_MAX_TARGETS> targets_{};
  std::array<AreaSensors, AREA_COUNT * LD600X_AREA_KINDS> areas_{};
#endif
#ifdef USE_BINARY_SENSOR
  std::array<binary_sensor::BinarySensor *, LD600X_MAX_TARGETS> target_presence_{};
  std::array<binary_sensor::BinarySensor *, AREA_COUNT> area_presence_{};
#endif
#ifdef USE_LD600X_VERSION_PREFERENCES
  ESPPreferenceObject version_pref_{};
  bool version_pref_initialized_{false};
#endif
#ifdef USE_LD600X_AREA_ID_PREFERENCES
  ESPPreferenceObject area_id_pref_{};
  bool area_id_pref_initialized_{false};
#endif

  FrameParser parser_;
  uint16_t next_frame_id_{0};

  // Sized for the two bursts that reach it, both counted as what is still queued
  // once the first command is dequeued: boot leaves 11 with every platform
  // configured, and pressing all fourteen buttons before an ack lands leaves 15.
  // Neither overflowed 16, but one free slot is not headroom, and overflowing is a
  // dropped command with only a log line to show for it.  Costs 256 bytes more per
  // configured instance, and this component is MULTI_CONF.
  static constexpr uint8_t CMD_QUEUE_SIZE = 24;
  static constexpr uint32_t CMD_ACK_TIMEOUT_MS = 300;
  // A sleeping module consumes the first frame to wake and answers only the one after it.
  static constexpr uint32_t CMD_FIRST_ACK_TIMEOUT_MS = 600;
  // How long the module stays awake after any frame, and so still answers the next one.
  static constexpr uint32_t MODULE_AWAKE_MS = 10000;
  static constexpr uint8_t CMD_MAX_RETRIES = 3;
  // Free for one keyed timer of the model's own.
  static constexpr uint32_t MODEL_TIMEOUT_ID = 0;
  // Keyed so a burst of writes collapses to one read once they settle, rather than
  // one read per write.
  static constexpr uint32_t AREA_REFRESH_TIMEOUT_ID = 1;
  // A reply cannot trail the frame that earned it for longer than this; the field worst case is ~726ms.
  static constexpr uint32_t STALE_ACK_MAX_AGE_MS = 1000;

  StaticRingBuffer<PendingCommand, CMD_QUEUE_SIZE> cmd_queue_;
  bool command_active_{false};
  bool command_sent_{false};
  PendingCommand active_command_{};
  uint8_t retries_left_{0};
  uint32_t last_send_ms_{0};
  // Last frame seen in either direction; any traffic keeps the module awake.
  uint32_t last_traffic_ms_{0};
  // Frames transmitted for the command in flight, including retries; drives the retry budget.
  uint8_t attempts_sent_{0};
  // Subset of those the module can actually answer: a frame that woke it is consumed, not replied to.
  uint8_t acks_expected_{0};
  // ACKs still owed for superseded attempts; they carry no id, only their arrival order.
  uint16_t stale_ack_type_{0};
  uint8_t stale_ack_count_{0};
  // When that debt was booked, so a debt no reply can still settle expires instead of eating a live ACK.
  uint32_t stale_ack_ms_{0};
  // Bumped whenever the active command changes, so a deferred send can tell it was retired.
  uint8_t send_generation_{0};

  float z_min_{NAN};
  float z_max_{NAN};
  float area_x_min_{NAN};
  float area_x_max_{NAN};
  float area_y_min_{NAN};
  float area_y_max_{NAN};
  float area_z_min_{NAN};
  float area_z_max_{NAN};
  // What the user has typed and not yet applied; NaN per axis means "nothing of
  // mine here, take the module's value".  Same sentinel shape as
  // pending_area_updates_.  Exactly two things empty it: the area_id select moving
  // to another area, and an apply that was accepted.  A write the bounds guard
  // refused leaves it alone, and a deferred apply that had to be dropped hands its
  // staged values back here -- but only while the user is still on the area they
  // were staged for.  Either way the values stay the user's to fix.
  AreaConfig area_edits_{};
  std::array<AreaConfig, AREA_COUNT * LD600X_AREA_KINDS> area_values_{};
  uint8_t area_id_{0xFF};
  bool area_id_set_{false};

  // Which person owns each target_N slot, so a slot survives the module re-sorting its array.
  std::array<int32_t, LD600X_MAX_TARGETS> slot_cluster_{};
  std::array<bool, LD600X_MAX_TARGETS> slot_occupied_{};

  bool target_presence_any_{false};
  // What the switches and setup asked the module for, which is not the same as
  // what it is doing yet: a stream keeps sending until it acts on the command.
  // The report handlers read these and drop anything a stopped stream still emits.
  bool target_display_enabled_{false};
  bool point_cloud_enabled_{false};
  bool area_presence_any_{false};
  bool area_write_in_flight_{false};
  bool deferred_apply_pending_{false};
  uint8_t pending_area_id_{0xFF};
  AreaConfig pending_area_updates_{};

#ifdef USE_SENSOR
  std::array<bool, LD600X_MAX_TARGETS> last_target_presence_{};  // one-shot NAN clear for target sensors
#endif
};

}  // namespace esphome::ld600x
