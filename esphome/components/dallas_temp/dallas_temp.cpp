#include "dallas_temp.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <iterator>

namespace esphome::dallas_temp {

ESPHOME_LOG_TAG(TAG, "dallas.temp.sensor");

static constexpr uint32_t CONVERSION_TIMEOUT_ID = 0;

// Copying the scratch pad to the EEPROM takes up to 10 ms, the sensor must not be disturbed meanwhile
static constexpr uint32_t EEPROM_WRITE_MS = 20;

static constexpr uint8_t RESOLUTION_MASK = 0x60;  // In the configuration register

// 127.9375°C, above the 125°C limit of the DS18B20. Seen on real hardware with a valid checksum.
static constexpr int16_t DS18B20_INVALID_RAW = 0x07FF;

static const uint8_t DALLAS_MODEL_DS18S20 = 0x10;
static const uint8_t DALLAS_MODEL_DS18B20 = 0x28;
static const uint8_t DALLAS_COMMAND_START_CONVERSION = 0x44;
static const uint8_t DALLAS_COMMAND_READ_SCRATCH_PAD = 0xBE;
static const uint8_t DALLAS_COMMAND_WRITE_SCRATCH_PAD = 0x4E;
static const uint8_t DALLAS_COMMAND_COPY_SCRATCH_PAD = 0x48;

uint16_t DallasTemperatureSensor::millis_to_wait_for_conversion_() const {
  switch (this->resolution_) {
    case 9:
      return 94;
    case 10:
      return 188;
    case 11:
      return 375;
    default:
      return 750;
  }
}

bool DallasTemperatureSensor::is_ds18s20_() const { return (this->address_ & 0xff) == DALLAS_MODEL_DS18S20; }

uint8_t DallasTemperatureSensor::sensor_resolution_() const {
  return 9 + ((this->scratch_pad_[4] & RESOLUTION_MASK) >> 5);
}

void DallasTemperatureSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "Dallas Temperature Sensor:");
  if (this->address_ == 0) {
    ESP_LOGW(TAG, "  Unable to select an address");
    return;
  }
  LOG_ONE_WIRE_DEVICE(this);
  ESP_LOGCONFIG(TAG, "  Resolution: %u bits", this->resolution_);
  LOG_UPDATE_INTERVAL(this);
}

void DallasTemperatureSensor::update() {
  // A new conversion would discard the running one, and with a short update interval none would ever be read
  if (this->updating_) {
    ESP_LOGD(TAG, "'%s': skipping a cycle, the last one still runs", LOG_STR_ARG(this->get_log_name()));
    return;
  }
  this->updating_ = true;
  if (this->address_ == 0) {
    if (!this->find_late_address_()) {
      this->status_set_warning(LOG_STR("no sensor selected"));
      this->abort_update_();
      return;
    }
    char address_buf[format_hex_prefixed_size(sizeof(uint64_t))];
    ESP_LOGI(TAG, "'%s': Found sensor %s", LOG_STR_ARG(this->get_log_name()),
             format_hex_prefixed_to(address_buf, this->address_));
  }

  // Not configured if the sensor did not answer in setup() or lost its resolution
  if (!this->configured_ && !this->configure_()) {
    this->abort_update_();
    return;
  }
  // The full time even if the copy was long ago, which happens at most once per boot
  if (this->eeprom_state_ == EepromState::EEPROM_STATE_BUSY) {
    this->eeprom_state_ = EepromState::EEPROM_STATE_DONE;
    this->set_timeout(CONVERSION_TIMEOUT_ID, EEPROM_WRITE_MS, [this] { this->start_conversion_(); });
  } else {
    this->start_conversion_();
  }
}

void DallasTemperatureSensor::abort_update_() {
  this->publish_state(NAN);
  this->updating_ = false;
}

void DallasTemperatureSensor::start_conversion_() {
  // Clear before submit(): a bus that finishes inside submit() may set a new warning there.
  this->status_clear_warning();
  this->submit_(&DALLAS_COMMAND_START_CONVERSION, 0);
}

void DallasTemperatureSensor::submit_(const uint8_t *command, uint8_t read_len) {
  this->transaction_.address = this->address_;  // Can be found after setup()
  this->transaction_.write_data = command;
  this->transaction_.read_len = read_len;
  // Cannot fail: submit() only refuses a pending transaction, and both callers run when it is not pending
  this->bus_->submit(&this->transaction_);
}

static const LogString *transaction_status_to_str(one_wire::TransactionStatus status) {
  switch (status) {
    case one_wire::TransactionStatus::TRANSACTION_STATUS_NO_PRESENCE:
      return LOG_STR("no device answered the reset");
    case one_wire::TransactionStatus::TRANSACTION_STATUS_BUS_LOW:
      return LOG_STR("bus held low");
    case one_wire::TransactionStatus::TRANSACTION_STATUS_CAPTURE_ERROR:
      return LOG_STR("capture error");
    case one_wire::TransactionStatus::TRANSACTION_STATUS_TIMEOUT:
      return LOG_STR("timeout");
    case one_wire::TransactionStatus::TRANSACTION_STATUS_HARDWARE_ERROR:
      return LOG_STR("hardware error");
    default:
      return LOG_STR("unknown error");
  }
}

bool DallasTemperatureSensor::check_transaction_status_(one_wire::TransactionStatus status, bool conversion_step) {
  if (status == one_wire::TransactionStatus::TRANSACTION_STATUS_OK)
    return true;
  const LogString *reason = transaction_status_to_str(status);
  ESP_LOGW(TAG, "'%s' - %s failed: %s", LOG_STR_ARG(this->get_log_name()),
           conversion_step ? LOG_STR_LITERAL("starting the conversion") : LOG_STR_LITERAL("reading scratch pad"),
           LOG_STR_ARG(reason));
  this->status_set_warning(reason);
  return false;
}

void DallasTemperatureSensor::on_transaction_done(void *context, one_wire::TransactionStatus status) {
  static_cast<DallasTemperatureSensor *>(context)->handle_transaction_done_(status);
}

void DallasTemperatureSensor::handle_transaction_done_(one_wire::TransactionStatus status) {
  const bool conversion_step = this->transaction_.read_len == 0;
  const bool ok = this->check_transaction_status_(status, conversion_step);
  if (conversion_step) {
    if (!ok) {
      // Otherwise the scratch pad would be read without a new conversion, and the old value published
      this->abort_update_();
      return;
    }
    this->set_timeout(CONVERSION_TIMEOUT_ID, this->millis_to_wait_for_conversion_(),
                      [this] { this->submit_(&DALLAS_COMMAND_READ_SCRATCH_PAD, sizeof(this->scratch_pad_)); });
    return;
  }

  this->updating_ = false;
  if (!ok || !this->check_scratch_pad_()) {
    this->publish_state(NAN);
    return;
  }
  if (!this->is_ds18s20_() && this->sensor_resolution_() != this->resolution_) {
    // Lost with the power, or changed by set_resolution()
    this->configured_ = false;
    if (this->sensor_resolution_() > this->resolution_) {
      // The conversion takes longer than the time we waited
      this->status_set_warning(LOG_STR("resolution differs"));
      this->publish_state(NAN);
      return;
    }
  }

  float tempc = this->get_temp_c_();
  ESP_LOGD(TAG, "'%s': Got Temperature=%f°C", LOG_STR_ARG(this->get_log_name()), tempc);
  this->publish_state(tempc);
}

// Blocking, only for configure_()
bool DallasTemperatureSensor::read_scratch_pad_() {
  if (!this->send_command_(DALLAS_COMMAND_READ_SCRATCH_PAD)) {
    // select() has already logged a bus held low
    return this->check_transaction_status_(one_wire::TransactionStatus::TRANSACTION_STATUS_NO_PRESENCE, false);
  }
  for (uint8_t &i : this->scratch_pad_) {
    i = this->bus_->read8();
  }
  return this->check_scratch_pad_();
}

void DallasTemperatureSensor::setup() {
  if (this->check_address_or_index_(true))
    this->configure_();
}

bool DallasTemperatureSensor::configure_() {
  const LogString *const resolution_failed = LOG_STR("setting resolution failed");
  if (!this->read_scratch_pad_())
    return false;

  if (this->is_ds18s20_()) {
    ESP_LOGW(TAG, "DS18S20 doesn't support setting resolution");
    this->resolution_ = 12;  // Its conversion always takes the full time
  } else if (this->sensor_resolution_() != this->resolution_) {
    // Only the resolution bits, the other ones differ between models
    if (!this->send_command_(DALLAS_COMMAND_WRITE_SCRATCH_PAD)) {
      this->status_set_warning(resolution_failed);
      return false;
    }
    this->bus_->write8(this->scratch_pad_[2]);  // high alarm temp
    this->bus_->write8(this->scratch_pad_[3]);  // low alarm temp
    this->bus_->write8(0x1F | ((this->resolution_ - 9) << 5));

    // Only once per boot, the EEPROM would wear out if the sensor loses its resolution again and again
    if (this->eeprom_state_ == EepromState::EEPROM_STATE_IDLE)
      this->eeprom_state_ = EepromState::EEPROM_STATE_PENDING;

    // The bus does not report a lost write
    if (!this->read_scratch_pad_())
      return false;
    if (this->sensor_resolution_() != this->resolution_) {
      if (!this->resolution_refused_) {
        // Maybe the write was only lost, so try once more
        this->resolution_refused_ = true;
        this->status_set_warning(resolution_failed);
        return false;
      }
      // It can still measure, but it needs the time for its own resolution
      this->resolution_ = this->sensor_resolution_();
      ESP_LOGW(TAG, "'%s': The sensor did not accept the resolution, using %u bits", LOG_STR_ARG(this->get_log_name()),
               this->resolution_);
      if (this->eeprom_state_ == EepromState::EEPROM_STATE_PENDING)
        this->eeprom_state_ = EepromState::EEPROM_STATE_IDLE;
    }
  }
  // Also reached when an earlier attempt wrote the resolution and failed after that
  if (this->eeprom_state_ == EepromState::EEPROM_STATE_PENDING) {
    // write value to EEPROM
    if (!this->send_command_(DALLAS_COMMAND_COPY_SCRATCH_PAD)) {
      this->status_set_warning(LOG_STR("storing resolution failed"));
      return false;
    }
    this->eeprom_state_ = EepromState::EEPROM_STATE_BUSY;
  }
  this->resolution_refused_ = false;
  this->configured_ = true;
  return true;
}

bool DallasTemperatureSensor::check_scratch_pad_() {
  const uint8_t crc = crc8(this->scratch_pad_, 8);
  // A shorted data line reads as zeros, and their checksum is zero, too. Byte 5 of a sensor is 0xFF.
  const bool all_zeros = std::all_of(std::begin(this->scratch_pad_), std::end(this->scratch_pad_),
                                     [](uint8_t value) { return value == 0; });
  const bool chksum_validity = !all_zeros && crc == this->scratch_pad_[8];

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_DEBUG
  char hex_buf[format_hex_pretty_size(sizeof(this->scratch_pad_))];
  if (ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE || !chksum_validity)
    format_hex_pretty_to(hex_buf, this->scratch_pad_, sizeof(this->scratch_pad_), '.');
#endif
  ESP_LOGVV(TAG, "Scratch pad: %s (%02X)", hex_buf, crc);
  if (!chksum_validity) {
    this->status_set_warning(LOG_STR("scratch pad checksum invalid"));
    ESP_LOGD(TAG, "Scratch pad: %s (%02X)", hex_buf, crc);
  }
  return chksum_validity;
}

float DallasTemperatureSensor::get_temp_c_() {
  int16_t temp = encode_value_le<int16_t>(this->scratch_pad_);
  if (this->is_ds18s20_()) {
    if (this->scratch_pad_[7] == 0) {
      return NAN;
    }
    return (temp >> 1) + (this->scratch_pad_[7] - this->scratch_pad_[6]) / float(this->scratch_pad_[7]) - 0.25f;
  }
  // Check before the unused low bits are masked, or this would only match at 12 bits
  if ((this->address_ & 0xff) == DALLAS_MODEL_DS18B20 && temp == DS18B20_INVALID_RAW) {
    ESP_LOGD(TAG, "dropping invalid reading 0x07FF");
    return NAN;
  }
  temp &= ~((1 << (12 - this->sensor_resolution_())) - 1);
  // undocumented test for powerup measurement of 85
  // https://github.com/cpetrich/counterfeit_DS18B20#solution-to-the-85-c-problem
  if ((this->address_ & 0xff) == DALLAS_MODEL_DS18B20) {
    if ((temp == 85 * 16) && (this->scratch_pad_[6] == 0xc)) {
      ESP_LOGD(TAG, "dropping reading caused by sensor reset");
      return NAN;
    }
  }
  return temp / 16.0f;
}

}  // namespace esphome::dallas_temp
