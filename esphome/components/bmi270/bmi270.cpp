#include "bmi270.h"
#include "bmi270_config.h"
#include "bmi270_legacy_config.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/core/progmem.h"

#include <algorithm>
#include <cmath>

namespace esphome::bmi270 {

#ifdef USE_BMI270_BMM150
using namespace bmm150;  // NOLINT - sole consumer of the BMM150 aux-device definitions
#endif

#ifdef USE_BMI270_STANDARD_CONFIG
const BMI270ConfigVariant BMI270_STANDARD_VARIANT PROGMEM{
    .file = BMI270_STANDARD_CONFIG_FILE,
    .size = sizeof(BMI270_STANDARD_CONFIG_FILE),
    // Any motion, no motion, significant motion
    .features = {{0x01, 0x3C, 0x3E}, {0x02, 0x30, 0x32}, {0x02, 0x34, 0x3E}},
};
#endif
#ifdef USE_BMI270_LEGACY_CONFIG
const BMI270ConfigVariant BMI270_LEGACY_VARIANT PROGMEM{
    .file = BMI270_LEGACY_CONFIG_FILE,
    .size = sizeof(BMI270_LEGACY_CONFIG_FILE),
    .features = {{0x01, 0x36, 0x38}, {0x01, 0x3A, 0x3C}, {0x03, 0x34, 0x3E}},
};
#endif

ESPHOME_LOG_TAG(TAG, "bmi270");

PROGMEM_STRING_TABLE(AccelRangeStrings, "±2g", "±4g", "±8g", "±16g");
PROGMEM_STRING_TABLE(GyroRangeStrings, "±2000°/s", "±1000°/s", "±500°/s", "±250°/s", "±125°/s");

#if defined(USE_ARDUINO) && !defined(USE_ESP32)
static constexpr size_t MAX_I2C_BUFFER_SIZE = 32;
#else
static constexpr size_t MAX_I2C_BUFFER_SIZE = 256;
#endif

bool BMI270Component::load_config_file_(const BMI270ConfigVariant &variant) {
  // The config port is only reachable with advanced power save off
  if (!this->write_byte(BMI270_REG_PWR_CONF, BMI270_PWR_CONF_ADV_POWER_SAVE_OFF))
    return false;
  delay(1);
  if (!this->write_byte(BMI270_REG_INIT_CTRL, BMI270_INIT_CTRL_LOAD_START))
    return false;

  const uint8_t *config_file = variant.file;
  const size_t cfg_len = variant.size;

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
    progmem_memcpy(buf + 1, config_file + index, burst);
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

void BMI270Component::setup() {
  MotionComponent::setup();
  if (!this->check_chip_id(this, BMI270_REG_CHIP_ID, BMI270_CHIP_ID_VALUE))
    return;

  if (!this->setup_check(this->write_byte(BMI270_REG_CMD, BMI270_CMD_SOFT_RESET)))
    return;
  delay(20);

  const auto &settings = progmem_load(this->settings_);
  const auto &variant = progmem_load(settings.variant);
  if (!this->setup_check(this->load_config_file_(variant), LOG_STR("Config file upload failed")))
    return;

  // Normal filter bandwidth; performance mode for the accelerometer, noise and filter performance for the gyroscope
  const uint8_t acc_conf =
      this->accel_odr_ | (BMI270_CONF_BWP_NORMAL << BMI270_CONF_BWP_SHIFT) | BMI270_ACC_CONF_PERF_MODE;
  const uint8_t gyr_conf = this->gyro_odr_ | (BMI270_CONF_BWP_NORMAL << BMI270_CONF_BWP_SHIFT) |
                           BMI270_GYR_CONF_NOISE_PERF | BMI270_GYR_CONF_FILTER_PERF;
  uint8_t pwr_ctrl = BMI270_PWR_CTRL_ACC_EN | BMI270_PWR_CTRL_GYR_EN;
#ifdef USE_MOTION_TEMPERATURE_PUBLISHER
  if (this->temperature_publisher_ != nullptr)
    pwr_ctrl |= BMI270_PWR_CTRL_TEMP_EN;
#endif
  if (!this->setup_check(this->write_byte(BMI270_REG_ACC_CONF, acc_conf) &&
                         this->write_byte(BMI270_REG_ACC_RANGE, this->accel_range_) &&
                         this->write_byte(BMI270_REG_GYR_CONF, gyr_conf) &&
                         this->write_byte(BMI270_REG_GYR_RANGE, this->gyro_range_) &&
                         this->write_byte(BMI270_REG_PWR_CTRL, pwr_ctrl)))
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

  // The features only start once the accelerometer is on; advanced power save goes last,
  // so the feature writes run with it off
  if (!this->setup_check(this->setup_features_(settings, variant) &&
                         this->write_byte(BMI270_REG_PWR_CONF, settings.pwr_conf)))
    return;
}

#ifdef USE_BMI270_LEGACY_CONFIG
// Where the legacy file places TAP_1 to TAP_6
struct TapReg {
  uint8_t page;
  uint8_t reg;
};
static constexpr TapReg TAP_REGS[BMI270_TAP_WORDS] PROGMEM = {
    {0x05, 0x30}, {0x05, 0x34}, {0x05, 0x36}, {0x05, 0x3E}, {0x06, 0x30}, {0x06, 0x34},
};
#endif

bool BMI270Component::setup_features_(const BMI270Settings &settings, const BMI270ConfigVariant &variant) {
  uint8_t page = 0;  // No feature is on page 0, so the first word written sets FEAT_PAGE
  auto write_word = [this, &page](uint8_t word_page, uint8_t reg, uint16_t word) {
    if (word_page != page) {
      if (!this->write_byte(BMI270_REG_FEAT_PAGE, word_page))
        return false;
      page = word_page;
    }
    return this->write_byte_16_le(reg, word);
  };
  for (uint8_t i = 0; i < BMI270_MOTION_FEATURES; i++) {
    const uint16_t *words = settings.feature_words[i];
    if (words[1] == 0)
      continue;
    const auto &regs = variant.features[i];
    if (!(write_word(regs.page, regs.word1, words[0]) && write_word(regs.page, regs.word2, words[1])))
      return false;
  }
#ifdef USE_BMI270_LEGACY_CONFIG
  if (settings.tap_words[0] != 0) {
    for (uint8_t i = 0; i < BMI270_TAP_WORDS; i++) {
      const auto &reg = progmem_load(&TAP_REGS[i]);
      if (!write_word(reg.page, reg.reg, settings.tap_words[i]))
        return false;
    }
  }
#endif

  // Feature interrupts to INT_STATUS_0 and the pins. The soft reset leaves these registers, and
  // INT_MAP_DATA with the data ready interrupts, at zero, so only the ones set need a write.
  for (uint8_t i = 0; i < 2; i++) {
    if ((settings.int_map[i] != 0 && !this->write_byte(BMI270_REG_INT1_MAP_FEAT + i, settings.int_map[i])) ||
        (settings.io_ctrl[i] != 0 && !this->write_byte(BMI270_REG_INT1_IO_CTRL + i, settings.io_ctrl[i])))
      return false;
  }
  return true;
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

  if (!(this->write_byte(BMI270_REG_AUX_IF_CONF, BMI270_AUX_IF_CONF_FCU_WRITE_EN | BMI270_AUX_IF_CONF_MAN_RD_BURST_8 |
                                                     BMI270_AUX_IF_CONF_RD_BURST_8) &&
        this->write_byte(BMI270_REG_AUX_RD_ADDR, BMM150_REG_DATA_X_LSB) &&
        this->update_register(BMI270_REG_PWR_CTRL, BMI270_PWR_CTRL_AUX_EN, BMI270_PWR_CTRL_AUX_EN)))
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

bool BMI270Component::update_data(motion::MotionData &data) {
  if (this->is_failed())
    return false;

  //  Accelerometer: registers 0x0C–0x11 (6 bytes: x_lsb, x_msb, y_lsb, y_msb, z_lsb, z_msb)
  // When the magnetometer is active, the 8 aux data bytes (0x04–0x0B) sit directly before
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

  // Gyroscope: registers 0x12–0x17 (6 bytes)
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
    //  Temperature: registers 0x22–0x23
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
#if defined(USE_BMI270_FEATURE_STATUS) || (defined(USE_MOTION_TAP) && defined(USE_BMI270_LEGACY_CONFIG))
  static constexpr uint8_t INT_STATUS_0_OFFS = BMI270_REG_INT_STATUS_0 - BMI270_REG_DATA_8;
  static constexpr uint8_t FEAT_ACT_OFFS = BMI270_REG_FEAT_ACT - BMI270_REG_DATA_8;
  const uint8_t status = raw_data[INT_STATUS_0_OFFS];
  const uint8_t activity = raw_data[FEAT_ACT_OFFS];
#endif
#ifdef USE_BMI270_FEATURE_STATUS
  if (this->feature_status_publisher_ != nullptr)
    this->feature_status_publisher_(status, activity);
#endif
#if defined(USE_MOTION_TAP) && defined(USE_BMI270_LEGACY_CONFIG)
  // On a sensor with the standard file this bit is the wrist wear feature, which stays off
  if ((status & BMI270_INT_STATUS_TAP) != 0)
    this->report_taps_(activity);
#endif
  return true;
}

#if defined(USE_MOTION_TAP) && defined(USE_BMI270_LEGACY_CONFIG)
void BMI270Component::report_taps_(uint8_t activity) {
  // The chip watches the one axis in TAP_6 and does not report the side
  const uint8_t axis = progmem_read_uint16(&this->settings_->tap_words[BMI270_TAP_6]);
  if ((activity & BMI270_SINGLE_TAP) != 0)
    this->report_tap_(axis, false);
  if ((activity & BMI270_DOUBLE_TAP) != 0)
    this->report_double_tap_(axis, false);
  if ((activity & BMI270_TRIPLE_TAP) != 0)
    this->report_triple_tap_(axis, false);
}

void BMI270Component::set_tap_threshold(float threshold_g) {
  // Before setup() the settings already hold the configured threshold
  if (!this->is_ready() || progmem_read_uint16(&this->settings_->tap_words[0]) == 0)
    return;
  const long requested = std::lround(threshold_g * BMI270_TAP_STEPS_PER_G);
  const auto steps = static_cast<uint16_t>(std::clamp<long>(requested, 0, BMI270_TAP_THRESHOLD_MAX));
  if (requested != steps) {
    ESP_LOGW(TAG, "Tap threshold %.3fg is out of range, using %u steps", threshold_g, steps);
  }
  const uint8_t pwr_conf = progmem_read_byte(&this->settings_->pwr_conf);
  // Feature registers are written with advanced power save off, as in setup()
  bool ok = this->write_byte(BMI270_REG_PWR_CONF, pwr_conf & ~BMI270_PWR_CONF_ADV_POWER_SAVE);
  delay(1);
  const auto &tap_2 = progmem_load(&TAP_REGS[BMI270_TAP_2]);
  ok = ok && this->write_byte(BMI270_REG_FEAT_PAGE, tap_2.page) && this->write_byte_16_le(tap_2.reg, steps);
  // Restore power save even when the threshold write failed
  ok = this->write_byte(BMI270_REG_PWR_CONF, pwr_conf) && ok;
  if (!this->status_comm_result(ok, LOG_STR("Failed to set tap threshold")))
    return;
  ESP_LOGD(TAG, "Tap threshold set to %u steps", steps);
}
#endif

}  // namespace esphome::bmi270
