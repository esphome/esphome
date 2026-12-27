#include "bl0942.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <cinttypes>
#include <cstring>

// Datasheet: https://www.belling.com.cn/media/file_object/bel_product/BL0942/datasheet/BL0942_V1.06_en.pdf

namespace esphome::bl0942 {

ESPHOME_LOG_TAG(TAG, "bl0942");

static const uint8_t BL0942_READ_COMMAND = 0x58;
static const uint8_t BL0942_FULL_PACKET = 0xAA;

static const uint8_t BL0942_WRITE_COMMAND = 0xA8;

static const uint8_t BL0942_REG_I_RMSOS = 0x12;
static const uint8_t BL0942_REG_WA_CREEP = 0x14;
static const uint8_t BL0942_REG_I_FAST_RMS_TH = 0x15;
static const uint8_t BL0942_REG_I_FAST_RMS_CYC = 0x16;
static const uint8_t BL0942_REG_FREQ_CYC = 0x17;
static const uint8_t BL0942_REG_OT_FUNX = 0x18;
static const uint8_t BL0942_REG_MODE = 0x19;
static const uint8_t BL0942_REG_SOFT_RESET = 0x1C;
static const uint8_t BL0942_REG_USR_WRPROT = 0x1D;
static const uint8_t BL0942_REG_TPS_CTRL = 0x1B;

static const uint32_t BL0942_REG_MODE_RESV = 0x03;
static const uint32_t BL0942_REG_MODE_CF_EN = 0x04;
static const uint32_t BL0942_REG_MODE_RMS_UPDATE_SEL = 0x08;
static const uint32_t BL0942_REG_MODE_FAST_RMS_SEL = 0x10;
static const uint32_t BL0942_REG_MODE_AC_FREQ_SEL = 0x20;
static const uint32_t BL0942_REG_MODE_CF_CNT_CLR_SEL = 0x40;
static const uint32_t BL0942_REG_MODE_CF_CNT_ADD_SEL = 0x80;
static const uint32_t BL0942_REG_MODE_UART_RATE_19200 = 0x200;
static const uint32_t BL0942_REG_MODE_UART_RATE_38400 = 0x300;
static const uint32_t BL0942_REG_MODE_DEFAULT =
    BL0942_REG_MODE_RESV | BL0942_REG_MODE_CF_EN | BL0942_REG_MODE_CF_CNT_ADD_SEL;

// Direction of the last energy pulse
static constexpr uint8_t BL0942_STATUS_CF_REVP = 0x01;

static const uint32_t BL0942_REG_SOFT_RESET_MAGIC = 0x5a5a5a;
static const uint32_t BL0942_REG_USR_WRPROT_MAGIC = 0x55;

// A packet arrives over several passes of the loop: 23 bytes of 11 bits take about 53 ms at
// 4800 baud. Take the bytes as they come, and act on a packet only once it is whole.
void BL0942::loop() {
  this->read_available([this](uint8_t c) {
    const uint8_t *frame = this->reader_.feed(c);
    if (frame == nullptr)
      return;
    // The little-endian fields can only be read from a packet which is not const
    DataPacket packet;
    memcpy(&packet, frame, sizeof(packet));
    if (this->validate_checksum_(&packet)) {
      this->received_package_(&packet);
    } else {
      // What looked like the header may have been noise, with the packet starting after it
      this->reader_.resync();
    }
  });
}

bool BL0942::validate_checksum_(DataPacket *data) {
  // Whole package but checksum
  const uint8_t checksum =
      sum_bytes(reinterpret_cast<const uint8_t *>(data), sizeof(*data) - 1, BL0942_READ_COMMAND | this->address_) ^
      0xFF;
  if (checksum != data->checksum) {
    ESP_LOGW(TAG, "BL0942 invalid checksum! 0x%02X != 0x%02X", checksum, data->checksum);
  }
  return checksum == data->checksum;
}

void BL0942::write_reg_(uint8_t reg, uint32_t val) {
  uint8_t pkt[6];

  this->flush();
  pkt[0] = BL0942_WRITE_COMMAND | this->address_;
  pkt[1] = reg;
  pkt[2] = (val & 0xff);
  pkt[3] = (val >> 8) & 0xff;
  pkt[4] = (val >> 16) & 0xff;
  pkt[5] = sum_bytes(pkt, 5) ^ 0xFF;
  this->write_array(pkt, 6);
  delay(1);
}

int BL0942::read_reg_(uint8_t reg) {
  uint8_t resp[4];

  this->write_byte(BL0942_READ_COMMAND | this->address_);
  this->write_byte(reg);
  this->flush();
  if (this->read_array(resp, 4) && resp[3] == (sum_bytes(resp, 3, BL0942_READ_COMMAND + this->address_ + reg) ^ 0xFF))
    return encode_uint24(resp[2], resp[1], resp[0]);
  return -1;
}

void BL0942::update() {
  // Part of a packet which never completed is noise by now, and must not swallow the start of the answer
  this->reader_.reset();
  this->write_byte(BL0942_READ_COMMAND | this->address_);
  this->write_byte(BL0942_FULL_PACKET);
}

void BL0942::setup() {
  // If either current or voltage references are set explicitly by the user,
  // calculate the power reference from it unless that is also explicitly set.
  if ((this->current_reference_set_ || this->voltage_reference_set_) && !this->power_reference_set_) {
    this->power_reference_ = (this->voltage_reference_ * this->current_reference_ * 3537.0f / 305978.0f) / 73989.0f;
    this->power_reference_set_ = true;
  }

  // Similarly for energy reference, if the power reference was set by the user
  // either implicitly or explicitly.
  if (this->power_reference_set_ && !this->energy_reference_set_) {
    this->energy_reference_ = this->power_reference_ * 3600000 / 419430.4f;
    this->energy_reference_set_ = true;
  }

  this->write_reg_(BL0942_REG_USR_WRPROT, BL0942_REG_USR_WRPROT_MAGIC);
  if (this->reset_)
    this->write_reg_(BL0942_REG_SOFT_RESET, BL0942_REG_SOFT_RESET_MAGIC);

  uint32_t mode = BL0942_REG_MODE_DEFAULT;
  mode |= BL0942_REG_MODE_RMS_UPDATE_SEL; /* 800ms refresh time */
  if (this->line_freq_ == LINE_FREQUENCY_60HZ)
    mode |= BL0942_REG_MODE_AC_FREQ_SEL;
  this->write_reg_(BL0942_REG_MODE, mode);

  this->write_reg_(BL0942_REG_USR_WRPROT, 0);

  if (static_cast<uint32_t>(this->read_reg_(BL0942_REG_MODE)) != mode)
    this->status_set_warning(LOG_STR("BL0942 setup failed!"));

  this->flush();
}

// The chip counts the pulses of both directions together. All pulses since the previous packet go to
// the direction of the last one.
void BL0942::count_direction_(uint32_t cf_cnt, bool reverse) {
  // The first packet is only a starting point: the chip may hold an old count of unknown direction
  if (this->last_cf_cnt_ != BL0942_CF_CNT_UNKNOWN) {
    // A drop is a chip reset or a wrap, which look the same. Count from zero, as after a reset: that
    // loses at most one interval at a wrap, where the opposite mistake would add a full counter.
    const uint32_t pulses = cf_cnt >= this->last_cf_cnt_ ? cf_cnt - this->last_cf_cnt_ : cf_cnt;
    (reverse ? this->export_cf_cnt_ : this->import_cf_cnt_) += pulses;
  }
  this->last_cf_cnt_ = cf_cnt;
}

void BL0942::received_package_(DataPacket *data) {
  // cf_cnt wraps at 24 bits; total_increasing on the energy sensor handles the
  // wrap (and any spurious chip resets) downstream.
  uint32_t cf_cnt = (uint24_t) data->cf_cnt;

  float v_rms = (uint24_t) data->v_rms / voltage_reference_;
  float i_rms = (uint24_t) data->i_rms / current_reference_;
  float watt = (int24_t) data->watt / power_reference_;
  float total_energy_consumption = cf_cnt / energy_reference_;
  this->count_direction_(cf_cnt, data->status & BL0942_STATUS_CF_REVP);
  float frequency = data->frequency != 0 ? 1000000.0f / data->frequency : NAN;

  PUBLISH_STATE(this->voltage_sensor_, v_rms);
  PUBLISH_STATE(this->current_sensor_, i_rms);
  PUBLISH_STATE(this->power_sensor_, watt);
  PUBLISH_STATE(this->energy_sensor_, total_energy_consumption);
  PUBLISH_STATE(this->import_active_energy_sensor_, this->import_cf_cnt_ / this->energy_reference_);
  PUBLISH_STATE(this->export_active_energy_sensor_, this->export_cf_cnt_ / this->energy_reference_);
  PUBLISH_STATE(this->frequency_sensor_, frequency);
  this->status_clear_warning();
  ESP_LOGV(TAG, "BL0942: U %fV, I %fA, P %fW, Cnt %" PRId32 ", ∫P %fkWh, frequency %fHz, status 0x%08X", v_rms, i_rms,
           watt, cf_cnt, total_energy_consumption, frequency, data->status);
}

void BL0942::dump_config() {  // NOLINT(readability-function-cognitive-complexity)
  ESP_LOGCONFIG(TAG,
                "BL0942:\n"
                "  Reset: %s\n"
                "  Address: %d\n"
                "  Nominal line frequency: %d Hz\n"
                "  Current reference: %f\n"
                "  Energy reference: %f\n"
                "  Power reference: %f\n"
                "  Voltage reference: %f",
                TRUEFALSE(this->reset_), this->address_, this->line_freq_, this->current_reference_,
                this->energy_reference_, this->power_reference_, this->voltage_reference_);
  LOG_SENSOR("", "Voltage", this->voltage_sensor_);
  LOG_SENSOR("", "Current", this->current_sensor_);
  LOG_SENSOR("", "Power", this->power_sensor_);
  LOG_SENSOR("", "Energy", this->energy_sensor_);
  LOG_SENSOR("", "Import active energy", this->import_active_energy_sensor_);
  LOG_SENSOR("", "Export active energy", this->export_active_energy_sensor_);
  LOG_SENSOR("", "Frequency", this->frequency_sensor_);
}

}  // namespace esphome::bl0942
