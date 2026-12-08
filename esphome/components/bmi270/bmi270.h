#pragma once

#include "esphome/components/motion/motion_component.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/core/defines.h"
#ifdef USE_BMI270_BMM150
#include "bmm150_aux.h"
#endif
#include <array>

namespace esphome::bmi270 {

static constexpr uint8_t BMI270_REG_CHIP_ID = 0x00;
static constexpr uint8_t BMI270_REG_STATUS = 0x03;
static constexpr uint8_t BMI270_REG_DATA_8 = 0x0C;   // ACC_X LSB
static constexpr uint8_t BMI270_REG_DATA_14 = 0x12;  // GYR_X LSB
static constexpr uint8_t BMI270_REG_INT_STATUS_0 = 0x1C;
static constexpr uint8_t BMI270_REG_INT_STATUS_1 = 0x1D;
static constexpr uint8_t BMI270_REG_SC_OUT_0 = 0x1E;
static constexpr uint8_t BMI270_REG_SC_OUT_1 = 0x1F;
#ifdef USE_BMI270_LEGACY_CONFIG
static constexpr uint8_t BMI270_REG_ORIENT_ACT = 0x20;
#endif
#ifdef USE_BMI270_NON_LEGACY_CONFIG
static constexpr uint8_t BMI270_REG_WR_GEST_ACT = 0x20;
#endif
static constexpr uint8_t BMI270_REG_INTERNAL_STATUS = 0x21;
static constexpr uint8_t BMI270_REG_TEMP_0 = 0x22;
static constexpr uint8_t BMI270_REG_TEMP_MSB = 0x23;

static constexpr uint8_t BMI270_REG_PWR_CONF = 0x7C;
static constexpr uint8_t BMI270_REG_PWR_CTRL = 0x7D;
static constexpr uint8_t BMI270_REG_INIT_CTRL = 0x59;
static constexpr uint8_t BMI270_REG_INIT_DATA = 0x5E;
static constexpr uint8_t BMI270_REG_INIT_ADDR_0 = 0x5B;
static constexpr uint8_t BMI270_REG_ACC_CONF = 0x40;
static constexpr uint8_t BMI270_REG_ACC_RANGE = 0x41;
static constexpr uint8_t BMI270_REG_GYR_CONF = 0x42;
static constexpr uint8_t BMI270_REG_GYR_RANGE = 0x43;

static constexpr uint8_t BMI270_REG_INT1_IO_CTRL = 0x53;
static constexpr uint8_t BMI270_REG_INT2_IO_CTRL = 0x54;
static constexpr uint8_t BMI270_REG_INT_LATCH = 0x55;
static constexpr uint8_t BMI270_REG_INT1_MAP_FEAT = 0x56;
static constexpr uint8_t BMI270_REG_INT2_MAP_FEAT = 0x57;
static constexpr uint8_t BMI270_REG_INT_MAP_DATA = 0x58;

static constexpr uint8_t BMI270_REG_IF_CONF = 0x6B;
static constexpr uint8_t BMI270_REG_CMD = 0x7E;

//  Auxiliary (secondary I2C master) interface registers.
//  Used to optionally drive a BMM150 magnetometer wired to the BMI270's AUX pins
//  instead of the main I2C bus - the BMM150 has no address of its own on that bus.
static constexpr uint8_t BMI270_REG_AUX_X_LSB = 0x04;  // start of aux data: X,Y,Z,R (8 bytes)
static constexpr uint8_t BMI270_REG_AUX_DEV_ID = 0x4B;
static constexpr uint8_t BMI270_REG_AUX_IF_CONF = 0x4C;
static constexpr uint8_t BMI270_REG_AUX_RD_ADDR = 0x4D;
static constexpr uint8_t BMI270_REG_AUX_WR_ADDR = 0x4E;
static constexpr uint8_t BMI270_REG_AUX_WR_DATA = 0x4F;

// Advanced features registers
static constexpr uint8_t BMI270_REG_FEAT_PAGE = 0x2F;
static constexpr uint8_t BMI270_REG_FEATURES = 0x30;

#ifdef USE_BMI270_LEGACY_CONFIG
// Page 1
static constexpr uint8_t BMI270_LEGACY_PAGE_ANYMO = 0x01;
static constexpr uint8_t BMI270_LEGACY_REG_ANYMO_1 = 0x36;
static constexpr uint8_t BMI270_LEGACY_REG_ANYMO_2 = 0x38;
static constexpr uint8_t BMI270_LEGACY_PAGE_NOMO = 0x01;
static constexpr uint8_t BMI270_LEGACY_REG_NOMO_1 = 0x3A;
static constexpr uint8_t BMI270_LEGACY_REG_NOMO_2 = 0x3C;
// Page 3
static constexpr uint8_t BMI270_LEGACY_PAGE_SIGMO = 0x03;
static constexpr uint8_t BMI270_LEGACY_REG_SIGMO_1 = 0x34;
static constexpr uint8_t BMI270_LEGACY_REG_SIGMO_2 = 0x3E;
// Page 5
static constexpr uint8_t BMI270_PAGE_TAP_1_4 = 0x05;
static constexpr uint8_t BMI270_REG_TAP_1 = 0x30;
static constexpr uint8_t BMI270_REG_TAP_2 = 0x34;
static constexpr uint8_t BMI270_REG_TAP_3 = 0x36;
static constexpr uint8_t BMI270_REG_TAP_4 = 0x3E;
// Page 6
static constexpr uint8_t BMI270_PAGE_TAP_5_6 = 0x06;
static constexpr uint8_t BMI270_REG_TAP_5 = 0x30;
static constexpr uint8_t BMI270_REG_TAP_6 = 0x34;
#endif
#ifdef USE_BMI270_NON_LEGACY_CONFIG
// Page 1
static constexpr uint8_t BMI270_NON_LEGACY_PAGE_ANYMO = 0x01;
static constexpr uint8_t BMI270_NON_LEGACY_REG_ANYMO_1 = 0x3C;
static constexpr uint8_t BMI270_NON_LEGACY_REG_ANYMO_2 = 0x3E;
// Page 2
static constexpr uint8_t BMI270_NON_LEGACY_PAGE_NOMO = 0x02;
static constexpr uint8_t BMI270_NON_LEGACY_REG_NOMO_1 = 0x30;
static constexpr uint8_t BMI270_NON_LEGACY_REG_NOMO_2 = 0x32;
static constexpr uint8_t BMI270_NON_LEGACY_PAGE_SIGMO = 0x02;
static constexpr uint8_t BMI270_NON_LEGACY_REG_SIGMO_1 = 0x34;
static constexpr uint8_t BMI270_NON_LEGACY_REG_SIGMO_2 = 0x3E;
#endif

// Register values and bitfields
static constexpr uint8_t BMI270_CHIP_ID_VALUE = 0x24;
static constexpr uint8_t BMI270_CMD_SOFT_RESET = 0xB6;
static constexpr uint8_t BMI270_PWR_CONF_ADV_POWER_SAVE = 0x01;
static constexpr uint8_t BMI270_PWR_CONF_ADV_POWER_SAVE_OFF = 0x00;
static constexpr uint8_t BMI270_PWR_CONF_FIFO_SELF_WAKEUP = 0x02;
static constexpr uint8_t BMI270_INIT_CTRL_LOAD_START = 0x00;
static constexpr uint8_t BMI270_INIT_CTRL_LOAD_DONE = 0x01;
static constexpr uint8_t BMI270_INTERNAL_STATUS_MASK = 0x0F;
static constexpr uint8_t BMI270_INTERNAL_STATUS_INIT_OK = 0x01;
static constexpr uint8_t BMI270_CONF_BWP_NORMAL = 0x02;  // filter bandwidth, bits 5:4
static constexpr uint8_t BMI270_CONF_BWP_SHIFT = 4;
static constexpr uint8_t BMI270_ACC_CONF_PERF_MODE = 0x80;
static constexpr uint8_t BMI270_GYR_CONF_NOISE_PERF = 0x40;
static constexpr uint8_t BMI270_GYR_CONF_FILTER_PERF = 0x80;
static constexpr uint8_t BMI270_STATUS_AUX_BUSY = 0x04;
static constexpr uint8_t BMI270_IF_CONF_AUX_IF_EN = 0x20;
static constexpr uint8_t BMI270_PWR_CTRL_AUX_EN = 0x01;
static constexpr uint8_t BMI270_PWR_CTRL_ACC_EN = 0x02;
static constexpr uint8_t BMI270_PWR_CTRL_GYR_EN = 0x04;
static constexpr uint8_t BMI270_PWR_CTRL_TEMP_EN = 0x08;
static constexpr uint8_t BMI270_PWR_CTRL_IMU =
    BMI270_PWR_CTRL_ACC_EN | BMI270_PWR_CTRL_GYR_EN | BMI270_PWR_CTRL_TEMP_EN;
static constexpr uint8_t BMI270_AUX_IF_CONF_MANUAL_EN = 0x80;
static constexpr uint8_t BMI270_AUX_IF_CONF_FCU_WRITE_EN = 0x40;
static constexpr uint8_t BMI270_AUX_IF_CONF_MAN_RD_BURST_8 = 0x0C;  // bits 3:2 = 3
static constexpr uint8_t BMI270_AUX_IF_CONF_RD_BURST_8 = 0x03;      // bits 1:0 = 3
// Any motion values
static constexpr uint16_t BMI270_ANYMO_1_AXIS_X = 0x1 << 13;
static constexpr uint16_t BMI270_ANYMO_1_AXIS_Y = 0x1 << 14;
static constexpr uint16_t BMI270_ANYMO_1_AXIS_Z = 0x1 << 15;
static constexpr uint16_t BMI270_ANYMO_1_ALL_AXES =
    BMI270_ANYMO_1_AXIS_X | BMI270_ANYMO_1_AXIS_Y | BMI270_ANYMO_1_AXIS_Z;
static constexpr uint16_t BMI270_ANYMO_2_EN = 0x1 << 15;
// No motion values
static constexpr uint16_t BMI270_NOMO_1_AXIS_X = 0x1 << 13;
static constexpr uint16_t BMI270_NOMO_1_AXIS_Y = 0x1 << 14;
static constexpr uint16_t BMI270_NOMO_1_AXIS_Z = 0x1 << 15;
static constexpr uint16_t BMI270_NOMO_1_ALL_AXES = BMI270_NOMO_1_AXIS_X | BMI270_NOMO_1_AXIS_Y | BMI270_NOMO_1_AXIS_Z;
static constexpr uint16_t BMI270_NOMO_2_EN = 0x1 << 15;
// Significant motion values
static constexpr uint16_t BMI270_SIGMO_2_EN = 0x1;
// Interrupts
static constexpr uint8_t BMI270_INT_IO_CTRL_ACTIVE_LOW = 0x0 << 1;
static constexpr uint8_t BMI270_INT_IO_CTRL_ACTIVE_HIGH = 0x1 << 1;
static constexpr uint8_t BMI270_INT_IO_CTRL_PUSH_PULL = 0x0 << 2;
static constexpr uint8_t BMI270_INT_IO_CTRL_OPEN_DRAIN = 0x1 << 2;
static constexpr uint8_t BMI270_INT_IO_CTRL_OUTPUT_EN = 0x1 << 3;
static constexpr uint8_t BMI270_INT_IO_CTRL_INPUT_EN = 0x1 << 4;

// AUX_X_LSB..AUX_R_MSB (8 bytes) sit directly before the accel data, so one burst can read both.
static constexpr uint8_t BMI270_AUX_DATA_LEN = 8;
static_assert(BMI270_REG_AUX_X_LSB + BMI270_AUX_DATA_LEN == BMI270_REG_DATA_8, "aux data must precede accel data");

enum BMI270AccelRange : uint8_t {
  BMI270_ACCEL_RANGE_2G = 0x00,
  BMI270_ACCEL_RANGE_4G = 0x01,
  BMI270_ACCEL_RANGE_8G = 0x02,
  BMI270_ACCEL_RANGE_16G = 0x03,
};

enum BMI270AccelODR : uint8_t {
  BMI270_ACCEL_ODR_12_5 = 0x05,
  BMI270_ACCEL_ODR_25 = 0x06,
  BMI270_ACCEL_ODR_50 = 0x07,
  BMI270_ACCEL_ODR_100 = 0x08,
  BMI270_ACCEL_ODR_200 = 0x09,
  BMI270_ACCEL_ODR_400 = 0x0A,
  BMI270_ACCEL_ODR_800 = 0x0B,
  BMI270_ACCEL_ODR_1600 = 0x0C,
};

enum BMI270GyroRange : uint8_t {
  BMI270_GYRO_RANGE_2000 = 0x00,
  BMI270_GYRO_RANGE_1000 = 0x01,
  BMI270_GYRO_RANGE_500 = 0x02,
  BMI270_GYRO_RANGE_250 = 0x03,
  BMI270_GYRO_RANGE_125 = 0x04,
};

enum BMI270GyroODR : uint8_t {
  BMI270_GYRO_ODR_25 = 0x06,
  BMI270_GYRO_ODR_50 = 0x07,
  BMI270_GYRO_ODR_100 = 0x08,
  BMI270_GYRO_ODR_200 = 0x09,
  BMI270_GYRO_ODR_400 = 0x0A,
  BMI270_GYRO_ODR_800 = 0x0B,
  BMI270_GYRO_ODR_1600 = 0x0C,
  BMI270_GYRO_ODR_3200 = 0x0D,
};

#ifdef USE_BMI270_BMM150
// What is wired to this instance's auxiliary (secondary I2C master) interface; another
// instance in the same build may have nothing attached.
enum BMI270AuxDevice : uint8_t {
  BMI270_AUX_DEVICE_NONE = 0,
  BMI270_AUX_DEVICE_BMM150 = 1,
};
#endif

#ifdef USE_BMI270_LEGACY_CONFIG
// Tap axes options
enum BMI270TapAxes : uint8_t {
  BMI270_TAP_AXIS_X = 0x00,
  BMI270_TAP_AXIS_Y = 0x01,
  BMI270_TAP_AXIS_Z = 0x02,
};
#endif

// Interrupts options
enum BMI270Interrupts : uint8_t {
  BMI270_INTERRUPT_NONE = 0,  // The default value of a std::array entry is 0
  BMI270_INTERRUPT_SIGNIFICANT_MOTION,
  BMI270_INTERRUPT_STEP_COUNTER,
  BMI270_INTERRUPT_NO_MOTION,
  BMI270_INTERRUPT_ANY_MOTION,
#ifdef USE_BMI270_LEGACY_CONFIG
  BMI270_INTERRUPT_HIGH_LOW_G,
  BMI270_INTERRUPT_TAP,
  BMI270_INTERRUPT_FLAT,
  BMI270_INTERRUPT_ORIENTATION,
#endif
#ifdef USE_BMI270_NON_LEGACY_CONFIG
  BMI270_INTERRUPT_STEP_ACTIVITY,
  BMI270_INTERRUPT_WRIST_WEAR,
  BMI270_INTERRUPT_WRIST_GESTURE,
#endif
};

enum BMI270PinLevels : uint8_t {
  BMI270_PIN_LEVEL_ACTIVE_LOW = esphome::bmi270::BMI270_INT_IO_CTRL_ACTIVE_LOW,
  BMI270_PIN_LEVEL_ACTIVE_HIGH = esphome::bmi270::BMI270_INT_IO_CTRL_ACTIVE_HIGH,
};
enum BMI270PinOutputModes : uint8_t {
  BMI270_PIN_OUTPUT_MODE_PUSH_PULL = esphome::bmi270::BMI270_INT_IO_CTRL_PUSH_PULL,
  BMI270_PIN_OUTPUT_MODE_OPEN_DRAIN = esphome::bmi270::BMI270_INT_IO_CTRL_OPEN_DRAIN,
};

class BMI270Component final : public motion::MotionComponent, public i2c::I2CDevice {
 public:
  void setup() override;
  void dump_config() override;

  void set_accel_range(BMI270AccelRange r) { this->accel_range_ = r; }
  void set_accel_odr(BMI270AccelODR o) { this->accel_odr_ = o; }
  void set_gyro_range(BMI270GyroRange r) { this->gyro_range_ = r; }
  void set_gyro_odr(BMI270GyroODR o) { this->gyro_odr_ = o; }
  void set_use_legacy_config(bool l) { this->use_legacy_config_ = l; };
  void set_power_save_enabled(bool p) { this->power_save_enabled_ = p; };
  void set_fifo_self_wakeup(bool w) { this->fifo_self_wakeup_ = w; };
  void set_any_motion_duration(uint32_t d);
  void set_any_motion_threshold(uint16_t t);
  void set_no_motion_duration(uint32_t d);
  void set_no_motion_threshold(uint16_t t);
  void set_significant_motion_duration(uint32_t d);
#ifdef USE_BMI270_LEGACY_CONFIG
  void set_tap_threshold(uint16_t t);
  void set_max_delay_between_taps(uint32_t d);
  void set_min_delay_between_taps(uint32_t d);
  void set_multi_tap_debounce(bool d) { this->multi_tap_debounce_ = d; }
  void set_tap_axis(BMI270TapAxes a) { this->tap_axis_ = a; }
#endif
  void set_pins_interrupts(std::array<BMI270Interrupts, 11> pin1_ints, std::array<BMI270Interrupts, 11> pin2_ints);
  void set_pin1_level(BMI270PinLevels l) { this->pin1_level_ = l; }
  void set_pin1_output_mode(BMI270PinOutputModes m) { this->pin1_output_mode_ = m; }
  void set_pin1_output_enabled(bool o) { this->pin1_output_enabled_ = o; }
  void set_pin1_input_enabled(bool i) { this->pin1_input_enabled_ = i; }
  void set_pin2_level(BMI270PinLevels l) { this->pin2_level_ = l; }
  void set_pin2_output_mode(BMI270PinOutputModes m) { this->pin2_output_mode_ = m; }
  void set_pin2_output_enabled(bool o) { this->pin2_output_enabled_ = o; }
  void set_pin2_input_enabled(bool i) { this->pin2_input_enabled_ = i; }

#ifdef USE_BMI270_BMM150
  void set_aux_device(BMI270AuxDevice device) { this->aux_device_ = device; }
  void set_aux_device_address(uint8_t address) { this->aux_device_address_ = address; }
  HUB_PUBLISHER(magnetometer, const bmm150::BMM150Data &)
#endif

  template<typename F> void add_any_motion_listener(F &&cb) { this->any_motion_callback_.add(std::forward<F>(cb)); }
  template<typename F> void add_no_motion_listener(F &&cb) { this->no_motion_callback_.add(std::forward<F>(cb)); }
  template<typename F> void add_significant_motion_listener(F &&cb) {
    this->significant_motion_callback_.add(std::forward<F>(cb));
  }
#ifdef USE_BMI270_LEGACY_CONFIG
  template<typename F> void add_single_tap_listener(F &&cb) { this->single_tap_callback_.add(std::forward<F>(cb)); }
  template<typename F> void add_double_tap_listener(F &&cb) { this->double_tap_callback_.add(std::forward<F>(cb)); }
  template<typename F> void add_triple_tap_listener(F &&cb) { this->triple_tap_callback_.add(std::forward<F>(cb)); }
#endif

 protected:
  bool update_data(motion::MotionData &data) override;
  bool load_config_file_();
#ifdef USE_BMI270_BMM150
  // Returns the step that failed, or nullptr once the BMM150 is running
  const LogString *setup_magnetometer_();
  // Polls the aux busy bit, as the aux transaction time depends on the attached device
  bool wait_for_aux_idle_();
  // Manual-mode aux read of 8 bytes starting at `reg` on the aux device
  bool read_aux_block_(uint8_t reg, uint8_t *buf);
  bool write_aux_register_(uint8_t reg, uint8_t value);
#endif
  bool set_features_page(uint8_t page);

  BMI270AccelRange accel_range_{BMI270_ACCEL_RANGE_4G};
  BMI270AccelODR accel_odr_{BMI270_ACCEL_ODR_100};
  BMI270GyroRange gyro_range_{BMI270_GYRO_RANGE_2000};
  BMI270GyroODR gyro_odr_{BMI270_GYRO_ODR_200};
  bool use_legacy_config_{false};
  bool power_save_enabled_{false};
  bool fifo_self_wakeup_{true};
  uint16_t any_motion_duration_{5};
  uint16_t any_motion_threshold_{0xAA};
  uint16_t no_motion_duration_{5};
  uint16_t no_motion_threshold_{0x90};
  uint16_t significant_motion_duration_{250};
#ifdef USE_BMI270_LEGACY_CONFIG
  uint16_t tap_threshold_{9};
  uint16_t max_delay_between_taps_{130};
  uint16_t min_delay_between_taps_{80};
  bool multi_tap_debounce_{false};
  BMI270TapAxes tap_axis_{BMI270_TAP_AXIS_Z};
#endif
  uint8_t pins_interrupts_[2]{0xF, 0x0};
  BMI270PinLevels pin1_level_{BMI270_PIN_LEVEL_ACTIVE_LOW};
  BMI270PinOutputModes pin1_output_mode_{BMI270_PIN_OUTPUT_MODE_PUSH_PULL};
  bool pin1_output_enabled_{false};
  bool pin1_input_enabled_{false};
  BMI270PinLevels pin2_level_{BMI270_PIN_LEVEL_ACTIVE_LOW};
  BMI270PinOutputModes pin2_output_mode_{BMI270_PIN_OUTPUT_MODE_PUSH_PULL};
  bool pin2_output_enabled_{false};
  bool pin2_input_enabled_{false};

#ifdef USE_BMI270_BMM150
  bmm150::BMM150Trim mag_trim_{};
  BMI270AuxDevice aux_device_{BMI270_AUX_DEVICE_NONE};
  uint8_t aux_device_address_{bmm150::BMM150_DEFAULT_I2C_ADDRESS};
  bool magnetometer_ready_{false};
#endif

  LazyCallbackManager<void(bool)> any_motion_callback_{};
  LazyCallbackManager<void(bool)> no_motion_callback_{};
  LazyCallbackManager<void(bool)> significant_motion_callback_{};
#ifdef USE_BMI270_LEGACY_CONFIG
  LazyCallbackManager<void(bool)> single_tap_callback_{};
  LazyCallbackManager<void(bool)> double_tap_callback_{};
  LazyCallbackManager<void(bool)> triple_tap_callback_{};
#endif
};

}  // namespace esphome::bmi270
