#include "hlw8032.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <cinttypes>
#include <cstring>

namespace esphome::hlw8032 {

ESPHOME_LOG_TAG(TAG, "hlw8032");

// Offsets in a frame, which starts at the check byte; the state register is the byte before it
static constexpr uint8_t VOLTAGE_PARAM_OFFSET = 1;
static constexpr uint8_t VOLTAGE_REG_OFFSET = 4;
static constexpr uint8_t CURRENT_PARAM_OFFSET = 7;
static constexpr uint8_t CURRENT_REG_OFFSET = 10;
static constexpr uint8_t POWER_PARAM_OFFSET = 13;
static constexpr uint8_t POWER_REG_OFFSET = 16;
static constexpr uint8_t DATA_UPDATE_REG_OFFSET = 19;
static constexpr uint8_t CHECKSUM_REG_OFFSET = 22;
static constexpr uint8_t PARAM_REG_USABLE_BIT = (1 << 0);
static constexpr uint8_t POWER_OVERFLOW_BIT = (1 << 1);
static constexpr uint8_t CURRENT_OVERFLOW_BIT = (1 << 2);
static constexpr uint8_t VOLTAGE_OVERFLOW_BIT = (1 << 3);
static constexpr uint8_t HAVE_POWER_BIT = (1 << 4);
static constexpr uint8_t HAVE_CURRENT_BIT = (1 << 5);
static constexpr uint8_t HAVE_VOLTAGE_BIT = (1 << 6);
static constexpr uint8_t STATE_REG_CORRECTION_FUNC_NORMAL = 0x55;
static constexpr uint8_t STATE_REG_CORRECTION_FUNC_FAIL = 0xAA;
static constexpr uint8_t STATE_REG_CORRECTION_MASK = 0xF0;
static constexpr uint8_t STATE_REG_OVERFLOW_MASK = 0xF;
// Datasheet: the smallest current the chip measures
static constexpr float MIN_CURRENT_A = 0.05f;

static bool is_state_reg(uint8_t state_reg) {
  return state_reg == STATE_REG_CORRECTION_FUNC_NORMAL || state_reg == STATE_REG_CORRECTION_FUNC_FAIL ||
         (state_reg & STATE_REG_CORRECTION_MASK) == STATE_REG_CORRECTION_MASK;
}

static uint32_t read_uint24(const uint8_t *frame, uint8_t offset) {
  return encode_uint24(frame[offset], frame[offset + 1], frame[offset + 2]);
}

void HLW8032Component::loop() {
  this->read_available([this](uint8_t c) {
    const uint8_t *frame = this->reader_.feed(c);
    const uint8_t prev = this->prev_byte_;
    this->prev_byte_ = c;
    if (frame == nullptr) {
      if (this->reader_.length() == 1)
        this->state_reg_ = prev;
      return;
    }
    if (is_state_reg(this->state_reg_)) {
      const uint8_t check = sum_bytes(frame + 1, CHECKSUM_REG_OFFSET - 1);
      if (check == frame[CHECKSUM_REG_OFFSET]) {
        this->parse_data_(this->state_reg_, frame);
        // The checksum must not stand in for the next frame's state register if that byte is lost
        this->prev_byte_ = 0;
        return;
      }
      ESP_LOGW(TAG, "Invalid checksum: 0x%02X != 0x%02X", check, frame[CHECKSUM_REG_OFFSET]);
    }
    // The check byte may have been data: resync() realigns on the next one; the state register precedes it
    if (const auto *next = static_cast<const uint8_t *>(memchr(frame + 1, CHECK_REG, FRAME_SIZE - 1)))
      this->state_reg_ = next[-1];
    this->reader_.resync();
  });
}

void HLW8032Component::parse_data_(uint8_t state_reg, const uint8_t *frame) {
  if (state_reg == STATE_REG_CORRECTION_FUNC_FAIL) {
    ESP_LOGE(TAG, "The chip's function of error correction fails.");
    return;
  }

  const bool state_overflow =
      (state_reg & STATE_REG_CORRECTION_MASK) == STATE_REG_CORRECTION_MASK && (state_reg & STATE_REG_OVERFLOW_MASK);
  // Log each change of the overflow state once; 0 means no overflow
  const uint8_t overflow_state_reg = state_overflow ? state_reg : 0;
  if (overflow_state_reg != this->overflow_state_reg_) {
    if (state_overflow) {
      ESP_LOGW(TAG,
               "State REG overflow (0x%02X):\n"
               "  Voltage REG overflows: %s\n"
               "  Current REG overflows: %s\n"
               "  Power REG overflows: %s\n"
               "  Voltage/Current/Power Parameter REGs not usable: %s\n",
               state_reg, YESNO(state_reg & VOLTAGE_OVERFLOW_BIT), YESNO(state_reg & CURRENT_OVERFLOW_BIT),
               YESNO(state_reg & POWER_OVERFLOW_BIT), YESNO(state_reg & PARAM_REG_USABLE_BIT));
    } else {
      ESP_LOGD(TAG, "State REG overflow cleared (0x%02X)", state_reg);
    }
    this->overflow_state_reg_ = overflow_state_reg;
  }

  // Parse data frame
  uint32_t voltage_parameter = read_uint24(frame, VOLTAGE_PARAM_OFFSET);
  uint32_t voltage_reg = read_uint24(frame, VOLTAGE_REG_OFFSET);
  uint32_t current_parameter = read_uint24(frame, CURRENT_PARAM_OFFSET);
  uint32_t current_reg = read_uint24(frame, CURRENT_REG_OFFSET);
  uint32_t power_parameter = read_uint24(frame, POWER_PARAM_OFFSET);
  uint32_t power_reg = read_uint24(frame, POWER_REG_OFFSET);
  uint8_t data_update_register = frame[DATA_UPDATE_REG_OFFSET];

  bool have_power = data_update_register & HAVE_POWER_BIT;
  bool have_current = data_update_register & HAVE_CURRENT_BIT;
  bool have_voltage = data_update_register & HAVE_VOLTAGE_BIT;

  if (state_overflow) {
    if (state_reg & VOLTAGE_OVERFLOW_BIT) {
      have_voltage = false;
    }
    if (state_reg & CURRENT_OVERFLOW_BIT) {
      have_current = false;
    }
    if (state_reg & POWER_OVERFLOW_BIT) {
      have_power = false;
    }

    if (state_reg & PARAM_REG_USABLE_BIT) {
      return;
    }
  }

  ESP_LOGVV(TAG,
            "Parsed data:\n"
            "  Voltage: Parameter REG 0x%06" PRIX32 ", REG 0x%06" PRIX32 "\n"
            "  Current: Parameter REG 0x%06" PRIX32 ", REG 0x%06" PRIX32 "\n"
            "  Power: Parameter REG 0x%06" PRIX32 ", REG 0x%06" PRIX32 "\n"
            "  Data Update: REG 0x%02" PRIX8 "\n",
            voltage_parameter, voltage_reg, current_parameter, current_reg, power_parameter, power_reg,
            data_update_register);

  float voltage = 0.0f;
  if (have_voltage && voltage_reg) {
    voltage = float(voltage_parameter) * this->voltage_divider_ / float(voltage_reg);
  }
  PUBLISH_STATE(this->voltage_sensor_, voltage);

  float power = 0.0f;
  if (have_power && power_reg) {
    power = (float(power_parameter) / float(power_reg)) * this->voltage_divider_ * this->current_multiplier_;
  }
  PUBLISH_STATE(this->power_sensor_, power);

  // Below 50 mA the current register reads noise; gated on power like cse7766, so a low-PF load reads 0 A
  const bool current_measurable = have_power && voltage > 1.0f && power > MIN_CURRENT_A * voltage;
  float current = 0.0f;
  if (have_current && current_reg && current_measurable) {
    current = float(current_parameter) * this->current_multiplier_ / float(current_reg);
  }
  PUBLISH_STATE(this->current_sensor_, current);

  const float apparent_power = voltage * current;
  PUBLISH_STATE(this->apparent_power_sensor_, apparent_power);

  // Power refreshes every PF pulse but current only every ~2 s, so publish the power factor only on a fresh
  // current (a current-register change) or on recovery from an unavailable measurement, to avoid pairing a
  // fresh power with a stale current. While the current is not measurable, publish NAN (1.0 with no load).
  const bool current_available = have_current && current_reg && current_measurable;
  float pf = NAN;
  if (current_available) {
    const bool current_refreshed = current_reg != this->last_current_reg_;
    this->last_current_reg_ = current_reg;
    // Publish on a register refresh, or on recovery from an unavailable measurement, so a held NAN does not
    // persist when the current becomes measurable again with an unchanged register value
    if (current_refreshed || !this->last_current_available_) {
      if (apparent_power > 0) {
        pf = power / apparent_power;
        if (pf > 1) {
          // Noise near the resolution limit pushes PF past 1 on most resistive-load frames
          ESP_LOGV(TAG, "Power factor %.4f above 1, clamped", pf);
          pf = 1.0f;
        }
      }
      PUBLISH_STATE(this->power_factor_sensor_, pf);
    }
    this->last_current_available_ = true;
  } else {
    this->last_current_available_ = false;
    if (have_power && power == 0) {
      // No load, report ideal power factor
      pf = 1.0f;
    }
    PUBLISH_STATE(this->power_factor_sensor_, pf);
  }
}

void HLW8032Component::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Configuration:\n"
                "  Current resistor: %.1f mΩ\n"
                "  Voltage Divider: %.3f",
                1.0f / this->current_multiplier_, this->voltage_divider_);
  LOG_SENSOR("  ", "Voltage", this->voltage_sensor_);
  LOG_SENSOR("  ", "Current", this->current_sensor_);
  LOG_SENSOR("  ", "Power", this->power_sensor_);
  LOG_SENSOR("  ", "Apparent Power", this->apparent_power_sensor_);
  LOG_SENSOR("  ", "Power Factor", this->power_factor_sensor_);
}
}  // namespace esphome::hlw8032
