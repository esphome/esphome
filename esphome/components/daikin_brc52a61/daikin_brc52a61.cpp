#include "daikin_brc52a61.h"
#include "esphome/components/remote_base/remote_base.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::daikin_brc52a61 {

using climate_ir::from_ir_code;
using climate_ir::IRCode;
using climate_ir::to_ir_code;

static constexpr uint8_t MODE_AUTO = 0x00;
static constexpr uint8_t MODE_DRY = 0x01;
static constexpr uint8_t MODE_COOL = 0x02;
static constexpr uint8_t MODE_FAN = 0x04;
static constexpr uint8_t MODE_HEAT = 0x08;

static constexpr uint8_t FAN_AUTO = 0x01;
static constexpr uint8_t FAN_HIGH = 0x02;
static constexpr uint8_t FAN_MEDIUM = 0x04;
static constexpr uint8_t FAN_LOW = 0x08;
static constexpr uint8_t FAN_QUIET = 0x09;
static constexpr uint8_t FAN_TURBO = 0x03;

static constexpr IRCode MODES[] PROGMEM = {
    {climate::CLIMATE_MODE_HEAT_COOL, MODE_AUTO}, {climate::CLIMATE_MODE_COOL, MODE_COOL},
    {climate::CLIMATE_MODE_HEAT, MODE_HEAT},      {climate::CLIMATE_MODE_FAN_ONLY, MODE_FAN},
    {climate::CLIMATE_MODE_DRY, MODE_DRY},
};
// Turbo, after high, is read as high and never sent.
static constexpr IRCode FANS[] PROGMEM = {
    {climate::CLIMATE_FAN_AUTO, FAN_AUTO}, {climate::CLIMATE_FAN_QUIET, FAN_QUIET},
    {climate::CLIMATE_FAN_LOW, FAN_LOW},   {climate::CLIMATE_FAN_MEDIUM, FAN_MEDIUM},
    {climate::CLIMATE_FAN_HIGH, FAN_HIGH}, {climate::CLIMATE_FAN_HIGH, FAN_TURBO},
};

static constexpr uint32_t IR_FREQUENCY = 38000;
static constexpr uint32_t PRE_MARK = 9800;
static constexpr uint32_t PRE_SPACE = 9800;
static constexpr uint32_t HEADER_MARK = 4600;
static constexpr uint32_t HEADER_SPACE = 2500;
static constexpr uint32_t BIT_MARK = 400;
static constexpr remote_base::BitTimings BIT_TIMINGS{.bit_mark = BIT_MARK, .one_space = 920, .zero_space = 340};
static constexpr uint32_t FOOTER_MARK = 4600;
static constexpr uint32_t FOOTER_SPACE = 20000;

// Frame: magic, fan << 4 | mode, minutes, hours (BCD), on timer, off timer, temperature (BCD), checksum << 4 | flags.
static constexpr uint8_t FRAME_SIZE = 8;
static constexpr uint8_t FRAME_MAGIC = 0x16;
static constexpr uint8_t TIMER_ARMED = 0x80;
static constexpr uint8_t FLAG_SWING = 0x01;
static constexpr uint8_t FLAGS_DEFAULT = 0x04;
static constexpr uint8_t FLAG_POWER_TOGGLE = 0x08;
// Two preamble items, the header, 8 bits per byte, and the footer mark, space and mark.
static constexpr uint32_t TRANSMIT_ITEMS = 2 * 2 + 2 + FRAME_SIZE * 8 * 2 + 3;

// Sum of every nibble except the checksum in the high nibble of the last byte.
static uint8_t checksum(const uint8_t *frame) {
  uint8_t sum = low_nibble(frame[FRAME_SIZE - 1]);
  for (uint8_t i = 0; i < FRAME_SIZE - 1; i++) {
    sum += high_nibble(frame[i]) + low_nibble(frame[i]);
  }
  return low_nibble(sum);
}

// Whether the timer byte is armed for the frame's own clock time, so the unit acts on it at once.
static bool timer_fires_now(const uint8_t *frame, uint8_t timer) {
  const uint16_t timer_min = bcd_to_uint8(timer & 0x3F) * 60 + ((timer & 0x40) ? 30 : 0);
  return (timer & TIMER_ARMED) != 0 && timer_min == bcd_to_uint8(frame[3]) * 60 + bcd_to_uint8(frame[2]);
}

void DaikinBrc52a61Climate::transmit_state() {
  uint8_t frame[FRAME_SIZE] = {};
  frame[0] = FRAME_MAGIC;
  frame[1] = (to_ir_code(FANS, this->fan_mode.value_or(climate::CLIMATE_FAN_AUTO), FAN_AUTO) << 4) |
             to_ir_code(MODES, this->mode, MODE_AUTO);
  // An on or off timer at the clock's 00:00 sets the power state; the power button only toggles it.
  frame[this->mode != climate::CLIMATE_MODE_OFF ? 4 : 5] = TIMER_ARMED;
  frame[6] = uint8_to_bcd(
      static_cast<uint8_t>(roundf(clamp<float>(this->target_temperature, DAIKIN_TEMP_MIN, DAIKIN_TEMP_MAX))));
  frame[7] = FLAGS_DEFAULT | (this->swing_mode == climate::CLIMATE_SWING_VERTICAL ? FLAG_SWING : 0);
  frame[7] |= checksum(frame) << 4;

  auto transmit = this->transmitter_->transmit();
  auto *data = transmit.get_data();
  data->set_carrier_frequency(IR_FREQUENCY);
  data->reserve(TRANSMIT_ITEMS);
  data->item(PRE_MARK, PRE_SPACE);
  data->item(PRE_MARK, PRE_SPACE);
  data->item(HEADER_MARK, HEADER_SPACE);
  data->item_bytes<BIT_TIMINGS>(frame, FRAME_SIZE);
  data->item(BIT_MARK, FOOTER_SPACE);
  data->mark(FOOTER_MARK);
  transmit.perform();
}

bool DaikinBrc52a61Climate::on_receive(remote_base::RemoteReceiveData data) {
  uint8_t frame[FRAME_SIZE];
  if (!data.expect_item(PRE_MARK, PRE_SPACE) || !data.expect_item(PRE_MARK, PRE_SPACE) ||
      !data.expect_item(HEADER_MARK, HEADER_SPACE) || !data.expect_bytes<BIT_TIMINGS>(frame, FRAME_SIZE) ||
      frame[0] != FRAME_MAGIC || high_nibble(frame[7]) != checksum(frame)) {
    return false;
  }

  // Power is set by a timer that fires at once, as this component sends it, or flipped by the remote's power button.
  bool on = this->mode != climate::CLIMATE_MODE_OFF;
  if (timer_fires_now(frame, frame[4])) {
    on = true;
  } else if (timer_fires_now(frame, frame[5])) {
    on = false;
  } else if (frame[7] & FLAG_POWER_TOGGLE) {
    on = !on;
  }
  this->mode =
      on ? from_ir_code(MODES, low_nibble(frame[1]), climate::CLIMATE_MODE_HEAT_COOL) : climate::CLIMATE_MODE_OFF;
  this->fan_mode = from_ir_code(FANS, high_nibble(frame[1]), climate::CLIMATE_FAN_AUTO);
  this->target_temperature = bcd_to_uint8(frame[6]);
  this->swing_mode = (frame[7] & FLAG_SWING) ? climate::CLIMATE_SWING_VERTICAL : climate::CLIMATE_SWING_OFF;
  this->publish_state();
  return true;
}

}  // namespace esphome::daikin_brc52a61
