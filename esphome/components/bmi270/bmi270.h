#pragma once

#include "esphome/components/motion/motion_component.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/core/defines.h"
#ifdef USE_BMI270_BMM150
#include "bmm150_aux.h"
#endif

namespace esphome::bmi270 {

static constexpr uint8_t BMI270_REG_CHIP_ID = 0x00;
static constexpr uint8_t BMI270_REG_STATUS = 0x03;
static constexpr uint8_t BMI270_REG_DATA_8 = 0x0C;   // ACC_X LSB
static constexpr uint8_t BMI270_REG_DATA_14 = 0x12;  // GYR_X LSB
static constexpr uint8_t BMI270_REG_INT_STATUS_0 = 0x1C;
static constexpr uint8_t BMI270_REG_FEAT_ACT = 0x20;  // ORIENT_ACT in the legacy file, WR_GEST_ACT in the standard one
static constexpr uint8_t BMI270_REG_TEMP_0 = 0x22;
static constexpr uint8_t BMI270_REG_TEMP_MSB = 0x23;

// Accel, gyro, sensor time, events, interrupt status, step counter, feature activity, then temperature: 0x0C to 0x23
static constexpr uint8_t REG_READ_LEN = BMI270_REG_TEMP_MSB - BMI270_REG_DATA_8 + 1;

static constexpr uint8_t BMI270_REG_PWR_CONF = 0x7C;
static constexpr uint8_t BMI270_REG_PWR_CTRL = 0x7D;
static constexpr uint8_t BMI270_REG_INIT_CTRL = 0x59;
static constexpr uint8_t BMI270_REG_INIT_DATA = 0x5E;
static constexpr uint8_t BMI270_REG_INIT_ADDR_0 = 0x5B;
static constexpr uint8_t BMI270_REG_INTERNAL_STATUS = 0x21;
static constexpr uint8_t BMI270_REG_ACC_CONF = 0x40;
static constexpr uint8_t BMI270_REG_ACC_RANGE = 0x41;
static constexpr uint8_t BMI270_REG_GYR_CONF = 0x42;
static constexpr uint8_t BMI270_REG_GYR_RANGE = 0x43;
static constexpr uint8_t BMI270_REG_INT1_IO_CTRL = 0x53;
static constexpr uint8_t BMI270_REG_INT1_MAP_FEAT = 0x56;

// Feature registers are paged through FEAT_PAGE
static constexpr uint8_t BMI270_REG_FEAT_PAGE = 0x2F;

static constexpr uint8_t BMI270_CHIP_ID_VALUE = 0x24;

//  Auxiliary (secondary I2C master) interface registers.
//  Used to optionally drive a BMM150 magnetometer wired to the BMI270's AUX pins
//  instead of the main I2C bus - the BMM150 has no address of its own on that bus.
static constexpr uint8_t BMI270_REG_AUX_X_LSB = 0x04;  // start of aux data: X,Y,Z,R (8 bytes)
static constexpr uint8_t BMI270_REG_AUX_DEV_ID = 0x4B;
static constexpr uint8_t BMI270_REG_AUX_IF_CONF = 0x4C;
static constexpr uint8_t BMI270_REG_AUX_RD_ADDR = 0x4D;
static constexpr uint8_t BMI270_REG_AUX_WR_ADDR = 0x4E;
static constexpr uint8_t BMI270_REG_AUX_WR_DATA = 0x4F;
static constexpr uint8_t BMI270_REG_IF_CONF = 0x6B;
static constexpr uint8_t BMI270_REG_CMD = 0x7E;

// Register values and bitfields
static constexpr uint8_t BMI270_CMD_SOFT_RESET = 0xB6;
static constexpr uint8_t BMI270_PWR_CONF_ADV_POWER_SAVE_OFF = 0x00;
static constexpr uint8_t BMI270_PWR_CONF_ADV_POWER_SAVE = 0x01;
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
static constexpr uint8_t BMI270_AUX_IF_CONF_MANUAL_EN = 0x80;
static constexpr uint8_t BMI270_AUX_IF_CONF_FCU_WRITE_EN = 0x40;
static constexpr uint8_t BMI270_AUX_IF_CONF_MAN_RD_BURST_8 = 0x0C;  // bits 3:2 = 3
static constexpr uint8_t BMI270_AUX_IF_CONF_RD_BURST_8 = 0x03;      // bits 1:0 = 3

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

// Any motion, no motion and significant motion, in the order of BMI270Settings::feature_words
static constexpr uint8_t BMI270_MOTION_FEATURES = 3;

/// Where a config file places a feature: its FEAT_PAGE, then the registers of its two words
struct BMI270FeatureRegs {
  uint8_t page;
  uint8_t word1;
  uint8_t word2;
};

/// One of Bosch's feature config files (PROGMEM) and where it places the motion features;
/// code generation picks it from the features configured
struct BMI270ConfigVariant {
  const uint8_t *file;  // PROGMEM
  uint16_t size;
  BMI270FeatureRegs features[BMI270_MOTION_FEATURES];
};
#ifdef USE_BMI270_STANDARD_CONFIG
extern const BMI270ConfigVariant BMI270_STANDARD_VARIANT;
#endif
#ifdef USE_BMI270_LEGACY_CONFIG
extern const BMI270ConfigVariant BMI270_LEGACY_VARIANT;
#endif

#ifdef USE_BMI270_LEGACY_CONFIG
// Tap detection, in the legacy file only: TAP_1 to TAP_6
static constexpr uint8_t BMI270_TAP_WORDS = 6;
static constexpr uint8_t BMI270_TAP_2 = 1;                // threshold, in steps of 78.125 mg
static constexpr uint8_t BMI270_TAP_6 = 5;                // the axis the chip watches
static constexpr uint16_t BMI270_TAP_THRESHOLD_MAX = 15;  // Bosch's recommended maximum
static constexpr float BMI270_TAP_STEPS_PER_G = 1000.0f / 78.125f;
static constexpr uint8_t BMI270_INT_STATUS_TAP = 0x08;
// ORIENT_ACT bits
static constexpr uint8_t BMI270_SINGLE_TAP = 0x20;
static constexpr uint8_t BMI270_DOUBLE_TAP = 0x40;
static constexpr uint8_t BMI270_TRIPLE_TAP = 0x80;
#endif

/// What setup() writes, worked out by code generation and kept in flash (PROGMEM)
struct BMI270Settings {
  const BMI270ConfigVariant *variant;
  // The two words of each motion feature; a zero second word leaves the feature off
  uint16_t feature_words[BMI270_MOTION_FEATURES][2];
#ifdef USE_BMI270_LEGACY_CONFIG
  // A zero TAP_1 leaves tap detection off
  uint16_t tap_words[BMI270_TAP_WORDS];
#endif
  uint8_t int_map[2];  // INT1_MAP_FEAT, INT2_MAP_FEAT
  uint8_t io_ctrl[2];  // INT1_IO_CTRL, INT2_IO_CTRL
  uint8_t pwr_conf;
};

class BMI270Component final : public motion::MotionComponent, public i2c::I2CDevice {
 public:
  explicit BMI270Component(const BMI270Settings *settings) : settings_(settings) {}
  void setup() override;
  void dump_config() override;

  void set_accel_range(BMI270AccelRange r) { this->accel_range_ = r; }
  void set_accel_odr(BMI270AccelODR o) { this->accel_odr_ = o; }
  void set_gyro_range(BMI270GyroRange r) { this->gyro_range_ = r; }
  void set_gyro_odr(BMI270GyroODR o) { this->gyro_odr_ = o; }
#ifdef USE_BMI270_BMM150
  void set_aux_device(BMI270AuxDevice device) { this->aux_device_ = device; }
  void set_aux_device_address(uint8_t address) { this->aux_device_address_ = address; }
  HUB_PUBLISHER(magnetometer, const bmm150::BMM150Data &)
#endif
#ifdef USE_BMI270_FEATURE_STATUS
  // Called on every update with INT_STATUS_0 and the feature activity register
  HUB_PUBLISHER(feature_status, uint8_t, uint8_t)
#endif
#if defined(USE_MOTION_TAP) && defined(USE_BMI270_LEGACY_CONFIG)
  void set_tap_threshold(float threshold_g) override;
#endif

 protected:
  bool update_data(motion::MotionData &data) override;
  bool load_config_file_(const BMI270ConfigVariant &variant);
  bool setup_features_(const BMI270Settings &settings, const BMI270ConfigVariant &variant);
#if defined(USE_MOTION_TAP) && defined(USE_BMI270_LEGACY_CONFIG)
  void report_taps_(uint8_t activity);
#endif
#ifdef USE_BMI270_BMM150
  // Returns the step that failed, or nullptr once the BMM150 is running
  const LogString *setup_magnetometer_();
  // Polls the aux busy bit, as the aux transaction time depends on the attached device
  bool wait_for_aux_idle_();
  // Manual-mode aux read of 8 bytes starting at `reg` on the aux device
  bool read_aux_block_(uint8_t reg, uint8_t *buf);
  bool write_aux_register_(uint8_t reg, uint8_t value);
#endif

  const BMI270Settings *settings_;
  BMI270AccelRange accel_range_{BMI270_ACCEL_RANGE_4G};
  BMI270AccelODR accel_odr_{BMI270_ACCEL_ODR_100};
  BMI270GyroRange gyro_range_{BMI270_GYRO_RANGE_2000};
  BMI270GyroODR gyro_odr_{BMI270_GYRO_ODR_200};
#ifdef USE_BMI270_BMM150
  bmm150::BMM150Trim mag_trim_{};
  BMI270AuxDevice aux_device_{BMI270_AUX_DEVICE_NONE};
  uint8_t aux_device_address_{bmm150::BMM150_DEFAULT_I2C_ADDRESS};
  bool magnetometer_ready_{false};
#endif
};

}  // namespace esphome::bmi270
