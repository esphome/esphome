#include "bq25896.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::bq25896 {

ESPHOME_LOG_TAG(TAG, "bq25896");

static constexpr uint8_t REG_ADC_CONTROL = 0x02;
static constexpr uint8_t REG_CHARGE_CONTROL = 0x03;
static constexpr uint8_t REG_SYSTEM_STATUS = 0x0B;
static constexpr uint8_t REG_FAULT = 0x0C;
static constexpr uint8_t REG_BATTERY_VOLTAGE = 0x0E;
static constexpr uint8_t REG_PART_INFORMATION = 0x14;

// PN[5:3] 000b (BQ25896); DEV_REV is not checked, so a new silicon revision still passes
static constexpr uint8_t PART_NUM_BQ25896 = 0x00;
static constexpr uint8_t PART_NUM_MASK = 0x38;

// REG02
static constexpr uint8_t CONV_START = 0x80;
static constexpr uint8_t CONV_RATE = 0x40;
// REG03
static constexpr uint8_t WD_RST = 0x40;
static constexpr uint8_t CHG_CONFIG = 0x10;
// REG0C: the charger is in default mode, after a power-on reset or an expired watchdog
static constexpr uint8_t WATCHDOG_FAULT = 0x80;

static constexpr uint32_t ADC_TIMEOUT_ID = 0;
// The longest one-shot conversion time
static constexpr uint32_t ADC_CONVERSION_MS = 1000;

void BQ25896Component::setup() {
  if (!this->check_chip_id(this, REG_PART_INFORMATION, PART_NUM_BQ25896, PART_NUM_MASK))
    return;
  this->configure_();
  // REG0C latches faults until it is read, so this clears the watchdog fault from before the configuration
  uint8_t fault;
  this->read_byte(REG_FAULT, &fault);
}

void BQ25896Component::dump_config() {
  ESP_LOGCONFIG(TAG,
                "BQ25896:\n"
                "  Watchdog: %s",
                YESNO(this->watchdog_));
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
#ifdef USE_BQ25896_SENSOR
  LOG_SENSOR("  ", "Battery Voltage", this->battery_voltage_sensor_);
  LOG_SENSOR("  ", "System Voltage", this->system_voltage_sensor_);
  LOG_SENSOR("  ", "Bus Voltage", this->bus_voltage_sensor_);
  LOG_SENSOR("  ", "Charge Current", this->charge_current_sensor_);
#endif
#ifdef USE_BQ25896_STATUS_PUBLISHER
  if (this->dump_publisher_ != nullptr)
    this->dump_publisher_(TAG);
#endif
}

bool BQ25896Component::configure_() {
  // Charging stays off until every limit is written; the last write sets CHG_CONFIG as configured
  bool ok = this->update_register(REG_CHARGE_CONTROL, CHG_CONFIG, 0);
  for (uint8_t i = 0; ok && i < this->count_; i++) {
    BQ25896RegisterWrite entry;
    progmem_memcpy(&entry, &this->writes_[i], sizeof(entry));
    ok = this->update_register(entry.reg, entry.mask, entry.value);
  }
  this->rewrite_ = !ok;
  if (!ok) {
    ESP_LOGW(TAG, "Configuration write failed");
  }
  return this->status_comm_result(ok);
}

void BQ25896Component::update() {
#ifdef USE_BQ25896_SENSOR
  if (this->has_adc_sensor_()) {
    // A one-shot conversion; continuous conversion keeps the REGN supply on
    if (this->status_comm_check(this->update_register(REG_ADC_CONTROL, CONV_START | CONV_RATE, CONV_START)))
      this->set_timeout(ADC_TIMEOUT_ID, ADC_CONVERSION_MS, [this]() { this->poll_(); });
    return;
  }
#endif
  this->poll_();
}

void BQ25896Component::poll_() {
  BQ25896StatusRegisters status;
  bool ok = true;
#ifdef USE_BQ25896_SENSOR
  // BATV, SYSV, TSPCT, VBUSV and ICHGR (REG0E-REG12)
  std::array<uint8_t, 5> adc;
  ok = this->read_bytes(REG_BATTERY_VOLTAGE, adc.data(), adc.size());
#endif
  // Multi-byte reads skip REG0C, so each status register is read on its own. REG0C is read last: the read clears
  // WATCHDOG_FAULT, so no later read may fail and drop it.
  ok = ok && this->read_byte(REG_SYSTEM_STATUS, &status[0]) && this->read_byte(REG_FAULT, &status[1]);
  // Only the configuration write or the watchdog feed below clears the warning
  if (!this->status_comm_check(ok))
    return;
  if (this->rewrite_ || (status[1] & WATCHDOG_FAULT) != 0) {
    if (!this->rewrite_) {
      ESP_LOGW(TAG, "Charger lost its configuration, writing it again");
    }
    this->configure_();
  } else {
    this->status_comm_result(!this->watchdog_ || this->update_register(REG_CHARGE_CONTROL, WD_RST, WD_RST));
  }
#ifdef USE_BQ25896_STATUS_PUBLISHER
  if (this->status_publisher_ != nullptr)
    this->status_publisher_(status);
#endif
#ifdef USE_BQ25896_SENSOR
  // 20 mV steps from 2.304 V; VBUSV 100 mV steps from 2.6 V, with VBUS_GD in bit 7; ICHGR 50 mA steps
  PUBLISH_STATE(this->battery_voltage_sensor_, 2.304f + (adc[0] & 0x7F) * 0.02f);
  PUBLISH_STATE(this->system_voltage_sensor_, 2.304f + (adc[1] & 0x7F) * 0.02f);
  PUBLISH_STATE(this->bus_voltage_sensor_, (adc[3] & 0x80) != 0 ? 2.6f + (adc[3] & 0x7F) * 0.1f : 0.0f);
  PUBLISH_STATE(this->charge_current_sensor_, (adc[4] & 0x7F) * 0.05f);
#endif
}

}  // namespace esphome::bq25896
