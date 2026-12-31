#include "bhi260ap.h"

#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::bhi260ap {

ESPHOME_LOG_TAG(TAG, "bhi260ap");

static constexpr uint32_t POLL_INTERVAL_MS = 10;
static constexpr uint32_t RESET_TIMEOUT_MS = 500;
static constexpr uint32_t BOOT_TIMEOUT_MS = 5000;
// The boot status still shows the state before a command for a short time after it
static constexpr uint32_t COMMAND_SETTLE_MS = 50;

static constexpr float MIN_SAMPLE_RATE = 1.5625f;
static constexpr float MAX_SAMPLE_RATE = 400.0f;

static constexpr size_t COMMAND_HEADER_SIZE = 4;
static constexpr size_t MAX_PAYLOAD_SIZE = 8;

// Data bytes per transfer: a multiple of 4, with room for the register byte in the bus buffer
#if defined(USE_ARDUINO) && !defined(USE_ESP32)
static constexpr size_t MAX_TRANSFER_SIZE = 28;
#else
static constexpr size_t MAX_TRANSFER_SIZE = 252;
#endif

static constexpr uint8_t EVENT_SIZE_XYZ = 7;
static constexpr size_t FIFO_BUFFER_SIZE = 64;

uint8_t event_size(uint8_t id) {
  switch (id) {
    case 0:    // Padding
    case 255:  // Filler
      return 1;
    case 245:  // Timestamp, small delta
    case 251:
      return 2;
    case 246:  // Timestamp, large delta
    case 252:
      return 3;
    case 248:  // Meta event
    case 254:
      return 4;
    case 247:  // Timestamp, full
    case 253:
      return 6;
    case BHI260AP_SENSOR_ACCEL:
    case BHI260AP_SENSOR_GYRO:
      return EVENT_SIZE_XYZ;
    case 250:  // Debug message
      return 18;
    default:
      return 0;
  }
}

void BHI260APComponent::setup() {
  MotionComponent::setup();
  if (!this->check_chip_id(this, BHI260AP_REG_PRODUCT_ID, BHI260AP_PRODUCT_ID))
    return;
  if (!this->setup_check(this->write_byte(BHI260AP_REG_RESET_REQ, 1)))
    return;
  this->enter_state_(BHI260AP_STATE_RESETTING);
}

void BHI260APComponent::enter_state_(BHI260APState state) {
  this->state_ = state;
  this->state_since_ = millis();
  this->last_poll_ = this->state_since_;
}

void BHI260APComponent::loop() {
  if (this->state_ == BHI260AP_STATE_RUNNING) {
    this->disable_loop();
    return;
  }

  if (this->state_ == BHI260AP_STATE_UPLOADING) {
    if (!this->send_firmware_chunk_()) {
      this->high_freq_.stop();
      this->mark_failed(LOG_STR("Firmware upload failed"));
    } else if (this->firmware_sent_ == this->firmware_size_) {
      this->high_freq_.stop();
      this->enter_state_(BHI260AP_STATE_VERIFYING);
    }
    return;
  }

  const uint32_t now = millis();
  if (now - this->last_poll_ < POLL_INTERVAL_MS)
    return;
  this->last_poll_ = now;

  const bool resetting = this->state_ == BHI260AP_STATE_RESETTING;
  const uint32_t elapsed = now - this->state_since_;
  if (!resetting && elapsed < COMMAND_SETTLE_MS)
    return;

  // The chip may not answer while it restarts, so a failed read only counts towards the timeout
  uint8_t status = 0;
  const bool answered = this->read_byte(BHI260AP_REG_BOOT_STATUS, &status);
  if (answered && !resetting && (status & BHI260AP_BOOT_VERIFY_ERROR)) {
    this->mark_failed(LOG_STR("Firmware rejected by the chip"));
    return;
  }
  const uint8_t wanted =
      resetting ? BHI260AP_BOOT_INTERFACE_READY : BHI260AP_BOOT_INTERFACE_READY | BHI260AP_BOOT_VERIFY_DONE;
  bool done = answered && (status & wanted) == wanted;

  if (done && this->state_ == BHI260AP_STATE_BOOTING) {
    // 0 until the firmware runs
    uint8_t version[2];
    done = this->read_bytes(BHI260AP_REG_KERNEL_VERSION, version, sizeof(version)) && (version[0] | version[1]) != 0;
  }

  if (!done) {
    if (elapsed > (resetting ? RESET_TIMEOUT_MS : BOOT_TIMEOUT_MS)) {
      ESP_LOGE(TAG, "Boot status 0x%02X", status);
      this->mark_failed(LOG_STR("Timed out starting the chip"));
    }
    return;
  }

  switch (this->state_) {
    case BHI260AP_STATE_RESETTING:
      this->firmware_sent_ = 0;
      this->high_freq_.start();
      this->enter_state_(BHI260AP_STATE_UPLOADING);
      break;
    case BHI260AP_STATE_VERIFYING:
      if (this->setup_check(this->send_command_(BHI260AP_CMD_BOOT_RAM, nullptr, 0)))
        this->enter_state_(BHI260AP_STATE_BOOTING);
      break;
    default: {
      // Two samples per update keep the FIFO short and the latest sample recent
      const float rate = clamp(2000.0f / this->get_update_interval(), MIN_SAMPLE_RATE, MAX_SAMPLE_RATE);
      // The interrupt line is not used
      if (!this->setup_check(this->write_byte(BHI260AP_REG_HOST_INTERRUPT_CTRL, 0) &&
                             this->configure_sensor_(BHI260AP_SENSOR_ACCEL, this->accel_range_, rate) &&
                             this->configure_sensor_(BHI260AP_SENSOR_GYRO, this->gyro_range_, rate)))
        return;
      this->last_sample_ = now;
      this->enter_state_(BHI260AP_STATE_RUNNING);
      ESP_LOGD(TAG, "Started, sampling at %.1f Hz", rate);
      break;
    }
  }
}

bool BHI260APComponent::send_firmware_chunk_() {
  uint8_t buffer[1 + MAX_TRANSFER_SIZE];
  buffer[0] = BHI260AP_REG_CHAN_CMD;
  size_t used = 1;
  if (this->firmware_sent_ == 0) {
    // This command alone takes its length in 32-bit words
    const size_t words = this->firmware_size_ / 4;
    buffer[used++] = BHI260AP_CMD_UPLOAD_TO_RAM & 0xFF;
    buffer[used++] = BHI260AP_CMD_UPLOAD_TO_RAM >> 8;
    buffer[used++] = words & 0xFF;
    buffer[used++] = words >> 8;
  }
  const size_t size = clamp_at_most(this->firmware_size_ - this->firmware_sent_, sizeof(buffer) - used);
  progmem_memcpy(buffer + used, this->firmware_ + this->firmware_sent_, size);
  if (this->write(buffer, used + size) != i2c::ERROR_OK)
    return false;
  this->firmware_sent_ += size;
  return true;
}

bool BHI260APComponent::send_command_(uint16_t command, const uint8_t *payload, size_t size) {
  uint8_t buffer[COMMAND_HEADER_SIZE + MAX_PAYLOAD_SIZE];
  buffer[0] = command & 0xFF;
  buffer[1] = command >> 8;
  buffer[2] = size;
  buffer[3] = 0;
  if (size != 0)
    std::memcpy(buffer + COMMAND_HEADER_SIZE, payload, size);
  return this->write_register(BHI260AP_REG_CHAN_CMD, buffer, COMMAND_HEADER_SIZE + size) == i2c::ERROR_OK;
}

bool BHI260APComponent::configure_sensor_(uint8_t sensor, uint16_t range, float rate) {
  const uint8_t range_payload[4] = {sensor, static_cast<uint8_t>(range & 0xFF), static_cast<uint8_t>(range >> 8), 0};
  // Sensor, rate as a little-endian float, then a 24-bit latency of 0
  uint8_t rate_payload[8] = {sensor};
  std::memcpy(rate_payload + 1, &rate, sizeof(rate));
  return this->send_command_(BHI260AP_CMD_CHANGE_RANGE, range_payload, sizeof(range_payload)) &&
         this->send_command_(BHI260AP_CMD_CONFIG_SENSOR, rate_payload, sizeof(rate_payload));
}

bool BHI260APComponent::read_fifo_(uint8_t reg) {
  // Each block starts with its length, and must be read to its end
  uint8_t length[2];
  if (!this->read_bytes(reg, length, sizeof(length)))
    return false;
  size_t remaining = encode_value_le<uint16_t>(length);

  uint8_t buffer[FIFO_BUFFER_SIZE];
  size_t held = 0;
  while (remaining != 0) {
    const size_t size = clamp_at_most(remaining, clamp_at_most(sizeof(buffer) - held, MAX_TRANSFER_SIZE));
    if (!this->read_bytes(reg, buffer + held, size))
      return false;
    remaining -= size;
    held += size;
    const size_t used = this->parse_events_(buffer, held);
    held -= used;
    std::memmove(buffer, buffer + used, held);
    App.feed_wdt();
  }
  return true;
}

size_t BHI260APComponent::parse_events_(const uint8_t *data, size_t size) {
  size_t pos = 0;
  while (pos != size) {
    const uint8_t id = data[pos];
    const uint8_t length = event_size(id);
    if (length == 0) {
      ESP_LOGW(TAG, "Unknown event %u", id);
      return size;
    }
    if (length > size - pos)
      break;
    if (id == BHI260AP_SENSOR_ACCEL || id == BHI260AP_SENSOR_GYRO) {
      int16_t *sample = id == BHI260AP_SENSOR_ACCEL ? this->accel_ : this->gyro_;
      for (uint8_t axis = 0; axis != 3; axis++)
        sample[axis] = encode_value_le<int16_t>(data + pos + 1 + 2 * axis);
      (id == BHI260AP_SENSOR_ACCEL ? this->has_accel_ : this->has_gyro_) = true;
      this->last_sample_ = millis();
    }
    pos += length;
  }
  return pos;
}

bool BHI260APComponent::update_data(motion::MotionData &data) {
  if (this->state_ != BHI260AP_STATE_RUNNING)
    return false;
  // The samples are in the non-wakeup FIFO, which stays empty while the wakeup FIFO holds an event
  if (!this->read_fifo_(BHI260AP_REG_CHAN_FIFO_W) || !this->read_fifo_(BHI260AP_REG_CHAN_FIFO_NW)) {
    this->status_set_warning(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
    return false;
  }
  // An update can come between two samples; the last one is then still current
  const uint32_t max_age = clamp_at_least(2 * this->get_update_interval(), 2000U);
  if (millis() - this->last_sample_ > max_age) {
    this->status_set_warning(LOG_STR("No samples"));
    return false;
  }
  if (!this->has_accel_ || !this->has_gyro_)
    return false;
  this->status_clear_warning();

  const float accel_scale = this->accel_range_ / 32768.0f;
  const float gyro_scale = this->gyro_range_ / 32768.0f;
  for (uint8_t axis = 0; axis != 3; axis++) {
    data.acceleration[axis] = this->accel_[axis] * accel_scale;
    data.angular_rate[axis] = this->gyro_[axis] * gyro_scale;
  }
  return true;
}

void BHI260APComponent::dump_config() {
  ESP_LOGCONFIG(TAG,
                "BHI260AP IMU:\n"
                "  Accel range: %ug\n"
                "  Gyro range: %u°/s\n"
                "  Firmware: %u of %u bytes uploaded",
                this->accel_range_, this->gyro_range_, (unsigned) this->firmware_sent_,
                (unsigned) this->firmware_size_);
  LOG_I2C_DEVICE(this);
  if (this->is_failed())
    return;
  uint8_t error = 0;
  if (this->state_ == BHI260AP_STATE_RUNNING && this->read_byte(BHI260AP_REG_ERROR_VALUE, &error) && error != 0) {
    ESP_LOGW(TAG, "  Firmware error 0x%02X", error);
  }
  MotionComponent::dump_config();
}

}  // namespace esphome::bhi260ap
