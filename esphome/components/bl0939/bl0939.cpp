#include "bl0939.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"
#include <cinttypes>
#include <cmath>

namespace esphome::bl0939 {

ESPHOME_LOG_TAG(TAG, "bl0939");

// https://www.belling.com.cn/media/file_object/bel_product/BL0939/datasheet/BL0939_V1.2_cn.pdf
// (unfortunately chinese, but the protocol can be understood with some translation tool)
static constexpr uint8_t BL0939_READ_COMMAND = 0x55;  // 0x5{A4,A3,A2,A1}
static constexpr uint8_t BL0939_FULL_PACKET = 0xAA;
static constexpr uint8_t BL0939_PACKET_HEADER = 0x55;

static constexpr uint8_t BL0939_WRITE_COMMAND = 0xA5;  // 0xA{A4,A3,A2,A1}
static constexpr uint8_t BL0939_REG_A_CORNER = 0x0C;
static constexpr uint8_t BL0939_REG_B_CORNER = 0x0D;
static constexpr uint8_t BL0939_REG_IA_FAST_RMS_CTRL = 0x10;
static constexpr uint8_t BL0939_REG_IB_FAST_RMS_CTRL = 0x1E;
static constexpr uint8_t BL0939_REG_WA_CREEP = 0x17;
static constexpr uint8_t BL0939_REG_MODE = 0x18;
static constexpr uint8_t BL0939_REG_SOFT_RESET = 0x19;
static constexpr uint8_t BL0939_REG_USR_WRPROT = 0x1A;
static constexpr uint8_t BL0939_REG_TPS_CTRL = 0x1B;

// MODE as written by the init sequence (CF pin as alarm output) with AC_FREQ_SEL (bit 9) set for 60 Hz mains.
static constexpr uint8_t BL0939_MODE_60HZ_MIDDLE = 0x12;

static constexpr size_t BL0939_REGISTER_ANSWER_SIZE = 4;

// A full read (packet plus both phase angle registers) takes about 150 ms at 4800 baud.
static constexpr uint32_t READ_TIMEOUT_ID = 0;
static constexpr uint32_t READ_TIMEOUT_MS = 500;

static constexpr uint8_t BL0939_INIT[6][6] PROGMEM = {
    // Reset to default
    {BL0939_WRITE_COMMAND, BL0939_REG_SOFT_RESET, 0x5A, 0x5A, 0x5A, 0x33},
    // Enable User Operation Write
    {BL0939_WRITE_COMMAND, BL0939_REG_USR_WRPROT, 0x55, 0x00, 0x00, 0xEB},
    // 0x0100 = CF_UNABLE energy pulse, AC_FREQ_SEL 50Hz, RMS_UPDATE_SEL 800mS
    {BL0939_WRITE_COMMAND, BL0939_REG_MODE, 0x00, 0x10, 0x00, 0x32},
    // 0x47FF = Over-current and leakage alarm on, Automatic temperature measurement, Interval 100mS
    {BL0939_WRITE_COMMAND, BL0939_REG_TPS_CTRL, 0xFF, 0x47, 0x00, 0xF9},
    // 0x181C = Half cycle, Fast RMS threshold 6172
    {BL0939_WRITE_COMMAND, BL0939_REG_IA_FAST_RMS_CTRL, 0x1C, 0x18, 0x00, 0x16},
    // 0x181C = Half cycle, Fast RMS threshold 6172
    {BL0939_WRITE_COMMAND, BL0939_REG_IB_FAST_RMS_CTRL, 0x1C, 0x18, 0x00, 0x08}};

// Power factor is active power over apparent power. With no load at all (the chip's anti-creep zeroes both),
// it is reported as 1, as the cse7766 does.
static float power_factor(float active_power, float apparent_power) {
  if (apparent_power > 0.0f)
    return clamp(active_power / apparent_power, -1.0f, 1.0f);
  return active_power == 0.0f ? 1.0f : NAN;
}

void BL0939::loop() {
  switch (this->read_state_) {
    case BL0939ReadState::BL0939_READ_STATE_IDLE:
      this->disable_loop();
      break;
    case BL0939ReadState::BL0939_READ_STATE_PACKET:
      // Wait for the whole packet: a blocking read would stall the loop for about 75 ms at 4800 baud.
      if (this->available() < sizeof(DataPacket))
        return;
      if (!this->read_packet_()) {
        this->finish_read_(false);
      } else if (this->phase_angle_1_sensor_ != nullptr) {
        this->request_register_(BL0939_REG_A_CORNER, BL0939ReadState::BL0939_READ_STATE_A_CORNER);
      } else {
        this->request_corner_b_or_finish_();
      }
      break;
    case BL0939ReadState::BL0939_READ_STATE_A_CORNER:
      if (this->available() < BL0939_REGISTER_ANSWER_SIZE)
        return;
      if (this->read_corner_(BL0939_REG_A_CORNER, 1, this->phase_angle_1_sensor_)) {
        this->request_corner_b_or_finish_();
      } else {
        this->finish_read_(false);
      }
      break;
    case BL0939ReadState::BL0939_READ_STATE_B_CORNER:
      if (this->available() < BL0939_REGISTER_ANSWER_SIZE)
        return;
      this->finish_read_(this->read_corner_(BL0939_REG_B_CORNER, 2, this->phase_angle_2_sensor_));
      break;
  }
}

void BL0939::request_corner_b_or_finish_() {
  if (this->phase_angle_2_sensor_ != nullptr) {
    this->request_register_(BL0939_REG_B_CORNER, BL0939ReadState::BL0939_READ_STATE_B_CORNER);
  } else {
    this->finish_read_(true);
  }
}

void BL0939::finish_read_(bool ok) {
  this->cancel_timeout(READ_TIMEOUT_ID);
  this->status_comm_result(ok);
  this->read_state_ = BL0939ReadState::BL0939_READ_STATE_IDLE;
  this->disable_loop();
}

bool BL0939::read_packet_() {
  DataPacket buffer;
  this->read_array(buffer.raw, sizeof(buffer.raw));
  if (!validate_checksum(&buffer))
    return false;
  this->received_package_(&buffer);
  return true;
}

// Reads a register answer: data low, middle, high, checksum.
bool BL0939::read_corner_(uint8_t reg, uint8_t channel_bit, sensor::Sensor *phase_angle_sensor) {
  uint8_t answer[BL0939_REGISTER_ANSWER_SIZE];
  this->read_array(answer, sizeof(answer));
  const uint8_t checksum = sum_bytes(answer, 3, BL0939_READ_COMMAND + reg) ^ 0xFF;
  if (checksum != answer[3]) {
    ESP_LOGW(TAG, "Register 0x%02X invalid checksum! 0x%02X != 0x%02X", reg, checksum, answer[3]);
    return false;
  }
  float angle = NAN;
  if (this->channels_with_current_ & channel_bit) {
    angle = encode_uint16(answer[1], answer[0]) * (360.0f * this->line_frequency_ / BL0939_CORNER_CLOCK_HZ);
    // The register counts over a whole mains period, so 0 to 360 degrees; report -180 to 180.
    if (angle > 180.0f)
      angle -= 360.0f;
  }
  ESP_LOGV(TAG, "Register 0x%02X: phase angle %f°", reg, angle);
  PUBLISH_STATE(phase_angle_sensor, angle);
  return true;
}

void BL0939::request_register_(uint8_t reg, BL0939ReadState next_state) {
  const uint8_t request[2] = {BL0939_READ_COMMAND, reg};
  this->write_array(request, sizeof(request));
  this->read_state_ = next_state;
}

bool BL0939::validate_checksum(const DataPacket *data) {
  // Whole package but checksum
  const uint8_t checksum = sum_bytes(data->raw, sizeof(data->raw) - 1, BL0939_READ_COMMAND) ^ 0xFF;
  if (checksum != data->checksum) {
    ESP_LOGW(TAG, "BL0939 invalid checksum! 0x%02X != 0x%02X", checksum, data->checksum);
  }
  return checksum == data->checksum;
}

void BL0939::update() {
  if (this->read_state_ != BL0939ReadState::BL0939_READ_STATE_IDLE) {
    ESP_LOGV(TAG, "Previous read still running, skipping this update");
    return;
  }
  this->discard_available();
  this->request_register_(BL0939_FULL_PACKET, BL0939ReadState::BL0939_READ_STATE_PACKET);
  this->set_timeout(READ_TIMEOUT_ID, READ_TIMEOUT_MS, [this]() {
    ESP_LOGW(TAG, "No complete answer from BL0939");
    this->discard_available();
    this->finish_read_(false);
  });
  this->enable_loop();
}

void BL0939::write_register_(uint8_t reg, uint8_t low, uint8_t middle, uint8_t high) {
  uint8_t cmd[6] = {BL0939_WRITE_COMMAND, reg, low, middle, high, 0x00};
  cmd[5] = sum_bytes(cmd, sizeof(cmd) - 1) ^ 0xFF;
  this->write_array(cmd, sizeof(cmd));
  delay(1);
}

void BL0939::setup() {
  uint8_t cmd[sizeof(BL0939_INIT[0])];
  for (const auto *i : BL0939_INIT) {
    progmem_memcpy(cmd, i, sizeof(cmd));
    this->write_array(cmd, sizeof(cmd));
    delay(1);
  }
  if (this->anti_creep_threshold_ != BL0939_DEFAULT_ANTI_CREEP_THRESHOLD)
    this->write_register_(BL0939_REG_WA_CREEP, this->anti_creep_threshold_, 0x00, 0x00);
  if (this->line_frequency_ == 60)
    this->write_register_(BL0939_REG_MODE, 0x00, BL0939_MODE_60HZ_MIDDLE, 0x00);
  this->flush();
}

void BL0939::received_package_(const DataPacket *data) {
  // Bad header
  if (data->frame_header != BL0939_PACKET_HEADER) {
    ESP_LOGI(TAG, "Invalid data. Header mismatch: %d", data->frame_header);
    return;
  }

  float v_rms = (float) to_uint32_t(data->v_rms) / voltage_reference_;
  float ia_rms = (float) to_uint32_t(data->ia_rms) / current_reference_;
  float ib_rms = (float) to_uint32_t(data->ib_rms) / current_reference_;
  float a_watt = (float) to_int32_t(data->a_watt) / power_reference_;
  float b_watt = (float) to_int32_t(data->b_watt) / power_reference_;
  int32_t cfa_cnt = to_int32_t(data->cfa_cnt);
  int32_t cfb_cnt = to_int32_t(data->cfb_cnt);
  float a_energy_consumption = (float) cfa_cnt / energy_reference_;
  float b_energy_consumption = (float) cfb_cnt / energy_reference_;
  float total_energy_consumption = a_energy_consumption + b_energy_consumption;

  PUBLISH_STATE(this->voltage_sensor_, v_rms);
  PUBLISH_STATE(this->current_1_sensor_, ia_rms);
  PUBLISH_STATE(this->current_2_sensor_, ib_rms);
  PUBLISH_STATE(this->active_power_1_sensor_, a_watt);
  PUBLISH_STATE(this->active_power_2_sensor_, b_watt);
  PUBLISH_STATE(this->energy_1_sensor_, a_energy_consumption);
  PUBLISH_STATE(this->energy_2_sensor_, b_energy_consumption);
  PUBLISH_STATE(this->energy_total_sensor_, total_energy_consumption);
  if (this->power_factor_1_sensor_ != nullptr)
    this->power_factor_1_sensor_->publish_state(power_factor(a_watt, v_rms * ia_rms));
  if (this->power_factor_2_sensor_ != nullptr)
    this->power_factor_2_sensor_->publish_state(power_factor(b_watt, v_rms * ib_rms));
  this->channels_with_current_ = (ia_rms > 0.0f ? 1 : 0) | (ib_rms > 0.0f ? 2 : 0);

  if (this->internal_temperature_sensor_ != nullptr) {
    const uint16_t raw_temperature = encode_uint16(data->tps1.h, data->tps1.l) & 0x3FF;
    // Datasheet temperature conversion: Tx = (170 / 448) * (TB / 2 - 32) - 45.
    const float temperature = (170.0f / 448.0f) * (raw_temperature / 2.0f - 32.0f) - 45.0f;
    this->internal_temperature_sensor_->publish_state(temperature);
  }

  ESP_LOGV(TAG,
           "BL0939: U %fV, I1 %fA, I2 %fA, P1 %fW, P2 %fW, CntA %" PRId32 ", CntB %" PRId32 ", ∫P1 %fkWh, ∫P2 %fkWh",
           v_rms, ia_rms, ib_rms, a_watt, b_watt, cfa_cnt, cfb_cnt, a_energy_consumption, b_energy_consumption);
}

void BL0939::dump_config() {  // NOLINT(readability-function-cognitive-complexity)
  ESP_LOGCONFIG(TAG,
                "BL0939:\n"
                "  Mode: %s\n"
                "  Line frequency: %u Hz\n"
                "  Anti-creep threshold: %u",
                this->mode_ == BL0939Mode::BL0939_MODE_CURRENT_TRANSFORMER ? LOG_STR_LITERAL("current_transformer")
                                                                           : LOG_STR_LITERAL("direct"),
                this->line_frequency_, this->anti_creep_threshold_);
  LOG_SENSOR("", "Voltage", this->voltage_sensor_);
  LOG_SENSOR("", "Current 1", this->current_1_sensor_);
  LOG_SENSOR("", "Current 2", this->current_2_sensor_);
  LOG_SENSOR("", "Power 1", this->active_power_1_sensor_);
  LOG_SENSOR("", "Power 2", this->active_power_2_sensor_);
  LOG_SENSOR("", "Energy 1", this->energy_1_sensor_);
  LOG_SENSOR("", "Energy 2", this->energy_2_sensor_);
  LOG_SENSOR("", "Energy sum", this->energy_total_sensor_);
  LOG_SENSOR("", "Internal Temperature", this->internal_temperature_sensor_);
  LOG_SENSOR("", "Phase Angle 1", this->phase_angle_1_sensor_);
  LOG_SENSOR("", "Phase Angle 2", this->phase_angle_2_sensor_);
  LOG_SENSOR("", "Power Factor 1", this->power_factor_1_sensor_);
  LOG_SENSOR("", "Power Factor 2", this->power_factor_2_sensor_);
}

uint32_t BL0939::to_uint32_t(ube24_t input) { return encode_uint24(input.h, input.m, input.l); }

int32_t BL0939::to_int32_t(sbe24_t input) { return sign_extend<24>(encode_uint24(input.h, input.m, input.l)); }

}  // namespace esphome::bl0939
