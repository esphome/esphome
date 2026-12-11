#include "bmi270.h"
#include <cstdint>
#include "bmi270_config.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/core/progmem.h"

namespace esphome::bmi270 {

#ifdef USE_BMI270_BMM150
using namespace bmm150;  // NOLINT - sole consumer of the BMM150 aux-device definitions
#endif

#if !defined(USE_BMI270_LEGACY_CONFIG) && !defined(USE_BMI270_NON_LEGACY_CONFIG)
#error "BMI270 requires USE_BMI270_LEGACY_CONFIG or USE_BMI270_NON_LEGACY_CONFIG, or both"
#endif

ESPHOME_LOG_TAG(TAG, "bmi270");

PROGMEM_STRING_TABLE(AccelRangeStrings, "±2g", "±4g", "±8g", "±16g");
PROGMEM_STRING_TABLE(GyroRangeStrings, "±2000°/s", "±1000°/s", "±500°/s", "±250°/s", "±125°/s");

#if defined(USE_ARDUINO) && !defined(USE_ESP32)
static constexpr size_t MAX_I2C_BUFFER_SIZE = 32;
#else
static constexpr size_t MAX_I2C_BUFFER_SIZE = 256;
#endif

bool BMI270Component::load_config_file_() {
  // The config port is only reachable with advanced power save off
  if (!this->write_byte(BMI270_REG_PWR_CONF, BMI270_PWR_CONF_ADV_POWER_SAVE_OFF))
    return false;
  delay(1);
  if (!this->write_byte(BMI270_REG_INIT_CTRL, BMI270_INIT_CTRL_LOAD_START))
    return false;

  const uint8_t *BMI270_CONFIG_FILE = nullptr;
  size_t cfg_len = 0;
  if (this->use_legacy_config_) {
#ifdef USE_BMI270_LEGACY_CONFIG
    BMI270_CONFIG_FILE = BMI270_LEGACY_CONFIG_FILE;
    cfg_len = sizeof(BMI270_LEGACY_CONFIG_FILE);
#endif
  } else {
#ifdef USE_BMI270_NON_LEGACY_CONFIG
    BMI270_CONFIG_FILE = BMI270_NON_LEGACY_CONFIG_FILE;
    cfg_len = sizeof(BMI270_NON_LEGACY_CONFIG_FILE);
#endif
  }
  if (!BMI270_CONFIG_FILE) {
    ESP_LOGE(TAG, "No BMI270 config file selected");
    return false;
  }

  // The register byte goes first, so each burst is copied once and sent with write()
  uint8_t buf[1 + MAX_I2C_BUFFER_SIZE];
  buf[0] = BMI270_REG_INIT_DATA;
  size_t index = 0;

  while (index != cfg_len) {
    // INIT_ADDR_0 takes the word address bits 0-3 and INIT_ADDR_1 bits 4-11
    const uint8_t addr[2] = {static_cast<uint8_t>((index / 2) & 0x0F), static_cast<uint8_t>((index / 2) >> 4)};
    if (this->write_register(BMI270_REG_INIT_ADDR_0, addr, sizeof(addr)) != i2c::ERROR_OK)
      return false;

    size_t burst = clamp_at_most(cfg_len - index, MAX_I2C_BUFFER_SIZE);
    progmem_memcpy(buf + 1, BMI270_CONFIG_FILE + index, burst);
    if (this->write(buf, burst + 1) != i2c::ERROR_OK)
      return false;

    index += burst;
    // 256 bursts at 50 kHz, or through an I2C multiplexer, outlast the ESP8266 soft watchdog
    App.feed_wdt();
  }

  if (!this->write_byte(BMI270_REG_INIT_CTRL, BMI270_INIT_CTRL_LOAD_DONE))
    return false;
  delay(20);  // The datasheet asks for at least 20 ms before INTERNAL_STATUS is valid

  uint8_t status = 0;
  if (!this->read_byte(BMI270_REG_INTERNAL_STATUS, &status))
    return false;
  if ((status & BMI270_INTERNAL_STATUS_MASK) != BMI270_INTERNAL_STATUS_INIT_OK) {
    ESP_LOGE(TAG, "Config load failed: INTERNAL_STATUS=0x%02X (expected 0x01)", status);
    return false;
  }
  return true;
}

bool BMI270Component::set_features_page(uint8_t page) { return this->write_byte(BMI270_REG_FEAT_PAGE, page); }

void BMI270Component::setup() {
  MotionComponent::setup();
  if (!this->check_chip_id(this, BMI270_REG_CHIP_ID, BMI270_CHIP_ID_VALUE))
    return;

  if (!this->setup_check(this->write_byte(BMI270_REG_CMD, BMI270_CMD_SOFT_RESET)))
    return;
  delay(20);

  if (!this->setup_check(this->load_config_file_(), LOG_STR("Config file upload failed")))
    return;

  // Normal filter bandwidth; performance mode for the accelerometer, noise and filter performance for the gyroscope
  const uint8_t acc_conf =
      this->accel_odr_ | (BMI270_CONF_BWP_NORMAL << BMI270_CONF_BWP_SHIFT) | BMI270_ACC_CONF_PERF_MODE;
  const uint8_t gyr_conf = this->gyro_odr_ | (BMI270_CONF_BWP_NORMAL << BMI270_CONF_BWP_SHIFT) |
                           BMI270_GYR_CONF_NOISE_PERF | BMI270_GYR_CONF_FILTER_PERF;
  const uint8_t pwr_ctrl_data =
#ifdef USE_MOTION_TEMPERATURE_PUBLISHER
      BMI270_PWR_CTRL_IMU & ~(this->temperature_publisher_ != nullptr ? 0x00 : BMI270_PWR_CTRL_TEMP_EN);
#else
      BMI270_PWR_CTRL_IMU & ~BMI270_PWR_CTRL_TEMP_EN;
#endif
  if (!this->setup_check(this->write_byte(BMI270_REG_ACC_CONF, acc_conf) &&
                         this->write_byte(BMI270_REG_ACC_RANGE, this->accel_range_) &&
                         this->write_byte(BMI270_REG_GYR_CONF, gyr_conf) &&
                         this->write_byte(BMI270_REG_GYR_RANGE, this->gyro_range_) &&
                         this->write_byte(BMI270_REG_PWR_CTRL, pwr_ctrl_data)))
    return;
  delay(5);

#ifdef USE_BMI270_BMM150
  // A missing magnetometer only disables magnetometer reporting
  if (this->aux_device_ == BMI270_AUX_DEVICE_BMM150) {
    const LogString *failed_step = this->setup_magnetometer_();
    this->magnetometer_ready_ = failed_step == nullptr;
    if (!this->magnetometer_ready_) {
      ESP_LOGW(TAG, "BMM150 magnetometer setup failed at %s; continuing without it", LOG_STR_ARG(failed_step));
    }
  }
#endif

  // Configure advanced features.
  // The accelerometer needs to be enabled before this,
  // if not, the advanced features won't enable properly.
  if (!this->any_motion_callback_.empty()) {
    uint8_t BMI270_PAGE_ANYMO;
    uint8_t BMI270_REG_ANYMO_1;
    uint8_t BMI270_REG_ANYMO_2;
    if (this->use_legacy_config_) {
#ifdef USE_BMI270_LEGACY_CONFIG
      BMI270_PAGE_ANYMO = BMI270_LEGACY_PAGE_ANYMO;
      BMI270_REG_ANYMO_1 = BMI270_LEGACY_REG_ANYMO_1;
      BMI270_REG_ANYMO_2 = BMI270_LEGACY_REG_ANYMO_2;
#endif
    } else {
#ifdef USE_BMI270_NON_LEGACY_CONFIG
      BMI270_PAGE_ANYMO = BMI270_NON_LEGACY_PAGE_ANYMO;
      BMI270_REG_ANYMO_1 = BMI270_NON_LEGACY_REG_ANYMO_1;
      BMI270_REG_ANYMO_2 = BMI270_NON_LEGACY_REG_ANYMO_2;
#endif
    }

    if (!this->setup_check(set_features_page(BMI270_PAGE_ANYMO)))
      return;

    // Set duration, enable all 3 axes
    uint16_t anymo_1_data = this->any_motion_duration_ | BMI270_ANYMO_1_ALL_AXES;
    if (!this->setup_check(this->write_bytes(BMI270_REG_ANYMO_1, reinterpret_cast<const uint8_t *>(&anymo_1_data), 2)))
      return;

    // Set threshold, assign output to bit 6 of INT_STATUS_0, and enable any motion (ANYMO)
    uint16_t anymo_2_data = this->any_motion_threshold_ | (0x7 << 11) | BMI270_ANYMO_2_EN;
    if (!this->setup_check(this->write_bytes(BMI270_REG_ANYMO_2, reinterpret_cast<const uint8_t *>(&anymo_2_data), 2)))
      return;
  }

  if (!this->no_motion_callback_.empty()) {
    uint8_t BMI270_PAGE_NOMO;
    uint8_t BMI270_REG_NOMO_1;
    uint8_t BMI270_REG_NOMO_2;
    if (this->use_legacy_config_) {
#ifdef USE_BMI270_LEGACY_CONFIG
      BMI270_PAGE_NOMO = BMI270_LEGACY_PAGE_NOMO;
      BMI270_REG_NOMO_1 = BMI270_LEGACY_REG_NOMO_1;
      BMI270_REG_NOMO_2 = BMI270_LEGACY_REG_NOMO_2;
#endif
    } else {
#ifdef USE_BMI270_NON_LEGACY_CONFIG
      BMI270_PAGE_NOMO = BMI270_NON_LEGACY_PAGE_NOMO;
      BMI270_REG_NOMO_1 = BMI270_NON_LEGACY_REG_NOMO_1;
      BMI270_REG_NOMO_2 = BMI270_NON_LEGACY_REG_NOMO_2;
#endif
    }

    if (!this->setup_check(set_features_page(BMI270_PAGE_NOMO)))
      return;

    // Set duration, enable all 3 axes
    uint16_t nomo_1_data = this->no_motion_duration_ | BMI270_NOMO_1_ALL_AXES;
    if (!this->setup_check(this->write_bytes(BMI270_REG_NOMO_1, reinterpret_cast<const uint8_t *>(&nomo_1_data), 2)))
      return;
    // Set threshold, and assign output to bit 5 of INT_STATUS_0, and enable no motion (NOMO)
    uint16_t nomo_2_data = this->no_motion_threshold_ | (0x6 << 11) | BMI270_NOMO_2_EN;
    if (!this->setup_check(this->write_bytes(BMI270_REG_NOMO_2, reinterpret_cast<const uint8_t *>(&nomo_2_data), 2)))
      return;
  }
  if (!this->significant_motion_callback_.empty()) {
    uint8_t BMI270_PAGE_SIGMO;
    uint8_t BMI270_REG_SIGMO_1;
    uint8_t BMI270_REG_SIGMO_2;
    if (this->use_legacy_config_) {
#ifdef USE_BMI270_LEGACY_CONFIG
      BMI270_PAGE_SIGMO = BMI270_LEGACY_PAGE_SIGMO;
      BMI270_REG_SIGMO_1 = BMI270_LEGACY_REG_SIGMO_1;
      BMI270_REG_SIGMO_2 = BMI270_LEGACY_REG_SIGMO_2;
#endif
    } else {
#ifdef USE_BMI270_NON_LEGACY_CONFIG
      BMI270_PAGE_SIGMO = BMI270_NON_LEGACY_PAGE_SIGMO;
      BMI270_REG_SIGMO_1 = BMI270_NON_LEGACY_REG_SIGMO_1;
      BMI270_REG_SIGMO_2 = BMI270_NON_LEGACY_REG_SIGMO_2;
#endif
    }

    if (!this->setup_check(set_features_page(BMI270_PAGE_SIGMO)))
      return;

    // Set duration
    uint16_t sigmo_1_data = this->significant_motion_duration_;
    if (!this->setup_check(this->write_bytes(BMI270_REG_SIGMO_1, reinterpret_cast<const uint8_t *>(&sigmo_1_data), 2)))
      return;
    // Enable significant motion (SIGMO), and assign output to bit 0 of INT_STATUS_0
    uint16_t sigmo_2_data = BMI270_SIGMO_2_EN | (0x1 << 1);
    if (!this->setup_check(this->write_bytes(BMI270_REG_SIGMO_2, reinterpret_cast<const uint8_t *>(&sigmo_2_data), 2)))
      return;
  }

#ifdef USE_BMI270_LEGACY_CONFIG
  bool tap_enabled = false;
  if (!this->setup_check(set_features_page(BMI270_PAGE_TAP_1_4)))
    return;
  uint16_t tap_1_data = 0;
  if (!this->setup_check(this->read_bytes(BMI270_REG_TAP_1, reinterpret_cast<uint8_t *>(&tap_1_data), 2)))
    return;
  if (!this->single_tap_callback_.empty()) {
    tap_enabled = true;
    // Enable single tap
    tap_1_data |= (0x1 << 0);
  }
  if (!this->double_tap_callback_.empty()) {
    tap_enabled = true;
    // Enable double tap
    tap_1_data |= (0x1 << 1);
  }
  if (!this->triple_tap_callback_.empty()) {
    tap_enabled = true;
    // Enable triple tap
    tap_1_data |= (0x1 << 2);
  }
  if (tap_enabled) {
    // Use unfiltered accel data for tap detection
    tap_1_data &= ~(0x1 << 3);
    if (!this->setup_check(this->write_bytes(BMI270_REG_TAP_1, reinterpret_cast<const uint8_t *>(&tap_1_data), 2)))
      return;
    // Set tap threshold
    uint16_t tap_2_data = this->tap_threshold_;
    if (!this->setup_check(this->write_bytes(BMI270_REG_TAP_2, reinterpret_cast<const uint8_t *>(&tap_2_data), 2)))
      return;
    // Set max delay between taps
    uint16_t tap_3_data = this->max_delay_between_taps_;
    if (!this->setup_check(this->write_bytes(BMI270_REG_TAP_3, reinterpret_cast<const uint8_t *>(&tap_3_data), 2)))
      return;
    // Set min delay between taps
    uint16_t tap_4_data = this->min_delay_between_taps_;
    if (!this->setup_check(this->write_bytes(BMI270_REG_TAP_4, reinterpret_cast<const uint8_t *>(&tap_4_data), 2)))
      return;

    if (!this->setup_check(set_features_page(BMI270_PAGE_TAP_5_6)))
      return;
    // Set multi tap debounce
    uint16_t tap_5_data = this->multi_tap_debounce_;
    if (!this->setup_check(this->write_bytes(BMI270_REG_TAP_5, reinterpret_cast<const uint8_t *>(&tap_5_data), 2)))
      return;
    // Set tap axis, bits 2 through 15 are reserved
    uint16_t tap_6_data;
    if (!this->setup_check(this->read_bytes(BMI270_REG_TAP_6, reinterpret_cast<uint8_t *>(&tap_6_data), 2)))
      return;
    tap_6_data = (tap_6_data & ~(0x0003)) | this->tap_axis_;
    if (!this->setup_check(this->write_bytes(BMI270_REG_TAP_6, reinterpret_cast<const uint8_t *>(&tap_6_data), 2)))
      return;
  }
#endif

  // Enable interrupts
  // Map advanced features interrupts to BMI270_REG_INT_STATUS_0/1 and INT1/2 pins
  if (!this->setup_check(this->write_byte(BMI270_REG_INT1_MAP_FEAT, pins_interrupts_[0])))
    return;
  if (!this->setup_check(this->write_byte(BMI270_REG_INT2_MAP_FEAT, pins_interrupts_[1])))
    return;
  // Map data ready interrupts and others to BMI270_REG_INT_STATUS_0/1 and INT1/2 pins
  if (!this->setup_check(this->write_byte(BMI270_REG_INT_MAP_DATA, 0x00)))
    return;

  // Configure INT pins
  uint8_t int1_io_ctrl_data = static_cast<uint8_t>(this->pin1_level_) | static_cast<uint8_t>(this->pin1_output_mode_) |
                              (this->pin1_output_enabled_ ? BMI270_INT_IO_CTRL_OUTPUT_EN : 0x0) |
                              (this->pin1_input_enabled_ ? BMI270_INT_IO_CTRL_INPUT_EN : 0x0);
  if (!this->setup_check(this->write_byte(BMI270_REG_INT1_IO_CTRL, int1_io_ctrl_data)))
    return;

  uint8_t int2_io_ctrl_data = static_cast<uint8_t>(this->pin2_level_) | static_cast<uint8_t>(this->pin2_output_mode_) |
                              (this->pin2_output_enabled_ ? BMI270_INT_IO_CTRL_OUTPUT_EN : 0x0) |
                              (this->pin2_input_enabled_ ? BMI270_INT_IO_CTRL_INPUT_EN : 0x0);
  if (!this->setup_check(this->write_byte(BMI270_REG_INT2_IO_CTRL, int2_io_ctrl_data)))
    return;

  // Configure advanced power save and FIFO self-wakeup
  uint8_t pwr_conf_data = (this->power_save_enabled_ ? BMI270_PWR_CONF_ADV_POWER_SAVE : 0x00) |
                          (this->fifo_self_wakeup_ ? BMI270_PWR_CONF_FIFO_SELF_WAKEUP : 0x00);
  if (!this->setup_check(this->write_byte(BMI270_REG_PWR_CONF, pwr_conf_data)))
    return;
}

#ifdef USE_BMI270_BMM150
static_assert(BMM150_TRIM_BLOCK_LEN == BMI270_AUX_DATA_LEN, "each trim block is one aux read");

bool BMI270Component::wait_for_aux_idle_() {
  static constexpr uint32_t AUX_IDLE_TIMEOUT_MS = 20;
  uint32_t start = millis();
  while (true) {
    uint8_t status = 0;
    if (!this->read_byte(BMI270_REG_STATUS, &status))
      return false;
    if ((status & BMI270_STATUS_AUX_BUSY) == 0)
      return true;
    if (millis() - start >= AUX_IDLE_TIMEOUT_MS)
      return false;
    delay(1);
  }
}

bool BMI270Component::write_aux_register_(uint8_t reg, uint8_t value) {
  return this->write_byte(BMI270_REG_AUX_WR_DATA, value) && this->write_byte(BMI270_REG_AUX_WR_ADDR, reg) &&
         this->wait_for_aux_idle_();
}

bool BMI270Component::read_aux_block_(uint8_t reg, uint8_t *buf) {
  return this->write_byte(BMI270_REG_AUX_RD_ADDR, reg) && this->wait_for_aux_idle_() &&
         this->read_bytes(BMI270_REG_AUX_X_LSB, buf, BMI270_AUX_DATA_LEN);
}

// Follows the Bosch BMI270 aux-interface sequence; ends in auto-burst mode, where the BMI270 keeps
// AUX_X/Y/Z/R filled from the BMM150's data registers
const LogString *BMI270Component::setup_magnetometer_() {
  if (!(this->write_byte(BMI270_REG_IF_CONF, BMI270_IF_CONF_AUX_IF_EN) &&
        this->write_byte(BMI270_REG_AUX_IF_CONF, BMI270_AUX_IF_CONF_MANUAL_EN | BMI270_AUX_IF_CONF_MAN_RD_BURST_8) &&
        this->write_byte(BMI270_REG_AUX_DEV_ID, this->aux_device_address_ << 1)))
    return LOG_STR("aux interface");

  // Suspend -> sleep, then a soft reset so the BMM150 starts from a known state even if it
  // stayed powered across a restart. The chip ID is only readable once the power bit is set.
  if (!this->write_aux_register_(BMM150_REG_POWER_CONTROL, BMM150_CMD_POWER_ON))
    return LOG_STR("power-on");
  delay(BMM150_START_UP_TIME_MS);
  if (!this->write_aux_register_(BMM150_REG_POWER_CONTROL, BMM150_CMD_SOFT_RESET))
    return LOG_STR("soft reset");
  delay(BMM150_SOFT_RESET_TIME_MS);

  uint8_t chip_id[BMI270_AUX_DATA_LEN];
  if (!this->read_aux_block_(BMM150_REG_CHIP_ID, chip_id))
    return LOG_STR("chip ID read");
  if (chip_id[0] != BMM150_CHIP_ID_VALUE) {
    ESP_LOGW(TAG, "BMM150 chip ID 0x%02X, expected 0x%02X", chip_id[0], BMM150_CHIP_ID_VALUE);
    return LOG_STR("chip ID check");
  }

  uint8_t trim[BMM150_TRIM_BLOCKS * BMM150_TRIM_BLOCK_LEN];
  for (uint8_t i = 0; i < BMM150_TRIM_BLOCKS; i++) {
    if (!this->read_aux_block_(BMM150_REG_TRIM_START + i * BMM150_TRIM_BLOCK_LEN, trim + i * BMM150_TRIM_BLOCK_LEN))
      return LOG_STR("trim read");
  }
  this->mag_trim_ = bmm150_parse_trim(trim);

  if (!this->write_aux_register_(BMM150_REG_OP_MODE, BMM150_CMD_NORMAL_MODE_ODR_30HZ))
    return LOG_STR("normal mode");

  uint8_t pwr_ctrl_data;
  if (!(this->write_byte(BMI270_REG_AUX_IF_CONF, BMI270_AUX_IF_CONF_FCU_WRITE_EN | BMI270_AUX_IF_CONF_MAN_RD_BURST_8 |
                                                     BMI270_AUX_IF_CONF_RD_BURST_8) &&
        this->write_byte(BMI270_REG_AUX_RD_ADDR, BMM150_REG_DATA_X_LSB) &&
        this->read_byte(BMI270_REG_PWR_CTRL, &pwr_ctrl_data) &&
        this->write_byte(BMI270_REG_PWR_CTRL, pwr_ctrl_data | BMI270_PWR_CTRL_AUX_EN)))
    return LOG_STR("auto-burst mode");
  return nullptr;
}
#endif  // USE_BMI270_BMM150

void BMI270Component::dump_config() {
  ESP_LOGCONFIG(TAG, "BMI270 IMU:");
  LOG_I2C_DEVICE(this);
  if (this->is_failed())
    return;

  ESP_LOGCONFIG(TAG,
                "  Accel range : %s\n"
                "  Gyro  range : %s",
                LOG_STR_ARG(AccelRangeStrings::get_log_str(this->accel_range_)),
                LOG_STR_ARG(GyroRangeStrings::get_log_str(this->gyro_range_)));
#ifdef USE_BMI270_BMM150
  if (this->aux_device_ == BMI270_AUX_DEVICE_BMM150) {
    ESP_LOGCONFIG(TAG, "  Aux device  : BMM150 magnetometer (%s)",
                  this->magnetometer_ready_ ? LOG_STR_LITERAL("ready") : LOG_STR_LITERAL("NOT DETECTED"));
  }
#endif
  MotionComponent::dump_config();
}

void BMI270Component::set_any_motion_duration(uint32_t d) {
  // Register is 13 bits, max value should be 8191 * 20
  const uint32_t max_value = 8191 * 20;
  if (d % 20 != 0 || d > max_value) {
    ESP_LOGE(TAG, "any_motion_duration must be divisible by 20, and be between 0ms and %lums, received %lums",
             max_value, d);
    return;
  }
  this->any_motion_duration_ = static_cast<uint16_t>(d / 20);
}
void BMI270Component::set_any_motion_threshold(uint16_t t) {
  if (t > 1000) {
    ESP_LOGE(TAG, "any_motion_threshold must be between 0 and 1000 milligravity, received %u milligravity", t);
    return;
  }
  // Register is 11 bits (0-2047), represents 0-1000 milligravity, transpose and round to the nearest unit
  this->any_motion_threshold_ = static_cast<uint16_t>((static_cast<uint32_t>(t) * 2047 + 500) / 1000);
}
void BMI270Component::set_no_motion_duration(uint32_t d) {
  // Register is 13 bits, max value should be 8191 * 20
  const uint32_t max_value = 8191 * 20;
  if (d % 20 != 0 || d > max_value) {
    ESP_LOGE(TAG, "no_motion_duration must be divisible by 20, and be between 0ms and %lums, received %lums", max_value,
             d);
    return;
  }
  this->no_motion_duration_ = static_cast<uint16_t>(d / 20);
}
void BMI270Component::set_no_motion_threshold(uint16_t t) {
  if (t > 1000) {
    ESP_LOGE(TAG, "no_motion_threshold must be between 0 and 1000 milligravity, received %u milligravity", t);
    return;
  }
  // Register is 11 bits (0-2047), represents 0-1000 milligravity, transpose and round to the nearest unit
  this->no_motion_threshold_ = static_cast<uint16_t>((static_cast<uint32_t>(t) * 2047 + 500) / 1000);
}
void BMI270Component::set_significant_motion_duration(uint32_t d) {
  // Register is 13 bits, max value should be 8191 * 20
  const uint32_t max_value = 8191 * 20;
  if (d % 20 != 0 || d > max_value) {
    ESP_LOGE(TAG, "significant_motion_duration must be divisible by 20, and be between 0ms and %lums, received %lums",
             max_value, d);
    return;
  }
  this->significant_motion_duration_ = static_cast<uint16_t>(d / 20);
}
#ifdef USE_BMI270_LEGACY_CONFIG
void BMI270Component::set_tap_threshold(uint16_t t) {
  const uint16_t max_value = UINT16_MAX;
  const uint8_t recommended_min_value = 0;
  const uint8_t recommended_max_value = 15;
  if (t > max_value) {
    ESP_LOGE(TAG, "tap_threshold must be between 0 and %u, received %u", max_value, t);
    return;
  }
  if (t < recommended_min_value || t > recommended_max_value) {
    ESP_LOGW(TAG, "tap_threshold exceeds recommended values. Should be between %u and %u, received %u",
             recommended_min_value, recommended_max_value, t);
  }
  this->tap_threshold_ = t;
}
void BMI270Component::set_max_delay_between_taps(uint32_t d) {
  const uint32_t max_value = UINT16_MAX * 5;
  const uint8_t recommended_min_value = 250;
  const uint16_t recommended_max_value = 1000;
  if (d % 5 != 0 || d > max_value) {
    ESP_LOGE(TAG, "max_delay_between_taps must be divisible by 5, and be between 0ms and %lums, received %lums",
             max_value, d);
    return;
  }
  if (d < recommended_min_value || d > recommended_max_value) {
    ESP_LOGW(TAG, "max_delay_between_taps exceeds recommended values. Should be between %ums and %ums, received %lums",
             recommended_min_value, recommended_max_value, d);
  }
  this->max_delay_between_taps_ = static_cast<uint16_t>(d / 5);
}
void BMI270Component::set_min_delay_between_taps(uint32_t d) {
  const uint32_t max_value = UINT16_MAX * 5;
  const uint8_t recommended_min_value = 250;
  const uint16_t recommended_max_value = 500;
  if (d % 5 != 0 || d > max_value) {
    ESP_LOGE(TAG, "min_delay_between_taps must be divisible by 5, and be between 0ms and %lums, received %lums",
             max_value, d);
    return;
  }
  if (d < recommended_min_value || d > recommended_max_value) {
    ESP_LOGW(TAG, "min_delay_between_taps exceeds recommended values. Should be between %ums and %ums, received %lums",
             recommended_min_value, recommended_max_value, d);
  }
  this->min_delay_between_taps_ = static_cast<uint16_t>(d / 5);
}
#endif
void BMI270Component::set_pins_interrupts(std::array<BMI270Interrupts, 11> pin1_ints,
                                          std::array<BMI270Interrupts, 11> pin2_ints) {
  std::array<BMI270Interrupts, 11> pins_ints[2] = {pin1_ints, pin2_ints};
  this->pins_interrupts_[0] = 0x00;  // Reset
  this->pins_interrupts_[1] = 0x00;  // Reset

  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < pins_ints[i].size(); j++) {
      BMI270Interrupts interrupt = pins_ints[i][j];
      uint8_t bit;
      switch (interrupt) {
        // These apply to both legacy and non-legacy configs
        case BMI270_INTERRUPT_SIGNIFICANT_MOTION:
          bit = 0;
          break;
        case BMI270_INTERRUPT_STEP_COUNTER:
          bit = 1;
          break;
        case BMI270_INTERRUPT_NO_MOTION:
          bit = 5;
          break;
        case BMI270_INTERRUPT_ANY_MOTION:
          bit = 6;
          break;
#ifdef USE_BMI270_LEGACY_CONFIG
        case BMI270_INTERRUPT_HIGH_LOW_G:
          bit = 2;
          break;
        case BMI270_INTERRUPT_TAP:
          bit = 3;
          break;
        case BMI270_INTERRUPT_FLAT:
          bit = 4;
          break;
        case BMI270_INTERRUPT_ORIENTATION:
          bit = 7;
          break;
#endif
#ifdef USE_BMI270_NON_LEGACY_CONFIG
        case BMI270_INTERRUPT_STEP_ACTIVITY:
          bit = 2;
          break;
        case BMI270_INTERRUPT_WRIST_WEAR:
          bit = 3;
          break;
        case BMI270_INTERRUPT_WRIST_GESTURE:
          bit = 4;
          break;
#endif
        case BMI270_INTERRUPT_NONE:
          continue;
        default:
          ESP_LOGE(TAG, "Invalid pins_ints[%d][%d]: %u", i, j, interrupt);
          continue;
      }
      this->pins_interrupts_[i] |= 1 << bit;
    }
  }
}

bool BMI270Component::update_data(motion::MotionData &data) {
  if (this->is_failed())
    return false;

  // Accel, gyro, sensortime, event, int_status, step_counter_out,
  // orient_act/wr_gest_act, internal_status, then temperature: 0x0C to 0x23
  static constexpr uint8_t REG_READ_LEN = BMI270_REG_TEMP_MSB - BMI270_REG_DATA_8 + 1;

  //  Accelerometer: registers 0x0C-0x11 (6 bytes: x_lsb, x_msb, y_lsb, y_msb, z_lsb, z_msb)
  // When the magnetometer is active, the 8 aux data bytes (0x04-0x0B) sit directly before
  // the accel data, so one burst read from AUX_X_LSB fetches both.
#ifdef USE_BMI270_BMM150
  const bool read_mag = this->magnetometer_ready_ && this->magnetometer_publisher_ != nullptr;
  uint8_t buf[BMI270_AUX_DATA_LEN + REG_READ_LEN];
  const uint8_t *mag_raw = buf;
  const uint8_t *raw_data = read_mag ? buf + BMI270_AUX_DATA_LEN : buf;
  const bool read_ok = read_mag ? this->read_bytes(BMI270_REG_AUX_X_LSB, buf, sizeof(buf))
                                : this->read_bytes(BMI270_REG_DATA_8, buf, REG_READ_LEN);
#else
  uint8_t buf[REG_READ_LEN];
  const uint8_t *raw_data = buf;
  const bool read_ok = this->read_bytes(BMI270_REG_DATA_8, buf, REG_READ_LEN);
#endif
  if (!read_ok) {
    ESP_LOGW(TAG, "Failed to read IMU data");
    return false;
  }
  // Scale factor: LSB/g depends on range
  // raw is a signed 16-bit value; full-scale = range_g * 2^15 lsb
  // In PROGMEM; each read is a 32-bit load, which is safe from flash on ESP8266
  alignas(4) static constexpr float ACCEL_SCALE[] PROGMEM = {
      2.0f / 32768.0f,
      4.0f / 32768.0f,
      8.0f / 32768.0f,
      16.0f / 32768.0f,
  };
  float scale = ACCEL_SCALE[this->accel_range_];

  data.acceleration[motion::X_AXIS] = encode_value_le<int16_t>(raw_data) * scale;
  data.acceleration[motion::Y_AXIS] = encode_value_le<int16_t>(&raw_data[2]) * scale;
  data.acceleration[motion::Z_AXIS] = encode_value_le<int16_t>(&raw_data[4]) * scale;

  // Gyroscope: registers 0x12-0x17 (6 bytes)
  // Scale: full-scale range / 2^15
  alignas(4) static constexpr float GYRO_SCALE[] PROGMEM = {
      2000.0f / 32768.0f, 1000.0f / 32768.0f, 500.0f / 32768.0f, 250.0f / 32768.0f, 125.0f / 32768.0f,
  };
  static constexpr uint8_t GYR_OFFS = BMI270_REG_DATA_14 - BMI270_REG_DATA_8;
  scale = GYRO_SCALE[this->gyro_range_];

  data.angular_rate[motion::X_AXIS] = encode_value_le<int16_t>(&raw_data[GYR_OFFS]) * scale;
  data.angular_rate[motion::Y_AXIS] = encode_value_le<int16_t>(&raw_data[GYR_OFFS + 2]) * scale;
  data.angular_rate[motion::Z_AXIS] = encode_value_le<int16_t>(&raw_data[GYR_OFFS + 4]) * scale;

#ifdef USE_MOTION_TEMPERATURE_PUBLISHER
  if (this->temperature_publisher_ != nullptr) {
    //  Temperature: registers 0x22-0x23
    // Formula from datasheet: T[°C] = raw / 512 + 23
    static constexpr uint8_t TEMP_OFFS = BMI270_REG_TEMP_0 - BMI270_REG_DATA_8;
    int16_t raw_t = encode_value_le<int16_t>(&raw_data[TEMP_OFFS]);
    float temperature = (raw_t / 512.0f) + 23.0f;
    this->temperature_publisher_(temperature);
  }
#endif

#ifdef USE_BMI270_BMM150
  if (read_mag) {
    const BMM150Data mag_data = bmm150_convert(this->mag_trim_, mag_raw);
    this->magnetometer_publisher_(mag_data);
  }
#endif

  // Advanced features
  static constexpr uint8_t INT_STATUS_0_OFFS = BMI270_REG_INT_STATUS_0 - BMI270_REG_DATA_8;
  uint8_t int_status_0 = raw_data[INT_STATUS_0_OFFS];  // Interrupt status 0

  if (!this->significant_motion_callback_.empty())
    this->significant_motion_callback_.call(bool(int_status_0 & (1 << 0)));
  // Not implemented yet (binary sensor examples):
  // if (!this->step_counter_callback_.empty()) {
  //   this->step_counter_callback_.call(bool(int_status_0 & (1 << 1)));
  // }
#ifdef USE_BMI270_LEGACY_CONFIG
  // if (!this->high_low_g_callback_.empty()) {
  //   this->high_low_g_callback_.call(bool(int_status_0 & (1 << 2)));
  // }
  static constexpr uint8_t ORIENT_ACT_OFFS = BMI270_REG_ORIENT_ACT - BMI270_REG_DATA_8;
  uint8_t orient_act = raw_data[ORIENT_ACT_OFFS];  // Orientation activity
  bool tap = int_status_0 & (1 << 3);
  if (!this->single_tap_callback_.empty())
    this->single_tap_callback_.call(bool(tap && orient_act & (1 << 5)));
  if (!this->double_tap_callback_.empty())
    this->double_tap_callback_.call(bool(tap && orient_act & (1 << 6)));
  if (!this->triple_tap_callback_.empty())
    this->triple_tap_callback_.call(bool(tap && orient_act & (1 << 7)));
  // if (!this->flat_callback_.empty()) {
  //   this->flat_callback_.call(bool(int_status_0 & (1 << 4)));
  // }
  // if (!this->orientation_callback_.empty()) {
  //   this->orientation_callback_.call(bool(int_status_0 & (1 << 7)));
  // }
#endif
#ifdef USE_BMI270_NON_LEGACY_CONFIG
  // if (!this->activity_callback_.empty()) {
  //   this->activity_callback_.call(bool(int_status_0 & (1 << 2)));
  // }
  // if (!this->wrist_wear_wakeup_callback_.empty()) {
  //   this->wrist_wear_wakeup_callback_.call(bool(int_status_0 & (1 << 3)));
  // }
  // if (!this->wrist_gesture_callback_.empty()) {
  //   this->wrist_gesture_callback_.call(bool(int_status_0 & (1 << 4)));
  // }
#endif
  if (!this->no_motion_callback_.empty())
    this->no_motion_callback_.call(bool(int_status_0 & (1 << 5)));
  if (!this->any_motion_callback_.empty())
    this->any_motion_callback_.call(bool(int_status_0 & (1 << 6)));
  return true;
}

}  // namespace esphome::bmi270
