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
const uint8_t ONE_WIRE_ROM_SEARCH = 0xF0;

const std::vector<uint64_t> &OneWireBus::get_devices() { return this->devices_; }

bool OneWireBus::reset_() {
  int res = this->reset_int();
  if (res == -1) {
    ESP_LOGE(TAG, "1-wire bus is held low");
  }
  return res == 1;
}

bool IRAM_ATTR OneWireBus::select(uint64_t address) {
  if (!this->reset_())
    return false;
  this->write8(ONE_WIRE_ROM_SELECT);
  this->write64(address);
  return true;
}

void OneWireBus::search() {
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

void OneWireBus::search_again() {
  if (!this->search_again_limit_.allow(App.get_loop_component_start_time()))
    return;

  const size_t known = this->devices_.size();
  bool ok = this->search_new_devices_();
  const size_t found = this->devices_.size();
  // search_int() also returns 0 when a transfer failed, so a short result can look complete. Search twice.
  if (ok && found != known)
    ok = this->search_new_devices_() && this->devices_.size() == found;
  if (!ok)
    this->devices_.erase(this->devices_.begin() + known, this->devices_.end());
}

bool OneWireBus::search_new_devices_() {
  this->reset_search();
  for (size_t i = 0; this->reset_(); i++) {
    this->write8(ONE_WIRE_ROM_SEARCH);
    const uint64_t address = this->search_int();
    if (address == 0)
      return i >= this->devices_.size();
    // A device that is left out would shift the ones behind it
    if (!check_address_crc(address))
      return false;
    if (i < this->devices_.size()) {
      if (this->devices_[i] != address) {
        ESP_LOGW(TAG, "Known devices changed, ignoring new ones. Restart to assign the indexes again");
        return false;
      }
    } else if (this->devices_.size() == this->devices_.capacity()) {
      return true;  // Nobody waits for a device behind this one
    } else {
      this->devices_.push_back(address);
    }
  }
  return false;
}

bool OneWireBus::skip() {
  if (!this->reset_())
    return false;
  this->write8(0xCC);  // skip ROM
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
