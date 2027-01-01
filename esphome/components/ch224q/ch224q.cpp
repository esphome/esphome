#include "ch224q.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "esphome/core/string_ref.h"

namespace esphome::ch224q {

ESPHOME_LOG_TAG(TAG, "ch224q");

static constexpr uint8_t REG_STATUS = 0x09;
static constexpr uint8_t REG_VOLTAGE_CONTROL = 0x0A;
static constexpr uint8_t REG_CURRENT = 0x50;
static constexpr uint8_t REG_SOURCE_CAPS = 0x60;

static constexpr float CURRENT_LSB = 0.05f;
static constexpr uint8_t USB_DEFAULT_VOLTAGE = 5;

// Voltage in V for each code in the voltage control register. Codes above these select the PPS and AVS modes.
static constexpr uint8_t VOLTAGES[] PROGMEM = {5, 9, 12, 15, 20, 28};

static constexpr uint16_t PD_HEADER_EXTENDED = 1 << 15;
static constexpr uint8_t PD_HEADER_TYPE_MASK = 0x1F;
static constexpr uint8_t PD_TYPE_SOURCE_CAPABILITIES = 1;
static constexpr uint8_t PDO_TYPE_FIXED = 0b00;
// Augmented object (0b11) with subtype PPS (0b00)
static constexpr uint8_t PDO_TYPE_PPS = 0b1100;

PROGMEM_STRING_TABLE(ProtocolStrings, "None", "BC1.2", "QC 2.0", "QC 3.0", "PD", "PD EPR");

static uint32_t get_pdo(SourceCaps caps, uint8_t index) { return encode_value_le<uint32_t>(&caps[2 + index * 4]); }
static bool is_fixed(uint32_t pdo) { return (pdo >> 30) == PDO_TYPE_FIXED; }
static bool is_pps(uint32_t pdo) { return (pdo >> 28) == PDO_TYPE_PPS; }
static uint32_t fixed_millivolts(uint32_t pdo) { return ((pdo >> 10) & 0x3FF) * 50; }

uint8_t source_caps_count(SourceCaps caps) {
  const uint16_t header = encode_value_le<uint16_t>(caps.data());
  if ((header & PD_HEADER_EXTENDED) != 0 || (header & PD_HEADER_TYPE_MASK) != PD_TYPE_SOURCE_CAPABILITIES)
    return 0;
  return (header >> 12) & 0x07;
}

size_t format_source_caps(SourceCaps caps, char *buf, size_t size) {
  size_t pos = 0;
  buf[0] = '\0';
  const uint8_t count = source_caps_count(caps);
  for (uint8_t i = 0; i < count; i++) {
    const uint32_t pdo = get_pdo(caps, i);
    if (!is_fixed(pdo) && !is_pps(pdo))
      continue;
    if (pos != 0)
      pos = buf_append_str(buf, size, pos, ", ");
    if (is_fixed(pdo)) {
      const unsigned decivolts = fixed_millivolts(pdo) / 100;
      const unsigned centiamps = pdo & 0x3FF;
      pos = buf_append_printf(buf, size, pos, "%u.%uV %u.%02uA", decivolts / 10, decivolts % 10, centiamps / 100,
                              centiamps % 100);
    } else {
      const unsigned min_decivolts = (pdo >> 8) & 0xFF;
      const unsigned max_decivolts = (pdo >> 17) & 0xFF;
      const unsigned centiamps = (pdo & 0x7F) * 5;
      pos = buf_append_printf(buf, size, pos, "%u.%u-%u.%uV %u.%02uA PPS", min_decivolts / 10, min_decivolts % 10,
                              max_decivolts / 10, max_decivolts % 10, centiamps / 100, centiamps % 100);
    }
  }
  return pos;
}

uint8_t contract_voltage(uint8_t status, uint8_t request, SourceCaps caps) {
  if ((status & (STATUS_PD | STATUS_EPR)) == 0) {
    // Quick Charge raises VBUS, but the chip does not say to which voltage
    return (status & (STATUS_QC2 | STATUS_QC3)) != 0 ? 0 : USB_DEFAULT_VOLTAGE;
  }
  if (request >= sizeof(VOLTAGES))
    return 0;
  if ((status & STATUS_EPR) != 0)
    return progmem_read_byte(&VOLTAGES[request]);
  // When the source does not offer the requested voltage, the chip takes the next lower one that it does offer
  const uint8_t count = source_caps_count(caps);
  for (uint8_t code = request + 1; code-- > 0;) {
    const uint8_t voltage = progmem_read_byte(&VOLTAGES[code]);
    for (uint8_t i = 0; i < count; i++) {
      const uint32_t pdo = get_pdo(caps, i);
      if (is_fixed(pdo) && fixed_millivolts(pdo) == voltage * 1000u)
        return voltage;
    }
  }
  return 0;
}

#ifdef USE_TEXT_SENSOR
static uint8_t protocol_index(uint8_t status) {
  // Several bits can be set at once; the highest one is the protocol in use
  for (uint8_t bit = 5; bit-- > 0;) {
    if ((status & (1 << bit)) != 0)
      return bit + 1;
  }
  return 0;
}
#endif

void CH224QComponent::setup() {
  uint8_t request;
  if (!this->setup_check(this->read_byte(REG_VOLTAGE_CONTROL, &request)))
    return;
#ifdef USE_CH224Q_PREFERENCES
  if (this->restore_voltage_) {
    // In flash also on the ESP8266: RTC memory is lost together with the request in the chip
    this->pref_ = this->voltage_select_->make_entity_preference<uint8_t>(0, true);
    this->restore_pending_ = true;
  }
#endif
  this->update();
}

#ifdef USE_CH224Q_PREFERENCES
bool CH224QComponent::restore_request_() {
  uint8_t saved;
  if (!this->pref_.load(&saved) || saved > this->max_request_)
    return true;
  uint8_t current;
  if (!this->status_comm_check(this->read_byte(REG_VOLTAGE_CONTROL, &current)))
    return false;
  return saved == current || this->request_voltage(saved);
}
#endif

bool CH224QComponent::request_voltage(uint8_t request) {
  if (this->is_failed())
    return false;
  if (request > this->max_request_) {
    ESP_LOGW(TAG, "Voltage code %u is above max_voltage", request);
    return false;
  }
  if (!this->status_comm_check(this->write_byte(REG_VOLTAGE_CONTROL, request)))
    return false;
  ESP_LOGD(TAG, "Requested %uV", progmem_read_byte(&VOLTAGES[request]));
#ifdef USE_CH224Q_PREFERENCES
  if (this->restore_voltage_) {
    this->restore_pending_ = false;
    this->pref_.save(&request);
  }
#endif
  return true;
}

void CH224QComponent::update() {
#ifdef USE_CH224Q_PREFERENCES
  if (this->restore_pending_) {
    if (!this->restore_request_())
      return;
    this->restore_pending_ = false;
  }
#endif
  // Status, then the voltage control register
  uint8_t regs[2];
  uint8_t current;
  uint8_t caps[SOURCE_CAPS_SIZE];
  const bool ok = this->read_bytes(REG_STATUS, regs, sizeof(regs)) && this->read_byte(REG_CURRENT, &current) &&
                  this->read_bytes(REG_SOURCE_CAPS, caps, sizeof(caps));
  this->status_comm_result(ok);
  if (!ok)
    return;
  const uint8_t status = regs[0];
  const uint8_t request = regs[1];
  const bool pd_active = (status & (STATUS_PD | STATUS_EPR)) != 0;
  ESP_LOGV(TAG, "Status 0x%02X, request %u, current %u", status, request, current);

#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->pd_active_binary_sensor_, pd_active);
#endif

#ifdef USE_SELECT
  // Also follows the resistor on CFG1, which sets the request when the chip powers up
  if (this->voltage_select_ != nullptr && request <= this->max_request_ &&
      this->voltage_select_->active_index() != request)
    this->voltage_select_->publish_state(request);
#endif

#ifdef USE_SENSOR
  const uint8_t voltage = contract_voltage(status, request, caps);
  if (voltage != 0) {
    this->voltage_sensor_.publish_state_if_not_dup(voltage);
  } else {
    this->voltage_sensor_.publish_state_unknown();
  }
  // The current register is only valid with a PD contract
  if (pd_active) {
    this->current_sensor_.publish_state_if_not_dup(current * CURRENT_LSB);
  } else {
    this->current_sensor_.publish_state_unknown();
  }
#endif

#ifdef USE_TEXT_SENSOR
  if (this->protocol_text_sensor_ != nullptr) {
    const uint8_t protocol = protocol_index(status);
    if (protocol != this->last_protocol_) {
      this->last_protocol_ = protocol;
      this->protocol_text_sensor_->publish_state(ProtocolStrings::get_progmem_str(protocol, 0));
    }
  }
  if (this->capabilities_text_sensor_ != nullptr) {
    char text[CAPABILITIES_TEXT_SIZE];
    const size_t len = format_source_caps(caps, text, sizeof(text));
    if (!this->capabilities_text_sensor_->has_state() ||
        this->capabilities_text_sensor_->get_raw_state() != StringRef(text, len))
      this->capabilities_text_sensor_->publish_state(text, len);
  }
#endif
}

void CH224QComponent::dump_config() {
  ESP_LOGCONFIG(TAG,
                "CH224Q:\n"
                "  Max Voltage: %uV",
                progmem_read_byte(&VOLTAGES[this->max_request_]));
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "PD Active", this->pd_active_binary_sensor_);
#endif
#ifdef USE_SELECT
  LOG_SELECT("  ", "Voltage", this->voltage_select_);
#endif
#ifdef USE_SENSOR
  LOG_SENSOR_WITH_DEDUP("  ", "Voltage", this->voltage_sensor_);
  LOG_SENSOR_WITH_DEDUP("  ", "Current", this->current_sensor_);
#endif
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Protocol", this->protocol_text_sensor_);
  LOG_TEXT_SENSOR("  ", "Capabilities", this->capabilities_text_sensor_);
#endif
}

}  // namespace esphome::ch224q
