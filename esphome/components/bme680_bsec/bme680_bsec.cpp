#include "bme680_bsec.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#include <type_traits>

namespace esphome::bme680_bsec {
#ifdef USE_BSEC
ESPHOME_LOG_TAG(TAG, "bme680_bsec.sensor");

static constexpr uint32_t READ_TIMEOUT_ID = 0;

PROGMEM_STRING_TABLE(IaqAccuracyStrings, "Stabilizing", "Uncertain", "Calibrating", "Calibrated");

std::vector<BME680BSECComponent *>
    BME680BSECComponent::instances;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
uint8_t BME680BSECComponent::work_buffer_[BSEC_MAX_WORKBUFFER_SIZE] = {0};

void BME680BSECComponent::setup() {
  BME680BSECComponent::instances.push_back(this);

  this->bsec_state_data_valid_ = false;

  // Initialize the bme68x_ structure (passed-in to the bme68x_* functions) and the BME68x device
  this->bme68x_.intf = BME68X_I2C_INTF;
  this->bme68x_.intf_ptr = this;  // Handed back to the read, write and delay callbacks below
  this->bme68x_.read = BME680BSECComponent::read_bytes_wrapper;
  this->bme68x_.write = BME680BSECComponent::write_bytes_wrapper;
  this->bme68x_.delay_us = BME680BSECComponent::delay_us;
  this->bme68x_.amb_temp = 25;

  this->bme68x_status_ = bme68x_init(&this->bme68x_);
  if (this->bme68x_status_ != BME68X_OK) {
    this->mark_failed();
    return;
  }

  // Initialize the BSEC library
  if (this->reinit_bsec_lib_() != 0) {
    this->mark_failed();
    return;
  }

  // Load the BSEC library state from storage
  this->load_state_();
}

// BSEC configuration blobs, kept in flash
static constexpr uint8_t CONFIG_33V_300S[] PROGMEM = {
#include "config/generic_33v_300s_28d/bsec_iaq.txt"
};
static constexpr uint8_t CONFIG_18V_300S[] PROGMEM = {
#include "config/generic_18v_300s_28d/bsec_iaq.txt"
};
static constexpr uint8_t CONFIG_33V_3S[] PROGMEM = {
#include "config/generic_33v_3s_28d/bsec_iaq.txt"
};
static constexpr uint8_t CONFIG_18V_3S[] PROGMEM = {
#include "config/generic_18v_3s_28d/bsec_iaq.txt"
};
static_assert(sizeof(CONFIG_33V_300S) <= BSEC_MAX_PROPERTY_BLOB_SIZE &&
              sizeof(CONFIG_18V_300S) <= BSEC_MAX_PROPERTY_BLOB_SIZE &&
              sizeof(CONFIG_33V_3S) <= BSEC_MAX_PROPERTY_BLOB_SIZE &&
              sizeof(CONFIG_18V_3S) <= BSEC_MAX_PROPERTY_BLOB_SIZE);

void BME680BSECComponent::set_config_() {
  const bool v33 = this->supply_voltage_ == SUPPLY_VOLTAGE_3V3;
  const uint8_t *source;
  size_t size;
  if (this->sample_rate_ == SAMPLE_RATE_ULP) {
    source = v33 ? CONFIG_33V_300S : CONFIG_18V_300S;
    size = v33 ? sizeof(CONFIG_33V_300S) : sizeof(CONFIG_18V_300S);
  } else {  // SAMPLE_RATE_LP
    source = v33 ? CONFIG_33V_3S : CONFIG_18V_3S;
    size = v33 ? sizeof(CONFIG_33V_3S) : sizeof(CONFIG_18V_3S);
  }
  // BSEC reads the blob with plain loads, so copy the selected one to RAM
  uint8_t config[BSEC_MAX_PROPERTY_BLOB_SIZE]{};
  progmem_memcpy(config, source, size);
  this->bsec_status_ =
      bsec_set_configuration(config, BSEC_MAX_PROPERTY_BLOB_SIZE, this->work_buffer_, sizeof(this->work_buffer_));
}

float BME680BSECComponent::calc_sensor_sample_rate_(SampleRate sample_rate) {
  if (sample_rate == SAMPLE_RATE_DEFAULT) {
    sample_rate = this->sample_rate_;
  }
  return sample_rate == SAMPLE_RATE_ULP ? BSEC_SAMPLE_RATE_ULP : BSEC_SAMPLE_RATE_LP;
}

void BME680BSECComponent::update_subscription_() {
  bsec_sensor_configuration_t virtual_sensors[BSEC_NUMBER_OUTPUTS];
  int num_virtual_sensors = 0;

  if (this->iaq_sensor_) {
    virtual_sensors[num_virtual_sensors].sensor_id =
        this->iaq_mode_ == IAQ_MODE_STATIC ? BSEC_OUTPUT_STATIC_IAQ : BSEC_OUTPUT_IAQ;
    virtual_sensors[num_virtual_sensors].sample_rate = this->calc_sensor_sample_rate_(SAMPLE_RATE_DEFAULT);
    num_virtual_sensors++;
  }

  if (this->co2_equivalent_sensor_) {
    virtual_sensors[num_virtual_sensors].sensor_id = BSEC_OUTPUT_CO2_EQUIVALENT;
    virtual_sensors[num_virtual_sensors].sample_rate = this->calc_sensor_sample_rate_(SAMPLE_RATE_DEFAULT);
    num_virtual_sensors++;
  }

  if (this->breath_voc_equivalent_sensor_) {
    virtual_sensors[num_virtual_sensors].sensor_id = BSEC_OUTPUT_BREATH_VOC_EQUIVALENT;
    virtual_sensors[num_virtual_sensors].sample_rate = this->calc_sensor_sample_rate_(SAMPLE_RATE_DEFAULT);
    num_virtual_sensors++;
  }

  if (this->pressure_sensor_) {
    virtual_sensors[num_virtual_sensors].sensor_id = BSEC_OUTPUT_RAW_PRESSURE;
    virtual_sensors[num_virtual_sensors].sample_rate = this->calc_sensor_sample_rate_(this->pressure_sample_rate_);
    num_virtual_sensors++;
  }

  if (this->gas_resistance_sensor_) {
    virtual_sensors[num_virtual_sensors].sensor_id = BSEC_OUTPUT_RAW_GAS;
    virtual_sensors[num_virtual_sensors].sample_rate = this->calc_sensor_sample_rate_(SAMPLE_RATE_DEFAULT);
    num_virtual_sensors++;
  }

  if (this->temperature_sensor_) {
    virtual_sensors[num_virtual_sensors].sensor_id = BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE;
    virtual_sensors[num_virtual_sensors].sample_rate = this->calc_sensor_sample_rate_(this->temperature_sample_rate_);
    num_virtual_sensors++;
  }

  if (this->humidity_sensor_) {
    virtual_sensors[num_virtual_sensors].sensor_id = BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY;
    virtual_sensors[num_virtual_sensors].sample_rate = this->calc_sensor_sample_rate_(this->humidity_sample_rate_);
    num_virtual_sensors++;
  }

  bsec_sensor_configuration_t sensor_settings[BSEC_MAX_PHYSICAL_SENSOR];
  uint8_t num_sensor_settings = BSEC_MAX_PHYSICAL_SENSOR;
  this->bsec_status_ =
      bsec_update_subscription(virtual_sensors, num_virtual_sensors, sensor_settings, &num_sensor_settings);
  ESP_LOGV(TAG, "%s: updating subscription for %d virtual sensors (out=%d sensors)", this->device_id_,
           num_virtual_sensors, num_sensor_settings);
}

void BME680BSECComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "%s via BSEC:", this->device_id_);

  bsec_version_t version;
  bsec_get_version(&version);
  ESP_LOGCONFIG(TAG, "  BSEC Version: %d.%d.%d.%d", version.major, version.minor, version.major_bugfix,
                version.minor_bugfix);

  LOG_I2C_DEVICE(this);

  if (this->is_failed()) {
    ESP_LOGE(TAG, "Communication failed (BSEC Status: %d, BME68x Status: %d)", this->bsec_status_,
             this->bme68x_status_);
  }

  ESP_LOGCONFIG(TAG,
                "  Temperature Offset: %.2f\n"
                "  IAQ Mode: %s\n"
                "  Supply Voltage: %sV\n"
                "  Sample Rate: %s\n"
                "  State Save Interval: %" PRIu32 "ms",
                this->temperature_offset_,
                this->iaq_mode_ == IAQ_MODE_STATIC ? LOG_STR_LITERAL("Static") : LOG_STR_LITERAL("Mobile"),
                this->supply_voltage_ == SUPPLY_VOLTAGE_3V3 ? LOG_STR_LITERAL("3.3") : LOG_STR_LITERAL("1.8"),
                BME680_BSEC_SAMPLE_RATE_LOG(this->sample_rate_), this->state_save_interval_ms_);

  LOG_SENSOR("  ", "Temperature", this->temperature_sensor_);
  ESP_LOGCONFIG(TAG, "    Sample Rate: %s", BME680_BSEC_SAMPLE_RATE_LOG(this->temperature_sample_rate_));
  LOG_SENSOR("  ", "Pressure", this->pressure_sensor_);
  ESP_LOGCONFIG(TAG, "    Sample Rate: %s", BME680_BSEC_SAMPLE_RATE_LOG(this->pressure_sample_rate_));
  LOG_SENSOR("  ", "Humidity", this->humidity_sensor_);
  ESP_LOGCONFIG(TAG, "    Sample Rate: %s", BME680_BSEC_SAMPLE_RATE_LOG(this->humidity_sample_rate_));
  LOG_SENSOR("  ", "Gas Resistance", this->gas_resistance_sensor_);
  LOG_SENSOR("  ", "IAQ", this->iaq_sensor_);
  LOG_SENSOR("  ", "Numeric IAQ Accuracy", this->iaq_accuracy_sensor_);
  LOG_TEXT_SENSOR("  ", "IAQ Accuracy", this->iaq_accuracy_text_sensor_);
  LOG_SENSOR("  ", "CO2 Equivalent", this->co2_equivalent_sensor_);
  LOG_SENSOR("  ", "Breath VOC Equivalent", this->breath_voc_equivalent_sensor_);
}

void BME680BSECComponent::loop() {
  this->run_();

  if (this->bsec_status_ < BSEC_OK || this->bme68x_status_ < BME68X_OK) {
    this->status_set_error();
  } else {
    this->status_clear_error();
  }
  this->status_comm_result(this->bsec_status_ <= BSEC_OK && this->bme68x_status_ <= BME68X_OK, nullptr);

  // Publish a single waiting state. All of them in one call take too long.
  if (this->pending_.empty())
    return;
  const PublishSlot slot = this->pending_.front();
  this->pending_.pop();
  this->pending_mask_.erase(slot);
  switch (slot) {
    case PUBLISH_SLOT_IAQ:
      this->publish_sensor_(this->iaq_sensor_, this->pending_values_[slot]);
      break;
    case PUBLISH_SLOT_IAQ_ACCURACY_TEXT:
      this->publish_sensor_(this->iaq_accuracy_text_sensor_,
                            IaqAccuracyStrings::get_progmem_str(this->pending_accuracy_));
      break;
    case PUBLISH_SLOT_IAQ_ACCURACY:
      this->publish_sensor_(this->iaq_accuracy_sensor_, this->pending_accuracy_, true);
      break;
    case PUBLISH_SLOT_SAVE_STATE:
      this->save_state_(this->pending_accuracy_);
      break;
    case PUBLISH_SLOT_CO2_EQUIVALENT:
      this->publish_sensor_(this->co2_equivalent_sensor_, this->pending_values_[slot]);
      break;
    case PUBLISH_SLOT_BREATH_VOC_EQUIVALENT:
      this->publish_sensor_(this->breath_voc_equivalent_sensor_, this->pending_values_[slot]);
      break;
    case PUBLISH_SLOT_PRESSURE:
      this->publish_sensor_(this->pressure_sensor_, this->pending_values_[slot]);
      break;
    case PUBLISH_SLOT_GAS_RESISTANCE:
      this->publish_sensor_(this->gas_resistance_sensor_, this->pending_values_[slot]);
      break;
    case PUBLISH_SLOT_TEMPERATURE:
      this->publish_sensor_(this->temperature_sensor_, this->pending_values_[slot]);
      break;
    case PUBLISH_SLOT_HUMIDITY:
      this->publish_sensor_(this->humidity_sensor_, this->pending_values_[slot]);
      break;
    default:
      break;
  }
}

void BME680BSECComponent::queue_publish_(PublishSlot slot) {
  if (!this->pending_mask_.count(slot)) {
    this->pending_mask_.insert(slot);
    this->pending_.push(slot);
  }
}

void BME680BSECComponent::run_() {
  int64_t curr_time_ns = this->get_time_ns_();
  if (curr_time_ns < this->next_call_ns_) {
    return;
  }

  ESP_LOGV(TAG, "%s: Performing sensor run", this->device_id_);

  // Restore BSEC library state
  // The reinit_bsec_lib_ method is computationally expensive: it takes 1200÷2900 microseconds on a ESP32.
  // It can be skipped entirely when there is only one device (since the BSEC library won't be shared)
  if (BME680BSECComponent::instances.size() > 1) {
    int res = this->reinit_bsec_lib_();
    if (res != 0)
      return;
  }

  this->bsec_status_ = bsec_sensor_control(curr_time_ns, &this->bsec_settings_);
  if (this->bsec_status_ < BSEC_OK) {
    ESP_LOGW(TAG, "Failed to fetch sensor control settings (BSEC Error Code %d)", this->bsec_status_);
    return;
  }
  this->next_call_ns_ = this->bsec_settings_.next_call;

  if (this->bsec_settings_.trigger_measurement) {
    this->bme68x_conf_.filter = BME68X_FILTER_OFF;
    this->bme68x_conf_.odr = BME68X_ODR_NONE;
    this->bme68x_conf_.os_hum = this->bsec_settings_.humidity_oversampling;
    this->bme68x_conf_.os_temp = this->bsec_settings_.temperature_oversampling;
    this->bme68x_conf_.os_pres = this->bsec_settings_.pressure_oversampling;
    this->bme68x_status_ = bme68x_set_conf(&this->bme68x_conf_, &this->bme68x_);
    if (this->bme68x_status_ < BME68X_OK) {
      ESP_LOGW(TAG, "Failed to set sensor settings (BME68x Error Code %d)", this->bme68x_status_);
      return;
    }

    this->bme68x_heatr_conf_.enable = this->bsec_settings_.run_gas;
    this->bme68x_heatr_conf_.heatr_temp = this->bsec_settings_.heater_temperature;
    this->bme68x_heatr_conf_.heatr_dur = this->bsec_settings_.heating_duration;
    this->bme68x_status_ = bme68x_set_heatr_conf(BME68X_FORCED_MODE, &this->bme68x_heatr_conf_, &this->bme68x_);
    if (this->bme68x_status_ < BME68X_OK) {
      ESP_LOGW(TAG, "Failed to set heater settings (BME68x Error Code %d)", this->bme68x_status_);
      return;
    }

    this->bme68x_status_ = bme68x_set_op_mode(BME68X_FORCED_MODE, &this->bme68x_);
    if (this->bme68x_status_ < BME68X_OK) {
      ESP_LOGW(TAG, "Failed to set sensor mode (BME68x Error Code %d)", this->bme68x_status_);
      return;
    }

    // The driver reports the measurement duration in microseconds and the heater duration is in milliseconds
    uint32_t meas_dur_us = bme68x_get_meas_dur(BME68X_FORCED_MODE, &this->bme68x_conf_, &this->bme68x_) +
                           static_cast<uint32_t>(this->bme68x_heatr_conf_.heatr_dur) * 1000U;
    uint32_t meas_dur = (meas_dur_us + 999U) / 1000U;

    // Since we are about to go "out of scope" in the loop, take a snapshot of the state now so we can restore it later
    // TODO: it would be interesting to see if this is really needed here, or if it's needed only after each
    // bsec_do_steps() call
    if (BME680BSECComponent::instances.size() > 1)
      this->snapshot_state_();

    ESP_LOGV(TAG, "Queueing read in %" PRIu32 "ms", meas_dur);
    this->set_timeout(READ_TIMEOUT_ID, meas_dur, [this]() { this->read_(); });
  } else {
    ESP_LOGV(TAG, "Measurement not required");
    this->read_();
  }
}

void BME680BSECComponent::read_() {
  ESP_LOGV(TAG, "%s: Reading data", this->device_id_);
  int64_t curr_time_ns = this->get_time_ns_();

  if (this->bsec_settings_.trigger_measurement) {
    // The sensor returns to sleep mode once the measurement is done
    uint8_t op_mode = BME68X_FORCED_MODE;
    uint32_t start = millis();
    while (op_mode != BME68X_SLEEP_MODE) {
      if (millis() - start > 50) {
        ESP_LOGE(TAG, "Timeout waiting for BME68x to enter sleep mode");
        return;
      }
      this->bme68x_status_ = bme68x_get_op_mode(&op_mode, &this->bme68x_);
      if (this->bme68x_status_ != BME68X_OK) {
        ESP_LOGE(TAG, "Failed to get sensor mode (BME68x Error Code %d)", this->bme68x_status_);
        return;
      }
    }
  }

  if (!this->bsec_settings_.process_data) {
    ESP_LOGV(TAG, "Data processing not required");
    return;
  }

  // The driver is built with floating point readings: degrees Celsius, percent relative humidity, pascal and ohm
  struct bme68x_data data;
  static_assert(std::is_same_v<decltype(data.temperature), float>, "BSEC expects the BME68x driver's float readings");
  uint8_t num_fields = 0;
  this->bme68x_status_ = bme68x_get_data(BME68X_FORCED_MODE, &data, &num_fields, &this->bme68x_);
  if (this->bme68x_status_ == BME68X_W_NO_NEW_DATA) {
    this->bme68x_status_ = BME68X_OK;
    ESP_LOGD(TAG, "BME68x did not report new data");
    return;
  }
  if (this->bme68x_status_ != BME68X_OK) {
    ESP_LOGW(TAG, "Failed to get sensor data (BME68x Error Code %d)", this->bme68x_status_);
    return;
  }
  if (num_fields < 1 || !(data.status & BME68X_NEW_DATA_MSK)) {
    ESP_LOGD(TAG, "BME68x did not report new data");
    return;
  }

  bsec_input_t inputs[BSEC_MAX_PHYSICAL_SENSOR];  // Temperature, Pressure, Humidity & Gas Resistance
  uint8_t num_inputs = 0;

  if (this->bsec_settings_.process_data & BSEC_PROCESS_TEMPERATURE) {
    inputs[num_inputs].sensor_id = BSEC_INPUT_TEMPERATURE;
    inputs[num_inputs].signal = data.temperature;
    inputs[num_inputs].time_stamp = curr_time_ns;
    num_inputs++;

    // Temperature offset from the real temperature due to external heat sources
    inputs[num_inputs].sensor_id = BSEC_INPUT_HEATSOURCE;
    inputs[num_inputs].signal = this->temperature_offset_;
    inputs[num_inputs].time_stamp = curr_time_ns;
    num_inputs++;
  }
  if (this->bsec_settings_.process_data & BSEC_PROCESS_HUMIDITY) {
    inputs[num_inputs].sensor_id = BSEC_INPUT_HUMIDITY;
    inputs[num_inputs].signal = data.humidity;
    inputs[num_inputs].time_stamp = curr_time_ns;
    num_inputs++;
  }
  if (this->bsec_settings_.process_data & BSEC_PROCESS_PRESSURE) {
    inputs[num_inputs].sensor_id = BSEC_INPUT_PRESSURE;
    inputs[num_inputs].signal = data.pressure;
    inputs[num_inputs].time_stamp = curr_time_ns;
    num_inputs++;
  }
  if (this->bsec_settings_.process_data & BSEC_PROCESS_GAS) {
    if (data.status & BME68X_GASM_VALID_MSK) {
      inputs[num_inputs].sensor_id = BSEC_INPUT_GASRESISTOR;
      inputs[num_inputs].signal = data.gas_resistance;
      inputs[num_inputs].time_stamp = curr_time_ns;
      num_inputs++;
    } else {
      ESP_LOGD(TAG, "BME68x did not report gas data");
    }
  }
  if (num_inputs < 1) {
    ESP_LOGD(TAG, "No signal inputs available for BSEC");
    return;
  }

  // Restore BSEC library state
  // The reinit_bsec_lib_ method is computationally expensive: it takes 1200÷2900 microseconds on a ESP32.
  // It can be skipped entirely when there is only one device (since the BSEC library won't be shared)
  if (BME680BSECComponent::instances.size() > 1) {
    int res = this->reinit_bsec_lib_();
    if (res != 0)
      return;
    // Now that the BSEC library has been re-initialized, bsec_sensor_control *NEEDS* to be called in order to support
    // multiple devices with a different set of enabled sensors (even if the bsec_settings_ data is not used)
    this->bsec_status_ = bsec_sensor_control(curr_time_ns, &this->bsec_settings_);
    if (this->bsec_status_ < BSEC_OK) {
      ESP_LOGW(TAG, "Failed to fetch sensor control settings (BSEC Error Code %d)", this->bsec_status_);
      return;
    }
  }

  bsec_output_t outputs[BSEC_NUMBER_OUTPUTS];
  uint8_t num_outputs = BSEC_NUMBER_OUTPUTS;
  this->bsec_status_ = bsec_do_steps(inputs, num_inputs, outputs, &num_outputs);
  if (this->bsec_status_ != BSEC_OK) {
    ESP_LOGW(TAG, "BSEC failed to process signals (BSEC Error Code %d)", this->bsec_status_);
    return;
  }
  ESP_LOGV(TAG, "%s: after bsec_do_steps: num_inputs=%d num_outputs=%d", this->device_id_, num_inputs, num_outputs);

  // Since we are about to go "out of scope" in the loop, take a snapshot of the state now so we can restore it later
  if (BME680BSECComponent::instances.size() > 1)
    this->snapshot_state_();

  if (num_outputs < 1) {
    ESP_LOGD(TAG, "No signal outputs provided by BSEC");
    return;
  }

  this->publish_(outputs, num_outputs);
}

void BME680BSECComponent::publish_(const bsec_output_t *outputs, uint8_t num_outputs) {
  ESP_LOGV(TAG, "%s: Queuing sensor state publish actions", this->device_id_);
  for (uint8_t i = 0; i < num_outputs; i++) {
    float signal = outputs[i].signal;
    switch (outputs[i].sensor_id) {
      case BSEC_OUTPUT_IAQ:
      case BSEC_OUTPUT_STATIC_IAQ:
        this->pending_accuracy_ = std::min<uint8_t>(outputs[i].accuracy, IaqAccuracyStrings::LAST_INDEX);
        this->queue_publish_<PUBLISH_SLOT_IAQ>(signal);
        this->queue_publish_(PUBLISH_SLOT_IAQ_ACCURACY_TEXT);
        this->queue_publish_(PUBLISH_SLOT_IAQ_ACCURACY);
        // Queue up an opportunity to save state
        this->queue_publish_(PUBLISH_SLOT_SAVE_STATE);
        break;
      case BSEC_OUTPUT_CO2_EQUIVALENT:
        this->queue_publish_<PUBLISH_SLOT_CO2_EQUIVALENT>(signal);
        break;
      case BSEC_OUTPUT_BREATH_VOC_EQUIVALENT:
        this->queue_publish_<PUBLISH_SLOT_BREATH_VOC_EQUIVALENT>(signal);
        break;
      case BSEC_OUTPUT_RAW_PRESSURE:
        this->queue_publish_<PUBLISH_SLOT_PRESSURE>(signal / 100.0f);
        break;
      case BSEC_OUTPUT_RAW_GAS:
        this->queue_publish_<PUBLISH_SLOT_GAS_RESISTANCE>(signal);
        break;
      case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE:
        this->queue_publish_<PUBLISH_SLOT_TEMPERATURE>(signal);
        break;
      case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY:
        this->queue_publish_<PUBLISH_SLOT_HUMIDITY>(signal);
        break;
    }
  }
}

int64_t BME680BSECComponent::get_time_ns_() {
  int64_t time_ms = millis();
  if (this->last_time_ms_ > time_ms) {
    this->millis_overflow_counter_++;
  }
  this->last_time_ms_ = time_ms;

  return (time_ms + ((int64_t) this->millis_overflow_counter_ << 32)) * INT64_C(1000000);
}

void BME680BSECComponent::publish_sensor_(sensor::Sensor *sensor, float value, bool change_only) {
  if (!sensor || (change_only && sensor->has_state() && sensor->state == value)) {
    return;
  }
  sensor->publish_state(value);
}

void BME680BSECComponent::publish_sensor_(text_sensor::TextSensor *sensor, ProgmemStr value) {
  if (!sensor ||
      (sensor->has_state() && ESPHOME_strcmp_P(sensor->state.c_str(), reinterpret_cast<ESPHOME_PGM_P>(value)) == 0)) {
    return;
  }
  sensor->publish_state(value);
}

// Communication function - read
// The last parameter is the "intf_ptr" member of our "bme68x_" object (the component), which is passed-back here as-is
int8_t BME680BSECComponent::read_bytes_wrapper(uint8_t a_register, uint8_t *data, uint32_t len, void *intf_ptr) {
  auto *inst = static_cast<BME680BSECComponent *>(intf_ptr);
  // Use the I2CDevice::read_bytes method to perform the actual I2C register read
  return inst->read_bytes(a_register, data, static_cast<uint8_t>(len)) ? 0 : -1;
}

// Communication function - write
// The last parameter is the "intf_ptr" member of our "bme68x_" object (the component), which is passed-back here as-is
int8_t BME680BSECComponent::write_bytes_wrapper(uint8_t a_register, const uint8_t *data, uint32_t len, void *intf_ptr) {
  auto *inst = static_cast<BME680BSECComponent *>(intf_ptr);
  // Use the I2CDevice::write_bytes method to perform the actual I2C register write
  return inst->write_bytes(a_register, data, static_cast<uint8_t>(len)) ? 0 : -1;
}

void BME680BSECComponent::delay_us(uint32_t period, void *) {
  ESP_LOGV(TAG, "Delaying for %" PRIu32 "us", period);
  delay_microseconds_safe(period);
}

// Fetch the BSEC library state and save it in the bsec_state_data_ member (volatile memory)
// Used to share the library when using more than one sensor
void BME680BSECComponent::snapshot_state_() {
  uint32_t num_serialized_state = BSEC_MAX_STATE_BLOB_SIZE;
  this->bsec_status_ = bsec_get_state(0, this->bsec_state_data_, BSEC_MAX_STATE_BLOB_SIZE, this->work_buffer_,
                                      sizeof(this->work_buffer_), &num_serialized_state);
  if (this->bsec_status_ != BSEC_OK) {
    ESP_LOGW(TAG, "%s: Failed to fetch BSEC library state for snapshot (BSEC Error Code %d)", this->device_id_,
             this->bsec_status_);
    return;
  }
  this->bsec_state_data_valid_ = true;
}

// Restores the BSEC library state from a snapshot in memory
// Used to share the library when using more than one sensor
void BME680BSECComponent::restore_state_() {
  if (!this->bsec_state_data_valid_) {
    ESP_LOGV(TAG, "%s: BSEC state data NOT valid, aborting restore_state_()", this->device_id_);
    return;
  }

  this->bsec_status_ =
      bsec_set_state(this->bsec_state_data_, BSEC_MAX_STATE_BLOB_SIZE, this->work_buffer_, sizeof(this->work_buffer_));
  if (this->bsec_status_ != BSEC_OK) {
    ESP_LOGW(TAG, "Failed to restore BSEC library state (BSEC Error Code %d)", this->bsec_status_);
    return;
  }
}

int BME680BSECComponent::reinit_bsec_lib_() {
  this->bsec_status_ = bsec_init();
  if (this->bsec_status_ != BSEC_OK) {
    this->mark_failed();
    return -1;
  }

  this->set_config_();
  if (this->bsec_status_ != BSEC_OK) {
    this->mark_failed();
    return -2;
  }

  this->restore_state_();

  this->update_subscription_();
  if (this->bsec_status_ != BSEC_OK) {
    this->mark_failed();
    return -3;
  }

  return 0;
}

void BME680BSECComponent::load_state_() {
  uint32_t hash = fnv1_hash_extend(fnv1_hash("bme680_bsec_state_"), this->device_id_);
  this->bsec_state_ = global_preferences->make_preference<uint8_t[BSEC_MAX_STATE_BLOB_SIZE]>(hash, true);

  if (!this->bsec_state_.load(&this->bsec_state_data_)) {
    // No saved BSEC library state available
    return;
  }

  ESP_LOGV(TAG, "%s: Loading BSEC library state", this->device_id_);
  this->bsec_status_ =
      bsec_set_state(this->bsec_state_data_, BSEC_MAX_STATE_BLOB_SIZE, this->work_buffer_, sizeof(this->work_buffer_));
  if (this->bsec_status_ != BSEC_OK) {
    ESP_LOGW(TAG, "%s: Failed to load BSEC library state (BSEC Error Code %d)", this->device_id_, this->bsec_status_);
    return;
  }
  // All OK: set the BSEC state data as valid
  this->bsec_state_data_valid_ = true;
  ESP_LOGI(TAG, "%s: Loaded BSEC library state", this->device_id_);
}

void BME680BSECComponent::save_state_(uint8_t accuracy) {
  if (accuracy < 3 || (millis() - this->last_state_save_ms_ < this->state_save_interval_ms_)) {
    return;
  }
  if (BME680BSECComponent::instances.size() <= 1) {
    // When a single device is in use, no snapshot is taken regularly so one is taken now
    // On multiple devices, a snapshot is taken at every loop, so there is no need to take one here
    this->snapshot_state_();
  }
  if (!this->bsec_state_data_valid_)
    return;

  ESP_LOGV(TAG, "%s: Saving state", this->device_id_);

  if (!this->bsec_state_.save(&this->bsec_state_data_)) {
    ESP_LOGW(TAG, "Failed to save state");
    return;
  }
  this->last_state_save_ms_ = millis();

  ESP_LOGI(TAG, "Saved state");
}
#endif
}  // namespace esphome::bme680_bsec
