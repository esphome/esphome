#include "one_wire_bus.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome::one_wire {

ESPHOME_LOG_TAG(TAG, "one_wire");

static const uint8_t DALLAS_MODEL_DS18S20 = 0x10;
static const uint8_t DALLAS_MODEL_DS1822 = 0x22;
static const uint8_t DALLAS_MODEL_DS18B20 = 0x28;
static const uint8_t DALLAS_MODEL_DS1825 = 0x3B;
static const uint8_t DALLAS_MODEL_DS28EA00 = 0x42;
static const uint8_t MAXIM_MODEL_MAX31888 = 0x54;

const uint8_t ONE_WIRE_ROM_SELECT = 0x55;
const uint8_t ONE_WIRE_ROM_SKIP = 0xCC;
const uint8_t ONE_WIRE_ROM_SEARCH = 0xF0;

const std::vector<uint64_t> &OneWireBus::get_devices() { return this->devices_; }

bool OneWireBus::reset_() { return this->reset_status_() == TransactionStatus::TRANSACTION_STATUS_OK; }

TransactionStatus OneWireBus::reset_status_() {
  switch (this->reset_int()) {
    case 1:
      return TransactionStatus::TRANSACTION_STATUS_OK;
    case -1:
      ESP_LOGE(TAG, "1-wire bus is held low");
      return TransactionStatus::TRANSACTION_STATUS_BUS_LOW;
    default:
      return TransactionStatus::TRANSACTION_STATUS_NO_PRESENCE;
  }
}

bool IRAM_ATTR OneWireBus::select(uint64_t address) {
  if (!this->reset_())
    return false;
  this->write8(ONE_WIRE_ROM_SELECT);
  this->write64(address);
  return true;
}

void OneWireBus::search() {
  if (this->is_searching()) {
    App.scheduler.cancel_timeout(this);
    this->search_pass_ = SearchPass::SEARCH_PASS_NONE;
  }
  this->devices_.clear();

  this->reset_search();
  uint64_t address;
  while (true) {
    if (!this->reset_()) {
      // Reset failed or no devices present
      return;
    }

    this->write8(ONE_WIRE_ROM_SEARCH);
    address = this->search_int();
    if (address == 0)
      break;
    if (check_address_crc(address))
      this->devices_.push_back(address);
  }
}

bool OneWireBus::check_address_crc(uint64_t address) {
  auto *address8 = reinterpret_cast<uint8_t *>(&address);
  if (crc8(address8, 7) == address8[7])
    return true;
  char hex_buf[17];
  ESP_LOGW(TAG, "Dallas device 0x%s has invalid CRC.", format_hex_to(hex_buf, address));
  return false;
}

void OneWireBus::search_again(uint32_t now) {
  if (this->is_searching() || this->devices_.size() >= this->expected_count_ || !this->search_again_limit_.allow(now))
    return;
  this->known_count_ = this->devices_.size();
  this->start_search_pass_(SearchPass::SEARCH_PASS_FIRST);
}

void OneWireBus::start_search_pass_(SearchPass pass) {
  this->search_pass_ = pass;
  this->search_position_ = 0;
  this->reset_search();
  this->schedule_search_step_();
}

void OneWireBus::schedule_search_step_() {
  App.scheduler.set_timeout(this, 0, [this] { this->search_step_(); });
}

void OneWireBus::search_step_() {
  const SearchResult result = this->search_next_device_();
  if (result == SearchResult::SEARCH_RESULT_MORE) {
    this->schedule_search_step_();
    return;
  }
  const size_t count = this->devices_.size();
  // search_int() also returns 0 when a transfer failed, so a short result can look complete. Search twice.
  if (result == SearchResult::SEARCH_RESULT_DONE && this->search_pass_ == SearchPass::SEARCH_PASS_FIRST &&
      count != this->known_count_) {
    this->first_pass_count_ = count;
    this->start_search_pass_(SearchPass::SEARCH_PASS_CONFIRM);
    return;
  }
  if (result == SearchResult::SEARCH_RESULT_FAILED || count != this->first_pass_count_)
    this->devices_.erase(this->devices_.begin() + this->known_count_, this->devices_.end());
  this->search_pass_ = SearchPass::SEARCH_PASS_NONE;
}

OneWireBus::SearchResult OneWireBus::search_next_device_() {
  if (!this->reset_())
    return SearchResult::SEARCH_RESULT_FAILED;
  this->write8(ONE_WIRE_ROM_SEARCH);
  const uint64_t address = this->search_int();
  if (address == 0) {
    return this->search_position_ < this->devices_.size() ? SearchResult::SEARCH_RESULT_FAILED
                                                          : SearchResult::SEARCH_RESULT_DONE;
  }
  // A device that is left out would shift the ones behind it
  if (!check_address_crc(address))
    return SearchResult::SEARCH_RESULT_FAILED;
  if (this->search_position_ == this->devices_.size()) {
    this->devices_.push_back(address);
  } else if (this->devices_[this->search_position_] != address) {
    ESP_LOGW(TAG, "Search result does not match the known devices, adding none. "
                  "A restart may assign indexes to other devices");
    return SearchResult::SEARCH_RESULT_FAILED;
  }
  // Nobody waits for a device behind the last expected one
  return ++this->search_position_ == this->expected_count_ ? SearchResult::SEARCH_RESULT_DONE
                                                           : SearchResult::SEARCH_RESULT_MORE;
}

bool OneWireBus::skip() {
  if (!this->reset_())
    return false;
  this->write8(ONE_WIRE_ROM_SKIP);
  return true;
}

bool OneWireBus::submit(Transaction *transaction) {
  if (transaction->is_pending())
    return false;
  transaction->link.next_ = transaction;  // Pending while it runs, as in a queue of one
  // reset_status_(), not skip()/select(): those fold a held-low bus into "no presence"
  const TransactionStatus status = this->reset_status_();
  // write8() and read8() cannot report an error, so after a good reset the status stays TRANSACTION_STATUS_OK
  if (status == TransactionStatus::TRANSACTION_STATUS_OK) {
    if (transaction->address == 0) {
      this->write8(ONE_WIRE_ROM_SKIP);
    } else {
      this->write8(ONE_WIRE_ROM_SELECT);
      this->write64(transaction->address);
    }
    for (uint8_t i = 0; i < transaction->write_len; i++)
      this->write8(transaction->write_data[i]);
    for (uint8_t i = 0; i < transaction->read_len; i++)
      transaction->read_data[i] = this->read8();
  }
  transaction->link.next_ = nullptr;
  if (transaction->on_done != nullptr)
    transaction->on_done(transaction->context, status);
  return true;
}

const LogString *OneWireBus::get_model_str(uint8_t model) {
  switch (model) {
    case DALLAS_MODEL_DS18S20:
      return LOG_STR("DS18S20");
    case DALLAS_MODEL_DS1822:
      return LOG_STR("DS1822");
    case DALLAS_MODEL_DS18B20:
      return LOG_STR("DS18B20");
    case DALLAS_MODEL_DS1825:
      return LOG_STR("DS1825");
    case DALLAS_MODEL_DS28EA00:
      return LOG_STR("DS28EA00");
    case MAXIM_MODEL_MAX31888:
      return LOG_STR("MAX31888");
    default:
      return LOG_STR("Unknown");
  }
}

void OneWireBus::dump_devices_(const char *tag) {
  if (this->devices_.empty()) {
    ESP_LOGW(tag, "  Found no devices!");
  } else {
    ESP_LOGCONFIG(tag, "  Found devices:");
    char hex_buf[17];  // uint64_t = 16 hex chars + null
    for (auto &address : this->devices_) {
      ESP_LOGCONFIG(tag, "    0x%s (%s)", format_hex_to(hex_buf, address), LOG_STR_ARG(get_model_str(address & 0xff)));
    }
  }
}

}  // namespace esphome::one_wire
