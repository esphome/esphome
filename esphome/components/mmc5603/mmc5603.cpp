#include "mmc5603.h"
#include "esphome/core/log.h"

#include <numbers>

namespace esphome::mmc5603 {

ESPHOME_LOG_TAG(TAG, "mmc5603");
static const uint8_t MMC5603_ADDRESS = 0x30;
static const uint8_t MMC56X3_PRODUCT_ID = 0x39;

static const uint8_t MMC56X3_DEFAULT_ADDRESS = 0x30;
static const uint8_t MMC56X3_CHIP_ID = 0x10;

static const uint8_t MMC56X3_ADDR_XOUT0 = 0x00;
static const uint8_t MMC56X3_ADDR_XOUT1 = 0x01;
static const uint8_t MMC56X3_ADDR_XOUT2 = 0x06;

static const uint8_t MMC56X3_ADDR_YOUT0 = 0x02;
static const uint8_t MMC56X3_ADDR_YOUT1 = 0x03;
static const uint8_t MMC56X3_ADDR_YOUT2 = 0x07;

static const uint8_t MMC56X3_ADDR_ZOUT0 = 0x04;
static const uint8_t MMC56X3_ADDR_ZOUT1 = 0x05;
static const uint8_t MMC56X3_ADDR_ZOUT2 = 0x08;

static const uint8_t MMC56X3_OUT_TEMP = 0x09;
static const uint8_t MMC56X3_STATUS_REG = 0x18;
static const uint8_t MMC56X3_CTRL0_REG = 0x1B;
static const uint8_t MMC56X3_CTRL1_REG = 0x1C;
static const uint8_t MMC56X3_CTRL2_REG = 0x1D;
static const uint8_t MMC5603_ODR_REG = 0x1A;

static const uint8_t MMC56X3_STATUS_MEAS_M_DONE = 0x40;
// Measurement time is 6.6 ms at BW=00 (datasheet tTM); leave some margin.
static const uint32_t MMC56X3_MEASUREMENT_TIME_MS = 10;

void MMC5603Component::setup() {
  // Some chips report 0 instead of MMC56X3_CHIP_ID (0x10), so bit 4 is ignored
  if (!this->check_chip_id(this, MMC56X3_PRODUCT_ID, 0x00, static_cast<uint8_t>(~MMC56X3_CHIP_ID)))
    return;

  // turn on set bit
  if (!this->setup_check(this->write_byte(MMC56X3_CTRL1_REG, 0x80), LOG_STR("Control 1 failed for set bit")))
    return;

  // turn on set bit
  if (!this->setup_check(this->write_byte(MMC56X3_CTRL0_REG, 0x08), LOG_STR("Control 0 failed for set bit")))
    return;

  if (!this->setup_check(this->write_byte(MMC56X3_CTRL0_REG, 0x10)))
    return;

  uint8_t ctrl_2 = 0;

  ctrl_2 &= ~0x10;  // turn off cmm_en bit
  if (!this->setup_check(this->write_byte(MMC56X3_CTRL2_REG, ctrl_2)))
    return;
}
void MMC5603Component::dump_config() {
  ESP_LOGCONFIG(TAG, "MMC5603:");
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
  ESP_LOGCONFIG(TAG, "  Auto set/reset: %s", ONOFF(this->auto_set_reset_));

  LOG_SENSOR("  ", "X Axis", this->field_strength_x_sensor_);
  LOG_SENSOR("  ", "Y Axis", this->field_strength_y_sensor_);
  LOG_SENSOR("  ", "Z Axis", this->field_strength_z_sensor_);
  LOG_SENSOR("  ", "Heading", this->heading_sensor_);
}

void MMC5603Component::update() {
  // Starting another measurement would clear Meas_m_done before the pending read sees it.
  if (this->read_pending_)
    return;
  uint8_t ctrl0 = (this->auto_set_reset_) ? 0x21 : 0x01;
  if (!this->status_comm_check(this->write_byte(MMC56X3_CTRL0_REG, ctrl0)))
    return;
  // The output registers hold the new data only once the measurement is done.
  this->read_pending_ = true;
  this->set_timeout(MMC56X3_MEASUREMENT_TIME_MS, [this]() {
    this->read_pending_ = false;
    this->read_measurement_();
  });
}

void MMC5603Component::read_measurement_() {
  uint8_t status = 0;
  if (!this->status_comm_check(this->read_byte(MMC56X3_STATUS_REG, &status)))
    return;
  if ((status & MMC56X3_STATUS_MEAS_M_DONE) == 0) {
    this->status_set_warning(LOG_STR("Measurement not done"));
    return;
  }

  uint8_t buffer[9] = {0};

  if (!this->status_comm_check(this->read_byte(MMC56X3_ADDR_XOUT0, &buffer[0]) &&
                               this->read_byte(MMC56X3_ADDR_XOUT1, &buffer[1]) &&
                               this->read_byte(MMC56X3_ADDR_XOUT2, &buffer[2])))
    return;

  if (!this->status_comm_check(this->read_byte(MMC56X3_ADDR_YOUT0, &buffer[3]) &&
                               this->read_byte(MMC56X3_ADDR_YOUT1, &buffer[4]) &&
                               this->read_byte(MMC56X3_ADDR_YOUT2, &buffer[5])))
    return;

  if (!this->status_comm_result(this->read_byte(MMC56X3_ADDR_ZOUT0, &buffer[6]) &&
                                this->read_byte(MMC56X3_ADDR_ZOUT1, &buffer[7]) &&
                                this->read_byte(MMC56X3_ADDR_ZOUT2, &buffer[8])))
    return;

  int32_t raw_x = 0;
  raw_x |= buffer[0] << 12;
  raw_x |= buffer[1] << 4;
  raw_x |= buffer[2] & 0x0F;

  const float x = 0.00625 * (raw_x - 524288);

  int32_t raw_y = 0;
  raw_y |= buffer[3] << 12;
  raw_y |= buffer[4] << 4;
  raw_y |= buffer[5] & 0x0F;

  const float y = 0.00625 * (raw_y - 524288);

  int32_t raw_z = 0;
  raw_z |= buffer[6] << 12;
  raw_z |= buffer[7] << 4;
  raw_z |= buffer[8] & 0x0F;

  const float z = 0.00625 * (raw_z - 524288);

  const float heading = atan2f(0.0f - x, y) * 180.0f / std::numbers::pi_v<float>;
  ESP_LOGD(TAG, "Got x=%0.02fµT y=%0.02fµT z=%0.02fµT heading=%0.01f°", x, y, z, heading);

  PUBLISH_STATE(this->field_strength_x_sensor_, x);
  PUBLISH_STATE(this->field_strength_y_sensor_, y);
  PUBLISH_STATE(this->field_strength_z_sensor_, z);
  PUBLISH_STATE(this->heading_sensor_, heading);
}

}  // namespace esphome::mmc5603
