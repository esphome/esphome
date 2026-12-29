#include "tsl2561.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::tsl2561 {

ESPHOME_LOG_TAG(TAG, "tsl2561");

static constexpr uint32_t READ_TIMEOUT_ID = 0;

static const uint8_t TSL2561_COMMAND_BIT = 0x80;
static const uint8_t TSL2561_WORD_BIT = 0x20;
static const uint8_t TSL2561_REGISTER_CONTROL = 0x00;
static const uint8_t TSL2561_REGISTER_TIMING = 0x01;
static const uint8_t TSL2561_REGISTER_ID = 0x0A;
static const uint8_t TSL2561_REGISTER_DATA_0 = 0x0C;
static const uint8_t TSL2561_REGISTER_DATA_1 = 0x0E;

// TAOS059N datasheet, "Calculating Lux". Below the first limit Lux = ch0 x CH0 - ch1 x CH0 x (CH1/CH0)^1.4,
// below each later limit Lux = ch0 x CH0 - ch1 x CH1, and above the last limit it is 0.
struct LuxSegment {
  float max_ratio;
  float ch0;
  float ch1;
};
static constexpr size_t LUX_SEGMENT_COUNT = 4;
static constexpr LuxSegment CS_SEGMENTS[LUX_SEGMENT_COUNT] PROGMEM = {
    {0.52f, 0.0315f, 0.0593f},
    {0.65f, 0.0229f, 0.0291f},
    {0.80f, 0.0157f, 0.0180f},
    {1.30f, 0.00338f, 0.00260f},
};
// T, FN and CL packages
static constexpr LuxSegment T_SEGMENTS[LUX_SEGMENT_COUNT] PROGMEM = {
    {0.50f, 0.0304f, 0.062f},
    {0.61f, 0.0224f, 0.031f},
    {0.80f, 0.0128f, 0.0153f},
    {1.30f, 0.00146f, 0.00112f},
};

void TSL2561Sensor::setup() {
  uint8_t id;
  if (!this->setup_check(this->tsl2561_read_byte(TSL2561_REGISTER_ID, &id)))
    return;

  uint8_t timing;
  if (!this->setup_check(this->tsl2561_read_byte(TSL2561_REGISTER_TIMING, &timing)))
    return;

  timing &= ~0b00010000;
  timing |= this->gain_ == TSL2561_GAIN_16X ? 0b00010000 : 0;

  timing &= ~0b00000011;
  timing |= this->integration_time_ & 0b11;

  this->tsl2561_write_byte(TSL2561_REGISTER_TIMING, timing);
}
void TSL2561Sensor::dump_config() {
  LOG_SENSOR("", "TSL2561", this);
  LOG_I2C_DEVICE(this);

  int gain = this->gain_ == TSL2561_GAIN_1X ? 1 : 16;
  ESP_LOGCONFIG(TAG,
                "  Gain: %dx\n"
                "  Integration Time: %.1f ms",
                gain, this->get_integration_time_ms_());

  LOG_UPDATE_INTERVAL(this);
}
void TSL2561Sensor::update() {
  // Power on
  if (!this->status_comm_check(this->tsl2561_write_byte(TSL2561_REGISTER_CONTROL, 0b00000011)))
    return;

  // Make sure the data is there when we will read it.
  auto timeout = static_cast<uint32_t>(this->get_integration_time_ms_() + 20);

  this->set_timeout(READ_TIMEOUT_ID, timeout, [this]() { this->read_data_(); });
}

// Full scale ADC count for each integration time, from the datasheet: (cycles x 918) / 2 - 2,
// limited to 65535 by the 16 bit data registers
static uint16_t full_scale_count(TSL2561IntegrationTime integration_time) {
  switch (integration_time) {
    case TSL2561_INTEGRATION_14MS:
      return 5047;
    case TSL2561_INTEGRATION_101MS:
      return 37177;
    case TSL2561_INTEGRATION_402MS:
      break;
  }
  return 0xFFFF;
}

float TSL2561Sensor::calculate_lx_(uint16_t ch0, uint16_t ch1) {
  const uint16_t full_scale = full_scale_count(this->integration_time_);
  if ((ch0 >= full_scale) || (ch1 >= full_scale)) {
    ESP_LOGW(TAG, "Sensor is saturated");
    return NAN;
  }

  if (ch0 == 0) {
    ESP_LOGVV(TAG, "No light detected");
    return 0.0f;
  }
  float d0 = ch0, d1 = ch1;
  float ratio = d1 / d0;

  float ms = this->get_integration_time_ms_();
  d0 *= (402.0f / ms);
  d1 *= (402.0f / ms);

  if (this->gain_ == TSL2561_GAIN_1X) {
    d0 *= 16;
    d1 *= 16;
  }

  const LuxSegment *segments = this->package_cs_ ? CS_SEGMENTS : T_SEGMENTS;
  const auto &first = progmem_load(&segments[0]);
  if (ratio < first.max_ratio)
    return first.ch0 * d0 - first.ch1 * d0 * powf(ratio, 1.4f);
  for (size_t i = 1; i < LUX_SEGMENT_COUNT; i++) {
    const auto &segment = progmem_load(&segments[i]);
    if (ratio < segment.max_ratio)
      return segment.ch0 * d0 - segment.ch1 * d1;
  }
  return 0.0f;
}
void TSL2561Sensor::read_data_() {
  uint16_t data1, data0;
  if (!this->status_comm_check(this->tsl2561_read_uint(TSL2561_WORD_BIT | TSL2561_REGISTER_DATA_1, &data1)))
    return;
  if (!this->status_comm_check(this->tsl2561_read_uint(TSL2561_WORD_BIT | TSL2561_REGISTER_DATA_0, &data0)))
    return;
  // Power off
  if (!this->status_comm_result(this->tsl2561_write_byte(TSL2561_REGISTER_CONTROL, 0b00000000)))
    return;

  float lx = this->calculate_lx_(data0, data1);
  ESP_LOGD(TAG, "Got illuminance=%.1flx", lx);
  this->publish_state(lx);
}
float TSL2561Sensor::get_integration_time_ms_() {
  switch (this->integration_time_) {
    case TSL2561_INTEGRATION_14MS:
      return 13.7f;
    case TSL2561_INTEGRATION_101MS:
      return 100.0f;
    case TSL2561_INTEGRATION_402MS:
      return 402.0f;
  }
  return 0.0f;
}

bool TSL2561Sensor::tsl2561_write_byte(uint8_t a_register, uint8_t value) {
  return this->write_byte(a_register | TSL2561_COMMAND_BIT, value);
}
bool TSL2561Sensor::tsl2561_read_uint(uint8_t a_register, uint16_t *value) {
  return this->read_byte_16_le(a_register | TSL2561_COMMAND_BIT, value);
}
bool TSL2561Sensor::tsl2561_read_byte(uint8_t a_register, uint8_t *value) {
  return this->read_byte(a_register | TSL2561_COMMAND_BIT, value);
}

}  // namespace esphome::tsl2561
