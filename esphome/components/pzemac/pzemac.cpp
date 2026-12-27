#include "pzemac.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::pzemac {

namespace helpers = modbus::helpers;

ESPHOME_LOG_TAG(TAG, "pzemac");

static const uint8_t PZEM_CMD_RESET_ENERGY = 0x42;
static const uint8_t PZEM_REGISTER_COUNT = 10;  // 10x 16-bit registers

// Register map, see https://github.com/esphome/feature-requests/issues/49#issuecomment-538636809
// 32-bit values are two registers, low word first.
// PZEM-004T V3.0 user manual, section 2.3 (register layout, units and alarm flags):
// https://innovatorsguru.com/wp-content/uploads/2019/06/PZEM-004T-V3.0-Datasheet-User-Manual.pdf#page=3
static const uint16_t PZEM_REGISTER_VOLTAGE = 0;        // 1 register, 0.1 V
static const uint16_t PZEM_REGISTER_CURRENT = 1;        // 2 registers, 0.001 A
static const uint16_t PZEM_REGISTER_ACTIVE_POWER = 3;   // 2 registers, 0.1 W
static const uint16_t PZEM_REGISTER_ACTIVE_ENERGY = 5;  // 2 registers, 1 Wh
static const uint16_t PZEM_REGISTER_FREQUENCY = 7;      // 1 register, 0.1 Hz
static const uint16_t PZEM_REGISTER_POWER_FACTOR = 8;   // 1 register, 0.01
static constexpr uint16_t PZEM_REGISTER_ALARM = 9;      // 1 register

// Plausibility limits in raw register units, used to reject garbage frames sent while the meter powers up.
// Manual sections 1.1-1.5 specify 80-260 V, 0-100 A / 0-23 kW (100 A model), power factor 0.00-1.00 and
// 45-65 Hz; section 1.6.1 specifies 0-9999.99 kWh of active energy. The voltage and power limits leave headroom so an
// open-neutral fault on a 230/400 V system is still reported.
static constexpr uint16_t PZEM_MAX_VOLTAGE = 4500;           // 450.0 V
static constexpr uint32_t PZEM_MAX_CURRENT = 100000;         // 100.000 A
static constexpr uint32_t PZEM_MAX_ACTIVE_POWER = 450000;    // 45.0 kW at 450 V / 100 A
static constexpr uint32_t PZEM_MAX_ACTIVE_ENERGY = 9999990;  // 9999.99 kWh
static constexpr uint16_t PZEM_MIN_FREQUENCY = 450;          // 45.0 Hz
static constexpr uint16_t PZEM_MAX_FREQUENCY = 650;          // 65.0 Hz
static constexpr uint16_t PZEM_MAX_POWER_FACTOR = 100;       // 1.00

bool PZEMAC::warn_read_failure_(const LogString *message) {
  const uint32_t now = App.get_loop_component_start_time();
  const bool warning_active = this->status_has_warning();
  if (warning_active && message == this->last_warning_message_ && !this->warning_limiter_.ready(now))
    return false;

  this->last_warning_message_ = message;
  this->warning_limiter_.mark(now);
  if (warning_active) {
    ESP_LOGW(TAG, "PZEM AC Addr 0x%02X: %s", this->address_, LOG_STR_ARG(message));
  } else {
    this->status_set_warning(message);
  }
  return true;
}

void PZEMAC::on_read_input_registers(uint16_t start_address, std::span<const uint16_t> registers,
                                     modbus::ResponseStatus status) {
  if (!modbus::succeeded(status)) {
    this->warn_read_failure_(LOG_STR("Measurement request failed"));
    return;
  }

  // A complete frame is required because plausibility is checked across all readings before any are published.
  if (start_address != 0 || registers.size() < PZEM_REGISTER_COUNT) {
    this->warn_read_failure_(LOG_STR("Ignoring incomplete measurement response"));
    return;
  }

  // The complete frame starts at register 0. The 32-bit readings have the low word first.
  uint16_t raw_voltage = registers[PZEM_REGISTER_VOLTAGE];
  uint32_t raw_current =
      helpers::registers_to_uint32(registers[PZEM_REGISTER_CURRENT + 1], registers[PZEM_REGISTER_CURRENT]);
  uint32_t raw_active_power =
      helpers::registers_to_uint32(registers[PZEM_REGISTER_ACTIVE_POWER + 1], registers[PZEM_REGISTER_ACTIVE_POWER]);
  uint32_t raw_active_energy =
      helpers::registers_to_uint32(registers[PZEM_REGISTER_ACTIVE_ENERGY + 1], registers[PZEM_REGISTER_ACTIVE_ENERGY]);
  uint16_t raw_frequency = registers[PZEM_REGISTER_FREQUENCY];
  uint16_t raw_power_factor = registers[PZEM_REGISTER_POWER_FACTOR];
  uint16_t raw_alarm = registers[PZEM_REGISTER_ALARM];

  // The meter can return a CRC-valid but nonsensical frame while powering up.
  // Reject the whole frame so no sensor receives a mixture of fresh and stale data.
  // The frequency check follows section 1.5.1; a 0 Hz frame is outside that specified range.
  // The manual does not specify an all-zero measurement frame as a power-loss indication.
  if (raw_voltage > PZEM_MAX_VOLTAGE || raw_current > PZEM_MAX_CURRENT || raw_active_power > PZEM_MAX_ACTIVE_POWER ||
      raw_frequency < PZEM_MIN_FREQUENCY || raw_frequency > PZEM_MAX_FREQUENCY ||
      raw_power_factor > PZEM_MAX_POWER_FACTOR || (raw_alarm != 0 && raw_alarm != 0xFFFF)) {
    if (this->warn_read_failure_(LOG_STR("Ignoring implausible measurement response"))) {
      ESP_LOGD(TAG, "PZEM AC Addr 0x%02X: Raw V=%u I=%" PRIu32 " P=%" PRIu32 " E=%" PRIu32 " F=%u PF=%u alarm=0x%04X",
               this->address_, raw_voltage, raw_current, raw_active_power, raw_active_energy, raw_frequency,
               raw_power_factor, raw_alarm);
    }
    return;
  }

  // The manual does not say the counter stops at its range, so energy past it drops only the energy reading
  const bool energy_plausible = raw_active_energy <= PZEM_MAX_ACTIVE_ENERGY;
  if (energy_plausible) {
    this->status_clear_warning();
  } else if (this->warn_read_failure_(LOG_STR("Ignoring implausible energy reading"))) {
    ESP_LOGD(TAG, "PZEM AC Addr 0x%02X: Raw E=%" PRIu32, this->address_, raw_active_energy);
  }

  float voltage = raw_voltage / 10.0f;
  float current = raw_current / 1000.0f;
  float active_power = raw_active_power / 10.0f;
  float active_energy = static_cast<float>(raw_active_energy);
  float frequency = raw_frequency / 10.0f;
  float power_factor = raw_power_factor / 100.0f;

  ESP_LOGV(TAG, "PZEM AC: Addr 0x%02X, V=%.1f V, I=%.3f A, P=%.1f W, E=%.1f Wh, F=%.1f Hz, PF=%.2f", this->address_,
           voltage, current, active_power, active_energy, frequency, power_factor);
  PUBLISH_STATE(this->voltage_sensor_, voltage);
  PUBLISH_STATE(this->current_sensor_, current);
  PUBLISH_STATE(this->power_sensor_, active_power);
  if (energy_plausible)
    PUBLISH_STATE(this->energy_sensor_, active_energy);
  PUBLISH_STATE(this->frequency_sensor_, frequency);
  PUBLISH_STATE(this->power_factor_sensor_, power_factor);
}

void PZEMAC::on_custom_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu,
                                modbus::ResponseStatus status) {
  // Modbus routes non-standard replies, including a mismatched register count, here.
  if (!request_pdu.empty() && request_pdu[0] == static_cast<uint8_t>(modbus::FunctionCode::READ_INPUT_REGISTERS)) {
    this->warn_read_failure_(LOG_STR("Ignoring malformed measurement response"));
    return;
  }

  // The only custom request this component sends is the energy reset; acknowledge its echo here so
  // the default unhandled-response warning stays meaningful.
  if (!request_pdu.empty() && request_pdu[0] == PZEM_CMD_RESET_ENERGY) {
    if (modbus::succeeded(status)) {
      ESP_LOGD(TAG, "Energy reset acknowledged");
    } else {
      ESP_LOGW(TAG, "Energy reset rejected");
    }
    return;
  }
  modbus::ModbusClientDevice::on_custom_response(request_pdu, response_pdu, status);
}

void PZEMAC::update() { this->read_input_registers(0, PZEM_REGISTER_COUNT); }

bool PZEMAC::on_no_response(std::span<const uint8_t> request_pdu) {
  if (request_pdu.empty() || request_pdu[0] != static_cast<uint8_t>(modbus::FunctionCode::READ_INPUT_REGISTERS))
    return false;

  this->warn_read_failure_(LOG_STR("Measurement response timeout"));
  return false;
}

void PZEMAC::dump_config() {
  ESP_LOGCONFIG(TAG,
                "PZEMAC:\n"
                "  Address: 0x%02X",
                this->address_);
  LOG_SENSOR("", "Voltage", this->voltage_sensor_);
  LOG_SENSOR("", "Current", this->current_sensor_);
  LOG_SENSOR("", "Power", this->power_sensor_);
  LOG_SENSOR("", "Energy", this->energy_sensor_);
  LOG_SENSOR("", "Frequency", this->frequency_sensor_);
  LOG_SENSOR("", "Power Factor", this->power_factor_sensor_);
}

void PZEMAC::reset_energy() {
  const uint8_t pdu[] = {PZEM_CMD_RESET_ENERGY};
  this->queue_pdu(pdu);
}

}  // namespace esphome::pzemac
