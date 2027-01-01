#include "bhi260ap.h"

#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::bhi260ap {

ESPHOME_LOG_TAG(TAG, "bhi260ap");

static constexpr uint32_t RESET_TIMEOUT_MS = 500;
static constexpr uint32_t BOOT_TIMEOUT_MS = 5000;

static constexpr float MIN_SAMPLE_RATE = 1.5625f;

static constexpr size_t COMMAND_HEADER_SIZE = 4;
static constexpr size_t MAX_PAYLOAD_SIZE = 8;

static constexpr uint8_t MAX_START_ATTEMPTS = 3;
static constexpr uint32_t FIFO_INTERVAL_ID = 0;

// Data bytes per transfer: a multiple of 4, with room for the register byte in the bus buffer. 128 take 25 ms at 50 kHz
#if defined(USE_ARDUINO) && !defined(USE_ESP32)
static constexpr size_t MAX_TRANSFER_SIZE = 28;
#else
static constexpr size_t MAX_TRANSFER_SIZE = 128;
#endif

static constexpr uint8_t EVENT_SIZE_XYZ = 7;
// About 25 ms at 50 kHz
static constexpr size_t MAX_FIFO_BYTES_PER_CALL = 128;
// The FIFOs are read at least this often, so that they stay short with a long update interval
static constexpr uint32_t MAX_FIFO_INTERVAL_MS = 1000;
static constexpr uint32_t MAX_SAMPLE_AGE_MS = 3000;
static constexpr uint32_t RESTART_SAMPLE_AGE_MS = 10000;
// The chip sends the block again only some time after an abort, and a read before that returns stray bytes
static constexpr uint32_t RESYNC_TIME_MS = 1000;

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
    case BHI260AP_EVENT_META_WAKEUP:
    case BHI260AP_EVENT_META:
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
  this->restart_();
}

void BHI260APComponent::restart_() {
  this->start_attempts_++;
  this->fifo_reg_ = BHI260AP_REG_CHAN_FIFO_W;
  this->fifo_remaining_ = 0;
  this->abort_needed_ = false;
  this->resyncing_ = false;
  this->update_pending_ = false;
  this->has_accel_ = false;
  this->has_gyro_ = false;
  this->enter_state_(BHI260AP_STATE_STARTING);
  this->enable_loop();
}

void BHI260APComponent::start_failed_(const LogString *reason) {
  this->high_freq_.stop();
  if (this->start_attempts_ == MAX_START_ATTEMPTS) {
    this->mark_failed(reason);
    return;
  }
  ESP_LOGW(TAG, "%s, trying again", LOG_STR_ARG(reason));
  this->restart_();
}

void BHI260APComponent::enter_state_(BHI260APState state) {
  this->state_ = state;
  this->state_since_ = millis();
  this->poll_.mark(this->state_since_);
}

void BHI260APComponent::loop() {
  if (this->state_ == BHI260AP_STATE_RUNNING) {
    this->disable_loop();
    if (this->update_pending_) {
      this->update();
    } else {
      this->poll_fifos_();
    }
    return;
  }

  if (this->state_ == BHI260AP_STATE_UPLOADING) {
    if (!this->send_firmware_chunk_()) {
      this->start_failed_(LOG_STR("Firmware upload failed"));
    } else if (this->firmware_sent_ == this->firmware_size_) {
      this->high_freq_.stop();
      this->enter_state_(BHI260AP_STATE_VERIFYING);
    }
    return;
  }

  const uint32_t now = App.get_loop_component_start_time();
  if (!this->poll_.allow(now))
    return;

  const uint32_t elapsed = now - this->state_since_;
  if (this->state_ == BHI260AP_STATE_STARTING) {
    if (this->write_byte(BHI260AP_REG_RESET_REQ, 1)) {
      this->enter_state_(BHI260AP_STATE_RESETTING);
    } else if (elapsed > RESET_TIMEOUT_MS) {
      this->start_failed_(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
    }
    return;
  }

  const bool resetting = this->state_ == BHI260AP_STATE_RESETTING;
  // The chip may not answer while it restarts, so a failed read only counts towards the timeout
  uint8_t status = 0;
  const bool answered = this->read_byte(BHI260AP_REG_BOOT_STATUS, &status);
  if (answered && !resetting && (status & BHI260AP_BOOT_VERIFY_ERROR)) {
    this->start_failed_(LOG_STR("Firmware rejected by the chip"));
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
      ESP_LOGW(TAG, "Boot status 0x%02X", status);
      this->start_failed_(LOG_STR("Timed out starting the chip"));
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
      if (this->send_command_(BHI260AP_CMD_BOOT_RAM, nullptr, 0)) {
        this->enter_state_(BHI260AP_STATE_BOOTING);
      } else {
        this->start_failed_(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
      }
      break;
    default: {
      // Two samples per update keep the FIFO short and the latest sample recent
      const float rate =
          clamp(2000.0f / this->get_update_interval(), MIN_SAMPLE_RATE, static_cast<float>(this->max_sample_rate_));
      // The interrupt line is not used
      if (!this->write_byte(BHI260AP_REG_HOST_INTERRUPT_CTRL, 0) ||
          !this->configure_sensor_(BHI260AP_SENSOR_ACCEL, this->accel_range_, rate) ||
          !this->configure_sensor_(BHI260AP_SENSOR_GYRO, this->gyro_range_, rate)) {
        this->start_failed_(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
        return;
      }
      this->start_attempts_ = 0;
      this->last_accel_ = now;
      this->last_gyro_ = now;
      this->enter_state_(BHI260AP_STATE_RUNNING);
      if (this->get_update_interval() > MAX_FIFO_INTERVAL_MS)
        this->set_interval(FIFO_INTERVAL_ID, MAX_FIFO_INTERVAL_MS, [this]() { this->enable_loop(); });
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

BHI260APFifoResult BHI260APComponent::fifo_failed_() {
  this->abort_needed_ = true;
  this->status_set_warning(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
  return BHI260AP_FIFO_FAILED;
}

BHI260APFifoResult BHI260APComponent::read_fifos_() {
  if (this->abort_needed_) {
    // After a failed read the position in the block is unknown; an abort makes the chip send the block again
    if (!this->write_byte(BHI260AP_REG_HOST_INTERFACE_CTRL, 1 << this->fifo_reg_) ||
        !this->write_byte(BHI260AP_REG_HOST_INTERFACE_CTRL, 0))
      return this->fifo_failed_();
    this->abort_needed_ = false;
    this->resyncing_ = true;
    this->resync_since_ = millis();
    this->fifo_reg_ = BHI260AP_REG_CHAN_FIFO_W;
    this->fifo_remaining_ = 0;
    this->fifo_held_ = 0;
  }
  if (this->resyncing_) {
    if (millis() - this->resync_since_ < RESYNC_TIME_MS)
      return BHI260AP_FIFO_BUSY;
    this->resyncing_ = false;
  }

  // The samples are in the non-wakeup FIFO, which stays empty while the wakeup FIFO holds an event
  size_t budget = MAX_FIFO_BYTES_PER_CALL;
  while (true) {
    if (this->fifo_remaining_ == 0) {
      // Each block starts with its length, and must be read to its end
      uint8_t length[2];
      if (!this->read_bytes(this->fifo_reg_, length, sizeof(length)))
        return this->fifo_failed_();
      this->fifo_remaining_ = encode_value_le<uint16_t>(length);
      this->fifo_held_ = 0;
      this->skip_block_ = false;
    }
    while (this->fifo_remaining_ != 0) {
      if (budget == 0)
        return BHI260AP_FIFO_BUSY;
      const size_t space = clamp_at_most(sizeof(this->fifo_buffer_) - this->fifo_held_, MAX_TRANSFER_SIZE);
      const size_t size = clamp_at_most(clamp_at_most(space, budget), this->fifo_remaining_);
      if (!this->read_bytes(this->fifo_reg_, this->fifo_buffer_ + this->fifo_held_, size))
        return this->fifo_failed_();
      budget -= size;
      this->fifo_remaining_ -= size;
      if (this->skip_block_)
        continue;
      const size_t held = this->fifo_held_ + size;
      const size_t used = this->parse_events_(this->fifo_buffer_, held);
      this->fifo_held_ = held - used;
      std::memmove(this->fifo_buffer_, this->fifo_buffer_ + used, this->fifo_held_);
    }
    if (this->fifo_reg_ == BHI260AP_REG_CHAN_FIFO_NW) {
      this->fifo_reg_ = BHI260AP_REG_CHAN_FIFO_W;
      return BHI260AP_FIFO_DONE;
    }
    this->fifo_reg_ = BHI260AP_REG_CHAN_FIFO_NW;
  }
}

size_t BHI260APComponent::parse_events_(const uint8_t *data, size_t size) {
  size_t pos = 0;
  while (pos != size) {
    const uint8_t id = data[pos];
    const uint8_t length = event_size(id);
    if (length == 0) {
      // The event's length is not known, so neither is the start of the next one
      ESP_LOGW(TAG, "Unknown event %u", id);
      this->skip_block_ = true;
      return size;
    }
    if (length > size - pos)
      break;
    if (id == BHI260AP_SENSOR_ACCEL || id == BHI260AP_SENSOR_GYRO) {
      const bool is_accel = id == BHI260AP_SENSOR_ACCEL;
      int16_t *sample = is_accel ? this->accel_ : this->gyro_;
      for (uint8_t axis = 0; axis != 3; axis++)
        sample[axis] = encode_value_le<int16_t>(data + pos + 1 + 2 * axis);
      (is_accel ? this->has_accel_ : this->has_gyro_) = true;
      (is_accel ? this->last_accel_ : this->last_gyro_) = millis();
    }
    if (id == BHI260AP_EVENT_META || id == BHI260AP_EVENT_META_WAKEUP) {
      const uint8_t *meta = data + pos + 1;
      if (meta[0] == BHI260AP_META_SENSOR_ERROR) {
        ESP_LOGW(TAG, "Sensor %u error 0x%02X", meta[1], meta[2]);
      } else if (meta[0] == BHI260AP_META_FIFO_OVERFLOW) {
        ESP_LOGW(TAG, "FIFO overflow, %u bytes lost", encode_value_le<uint16_t>(meta + 1));
      }
    }
    pos += length;
  }
  return pos;
}

uint32_t BHI260APComponent::sample_age_() const {
  const uint32_t now = millis();
  return clamp_at_least(now - this->last_accel_, now - this->last_gyro_);
}

BHI260APFifoResult BHI260APComponent::poll_fifos_() {
  const BHI260APFifoResult result = this->read_fifos_();
  if (result == BHI260AP_FIFO_BUSY) {
    this->enable_loop();
    return result;
  }
  const uint32_t age = this->sample_age_();
  if (result == BHI260AP_FIFO_FAILED || age <= MAX_SAMPLE_AGE_MS)
    return result;

  this->status_set_warning(LOG_STR("No samples"));
  // The kernel version is 0 when the chip has lost its firmware
  uint8_t version[2];
  if (!this->read_bytes(BHI260AP_REG_KERNEL_VERSION, version, sizeof(version)))
    return result;
  const bool running = (version[0] | version[1]) != 0;
  if (!running || age > RESTART_SAMPLE_AGE_MS) {
    uint8_t error = 0;
    this->read_byte(BHI260AP_REG_ERROR_VALUE, &error);
    ESP_LOGW(TAG, "No samples, firmware %s, error 0x%02X: restarting the chip",
             running ? LOG_STR_LITERAL("running") : LOG_STR_LITERAL("lost"), error);
    this->restart_();
  }
  return result;
}

void BHI260APComponent::update() {
  if (this->state_ != BHI260AP_STATE_RUNNING)
    return;
  const BHI260APFifoResult result = this->poll_fifos_();
  // The loop reads the rest and then updates again
  this->update_pending_ = result == BHI260AP_FIFO_BUSY;
  if (result != BHI260AP_FIFO_DONE || !this->has_accel_ || !this->has_gyro_ || this->sample_age_() > MAX_SAMPLE_AGE_MS)
    return;
  this->status_clear_warning();
  MotionComponent::update();
}

bool BHI260APComponent::update_data(motion::MotionData &data) {
  // An update can come between two samples; the last one is then still current
  if (!this->has_accel_ || !this->has_gyro_ || this->sample_age_() > MAX_SAMPLE_AGE_MS)
    return false;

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
