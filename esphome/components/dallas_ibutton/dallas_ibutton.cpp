#include "dallas_ibutton.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::dallas_ibutton {

ESPHOME_LOG_TAG(TAG, "dallas_ibutton");

static constexpr uint32_t RESET_TIMEOUT_ID = 0;
static constexpr size_t ID_BUFFER_SIZE = 17;

/// Name of an iButton family code, nullptr for anything that is not an iButton.
static const LogString *get_family_name(uint8_t family_code) {
  switch (family_code) {
    case 0x01:
      return LOG_STR("DS1990");
    case 0x02:
      return LOG_STR("DS1991");
    case 0x04:
      return LOG_STR("DS1994");
    case 0x06:
      return LOG_STR("DS1993");
    case 0x08:
      return LOG_STR("DS1992");
    case 0x09:
      return LOG_STR("DS1982");
    case 0x0A:
      return LOG_STR("DS1995");
    case 0x0B:
      return LOG_STR("DS1985");
    case 0x0C:
      return LOG_STR("DS1996");
    case 0x0F:
      return LOG_STR("DS1986");
    case 0x14:
      return LOG_STR("DS1971");
    case 0x18:
      return LOG_STR("DS1963S");
    case 0x21:
      return LOG_STR("DS1921");
    case 0x23:
      return LOG_STR("DS1973");
    case 0x24:
      return LOG_STR("DS1904");
    case 0x89:
      return LOG_STR("DS1982U");
    default:
      return nullptr;
  }
}

static const LogString *get_id_format_name(IdFormat format) {
  if (format == IdFormat::ID_FORMAT_CRC_FIRST)
    return LOG_STR("CRC first");
  if (format == IdFormat::ID_FORMAT_SERIAL_NUMBER)
    return LOG_STR("serial number");
  return LOG_STR("family first");
}

void DallasIbuttonComponent::setup() { this->publish_state(""); }

void DallasIbuttonComponent::dump_config() {
  LOG_TEXT_SENSOR("", "Dallas iButton", this);
  ESP_LOGCONFIG(TAG,
                "  ID format: %s\n"
                "  Reset value after: %" PRIu32 " ms",
                LOG_STR_ARG(get_id_format_name(this->id_format_)), this->reset_value_after_);
  LOG_UPDATE_INTERVAL(this);
}

void DallasIbuttonComponent::update() {
  // search() also checks the CRC of every ROM ID it finds
  this->bus_->search();

  uint64_t found = 0;
  uint8_t count = 0;
  bool still_present = false;
  for (uint64_t address : this->bus_->get_devices()) {
    if (get_family_name(address & 0xFF) == nullptr)
      continue;
    found = address;
    count++;
    if (address == this->last_address_)
      still_present = true;
  }

  if (count > 1) {
    if (!this->status_has_warning()) {
      ESP_LOGW(TAG, "'%s': %u iButtons on the bus, only one at a time is supported", LOG_STR_ARG(this->get_log_name()),
               count);
    }
    this->status_set_warning(LOG_STR("More than one iButton on the bus"));
    if (!still_present)
      return;
    // Keep reporting the iButton that was there first
    found = this->last_address_;
  } else {
    this->status_clear_warning();
    if (count == 0)
      return;
  }

  // Keeps the value while the iButton stays on the reader
  this->set_timeout(RESET_TIMEOUT_ID, this->reset_value_after_, [this]() { this->clear_(); });
  if (found == this->last_address_)
    return;
  // Another iButton took the place of the last one before the timeout
  if (this->last_address_ != 0)
    this->trigger_removed_(this->last_address_);
  this->last_address_ = found;

  char id[ID_BUFFER_SIZE];
  this->format_id_(found, id);
  ESP_LOGV(TAG, "'%s': Found %s iButton %s", LOG_STR_ARG(this->get_log_name()),
           LOG_STR_ARG(get_family_name(found & 0xFF)), id);
  this->publish_state(id);
#ifdef DALLAS_IBUTTON_ON_IBUTTON_COUNT
  this->ibutton_automations_.trigger(id);
#endif
}

void DallasIbuttonComponent::clear_() {
  const uint64_t removed = this->last_address_;
  this->last_address_ = 0;
  this->publish_state("");
  this->trigger_removed_(removed);
}

void DallasIbuttonComponent::trigger_removed_(uint64_t address) {
#ifdef DALLAS_IBUTTON_ON_IBUTTON_REMOVED_COUNT
  char id[ID_BUFFER_SIZE];
  this->format_id_(address, id);
  this->ibutton_removed_automations_.trigger(id);
#endif
}

void DallasIbuttonComponent::format_id_(uint64_t address, char *buffer) const {
  // The ROM ID arrives least significant byte first: family code, 6-byte serial number, CRC
  uint64_t value = convert_big_endian(address);
  uint8_t digits = 16;
  if (this->id_format_ == IdFormat::ID_FORMAT_CRC_FIRST) {
    value = address;
  } else if (this->id_format_ == IdFormat::ID_FORMAT_SERIAL_NUMBER) {
    value = (address >> 8) & 0xFFFFFFFFFFFFULL;
    digits = 12;
  }
  for (uint8_t i = 0; i < digits; i++)
    buffer[i] = format_hex_pretty_char((value >> ((digits - 1 - i) * 4)) & 0x0F);
  buffer[digits] = '\0';
}

}  // namespace esphome::dallas_ibutton
