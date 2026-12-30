#include "dallas_temp.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <iterator>

namespace esphome::dallas_temp {

ESPHOME_LOG_TAG(TAG, "dallas.temp.sensor");

// A parasite-powered sensor needs the strong pull-up for the whole conversion and for storing the
// resolution. Any other 1-Wire command ends it, so those operations reserve the bus (all channels of
// the same 1-Wire master). Sensors with an external supply convert concurrently as before.
static constexpr uint32_t CONVERSION_TIMEOUT_ID = 0;
static constexpr uint32_t CONVERSION_RETRY_ID = 1;
static constexpr uint32_t CONVERSION_RETRY_MS = 50;
// Longer than CONVERSION_RETRY_MS so waiting sensors get the bus before the same sensor reserves it again.
static constexpr uint32_t STRONG_PULLUP_COOLDOWN_MS = CONVERSION_RETRY_MS + 10;

// Copying the scratch pad to the EEPROM takes up to 10 ms, the sensor must not be disturbed meanwhile
static constexpr uint32_t EEPROM_WRITE_MS = 20;

static constexpr uint8_t RESOLUTION_MASK = 0x60;  // In the configuration register

// 127.9375°C, above the 125°C limit of the DS18B20. Seen on real hardware with a valid checksum.
static constexpr int16_t DS18B20_INVALID_RAW = 0x07FF;

static const uint8_t DALLAS_MODEL_DS18S20 = 0x10;
static const uint8_t DALLAS_MODEL_DS18B20 = 0x28;
static const uint8_t DALLAS_COMMAND_START_CONVERSION = 0x44;
static const uint8_t DALLAS_COMMAND_READ_POWER_SUPPLY = 0xB4;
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
  if (this->parasite_powered_ >= 0) {
    ESP_LOGCONFIG(TAG, "  Parasite powered: %s", YESNO(this->parasite_powered_ != 0));
  }
  LOG_UPDATE_INTERVAL(this);
}

void DallasTemperatureSensor::schedule_retry_(uint32_t delay_ms) {
  this->retry_scheduled_ = true;
  this->set_timeout(CONVERSION_RETRY_ID, delay_ms, [this]() {
    this->retry_scheduled_ = false;
    this->update();
  });
}

bool DallasTemperatureSensor::read_power_supply_(bool &parasite) {
  // Read Power Supply: the sensor answers 0 in the read slot when it is parasite powered and 1 when it
  // has an external supply. Only bit 0 is the answer. A failed read returns false instead of looking
  // like an external supply, so a transient bus error cannot skip the strong pull-up for a conversion.
  if (!this->bus_->select(this->address_)) {
    return false;
  }
  this->bus_->write8(DALLAS_COMMAND_READ_POWER_SUPPLY);
  uint8_t answer;
  if (!this->bus_->read8_checked(answer))
    return false;
  parasite = (answer & 0x01) == 0;
  return true;
}

void DallasTemperatureSensor::finish_copy_() {
  if (this->copy_spu_active_) {
    this->copy_spu_active_ = false;
    if (!this->bus_->enable_strong_pullup(false)) {
      this->status_set_warning(LOG_STR("strong pull-up failed"));
      ESP_LOGW(TAG, "'%s': Failed to switch off the strong pull-up after storing the resolution",
               LOG_STR_ARG(this->get_log_name()));
    }
    this->bus_->release_reservation();
  }
  this->eeprom_state_ = EepromState::EEPROM_STATE_DONE;
}

void DallasTemperatureSensor::wait_for_copy_() {
  this->set_timeout(CONVERSION_TIMEOUT_ID, EEPROM_WRITE_MS, [this]() {
    this->finish_copy_();
    // Run update() again so the power mode is queried after the wait before a conversion starts.
    this->updating_ = false;
    this->update();
  });
}

bool DallasTemperatureSensor::store_resolution_() {
  // Copy Scratchpad writes the scratch pad to the EEPROM (up to 10 ms). A parasite-powered sensor needs
  // the strong pull-up for this, and the bus has to stay quiet until the copy is done.
  bool need_spu = false;
  if (this->bus_->supports_strong_pullup()) {
    if (this->parasite_powered_ < 0) {
      bool parasite = false;
      if (!this->read_power_supply_(parasite)) {
        this->status_set_warning(LOG_STR("bus reset failed"));
        return false;
      }
      this->parasite_powered_ = parasite ? 1 : 0;
    }
    need_spu = this->parasite_powered_ == 1;
  }

  if (!need_spu) {
    if (!this->send_command_(DALLAS_COMMAND_COPY_SCRATCH_PAD)) {
      this->status_set_warning(LOG_STR("storing resolution failed"));
      return false;
    }
    this->eeprom_state_ = EepromState::EEPROM_STATE_BUSY;
    return true;
  }

  // The bus reset must come before the strong pull-up is on (DS248x datasheet), so Match ROM and
  // Copy Scratchpad are sent by hand here.
  if (!this->bus_->try_reserve()) {
    this->status_set_warning(LOG_STR("bus busy"));
    return false;
  }
  if (!this->bus_->select(this->address_)) {
    this->bus_->release_reservation();
    this->status_set_warning(LOG_STR("storing resolution failed"));
    return false;
  }
  if (!this->bus_->enable_strong_pullup(true)) {
    this->bus_->enable_strong_pullup(false);
    this->bus_->release_reservation();
    this->status_set_warning(LOG_STR("strong pull-up failed"));
    return false;
  }
  this->bus_->write8(DALLAS_COMMAND_COPY_SCRATCH_PAD);
  this->copy_spu_active_ = true;
  this->eeprom_state_ = EepromState::EEPROM_STATE_BUSY;

  if (!this->updating_ && this->copy_spu_active_) {
    // Called from setup() while the bus is reserved: wait here so the copy finishes before the next setup.
    delay(EEPROM_WRITE_MS);
    this->finish_copy_();
  }
  return true;
}

void DallasTemperatureSensor::abort_update_() {
  this->publish_state(NAN);
  this->updating_ = false;
}

void DallasTemperatureSensor::update() {
  // A new conversion would discard the running one, and with a short update interval none would ever be read
  if (this->updating_ || this->retry_scheduled_)
    return;
  if (this->bus_ == nullptr)
    return;
  // A sensor that just converted with the strong pull-up lets waiting sensors take the bus first.
  if (this->strong_pullup_cooldown_) {
    const uint32_t elapsed = millis() - this->strong_pullup_ended_ms_;
    if (elapsed < STRONG_PULLUP_COOLDOWN_MS) {
      this->schedule_retry_(STRONG_PULLUP_COOLDOWN_MS - elapsed);
      return;
    }
    this->strong_pullup_cooldown_ = false;
  }
  // Any 1-Wire traffic would cancel a strong pull-up conversion or EEPROM copy in progress; wait.
  if (this->bus_->is_reserved()) {
    this->schedule_retry_(CONVERSION_RETRY_MS);
    return;
  }

  this->updating_ = true;
  // A Copy Scratchpad started in setup() must finish without any bus traffic on this sensor's bus.
  if (this->eeprom_state_ == EepromState::EEPROM_STATE_BUSY) {
    this->wait_for_copy_();
    return;
  }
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

  // Only buses with strong pull-up support need the power mode. Ask the sensor every cycle:
  // read8() returns 0xFF on a failed transfer, which looks like "externally powered", so the
  // answer must not be cached across cycles.
  if (this->bus_->supports_strong_pullup()) {
    bool parasite = false;
    if (!this->read_power_supply_(parasite)) {
      this->status_set_warning(LOG_STR("bus reset failed"));
      ESP_LOGW(TAG, "'%s': 1-Wire power query failed, not starting conversion", LOG_STR_ARG(this->get_log_name()));
      this->abort_update_();
      return;
    }
    this->parasite_powered_ = parasite ? 1 : 0;
  }

  // Not configured if the sensor did not answer in setup() or lost its resolution
  if (!this->configured_ && !this->configure_()) {
    this->abort_update_();
    return;
  }
  // The copy takes up to 10 ms. A parasite sensor also holds the strong pull-up and the reservation until then.
  if (this->eeprom_state_ == EepromState::EEPROM_STATE_BUSY) {
    this->wait_for_copy_();
  } else {
    this->start_conversion_();
  }
}

void DallasTemperatureSensor::start_conversion_() {
  const bool need_spu = this->parasite_powered_ == 1;
  if (!need_spu && this->bus_->is_reserved()) {
    // Another sensor's strong-pull-up operation holds the bus (it may have started while this sensor waited
    // for its EEPROM copy). Try again once it has finished.
    this->set_timeout(CONVERSION_TIMEOUT_ID, CONVERSION_RETRY_MS, [this]() { this->start_conversion_(); });
    return;
  }
  if (need_spu && !this->bus_->try_reserve()) {
    // Another conversion or EEPROM copy is using the strong pull-up; try again shortly.
    this->updating_ = false;
    this->schedule_retry_(CONVERSION_RETRY_MS);
    return;
  }

  // Otherwise the scratch pad would be read without a new conversion, and the old value published
  if (!this->bus_->select(this->address_)) {
    if (need_spu) {
      this->bus_->release_reservation();
    }
    this->status_set_warning(LOG_STR("bus reset failed"));
    ESP_LOGW(TAG, "'%s': 1-Wire reset failed, not starting conversion", LOG_STR_ARG(this->get_log_name()));
    this->abort_update_();
    return;
  }
  if (need_spu && !this->bus_->enable_strong_pullup(true)) {
    this->bus_->enable_strong_pullup(false);
    this->bus_->release_reservation();
    this->status_set_warning(LOG_STR("strong pull-up failed"));
    ESP_LOGW(TAG, "'%s': Failed to enable the strong pull-up, not starting conversion",
             LOG_STR_ARG(this->get_log_name()));
    this->abort_update_();
    return;
  }
  this->bus_->write8(DALLAS_COMMAND_START_CONVERSION);
  this->status_clear_warning();

  this->set_timeout(CONVERSION_TIMEOUT_ID, this->millis_to_wait_for_conversion_(),
                    [this, need_spu]() { this->complete_conversion_(need_spu); });
}

void DallasTemperatureSensor::complete_conversion_(bool need_strong_pullup) {
  if (need_strong_pullup) {
    // The next 1-Wire command ends the strong pull-up as well; switch it off explicitly first.
    if (!this->bus_->enable_strong_pullup(false)) {
      this->bus_->release_reservation();
      this->strong_pullup_ended_ms_ = millis();
      this->strong_pullup_cooldown_ = true;
      this->updating_ = false;
      this->status_set_warning(LOG_STR("strong pull-up failed"));
      ESP_LOGW(TAG, "'%s': Failed to switch off the strong pull-up", LOG_STR_ARG(this->get_log_name()));
      this->publish_state(NAN);
      return;
    }
  } else if (this->bus_->is_reserved()) {
    // A parasite-powered sensor holds the strong pull-up on this bus (or on another channel of the same
    // 1-Wire master). Reading now would reset the bus and cancel it, so wait for the release.
    // The conversion result stays in the sensor's scratch pad meanwhile.
    this->set_timeout(CONVERSION_TIMEOUT_ID, CONVERSION_RETRY_MS,
                      [this, need_strong_pullup]() { this->complete_conversion_(need_strong_pullup); });
    return;
  }

  const bool success = this->read_scratch_pad_();
  if (need_strong_pullup) {
    this->bus_->release_reservation();
    this->strong_pullup_ended_ms_ = millis();
    this->strong_pullup_cooldown_ = true;
  }
  this->updating_ = false;
  if (!success) {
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

bool DallasTemperatureSensor::read_scratch_pad_() {
  if (!this->send_command_(DALLAS_COMMAND_READ_SCRATCH_PAD)) {
    ESP_LOGW(TAG, "'%s' - reading scratch pad failed bus reset", LOG_STR_ARG(this->get_log_name()));
    this->status_set_warning(LOG_STR("bus reset failed"));
    return false;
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
    if (!this->store_resolution_())
      return false;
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
