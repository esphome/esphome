#pragma once

// Host double for the BSEC 1.x library: just the types, constants and calls the component uses. The BME68x
// sensor API it drives comes from bme68x_double.h.
// A test arms one reading with bsec_double::arm(); the next sensor run hands those outputs to the component.
#include <cstdint>
#include <cstring>

#include "bsec_types.h"

#include "bme68x_double.h"

static constexpr uint32_t BSEC_PROCESS_PRESSURE = 1 << (BSEC_INPUT_PRESSURE - 1);
static constexpr uint32_t BSEC_PROCESS_TEMPERATURE = 1 << (BSEC_INPUT_TEMPERATURE - 1);
static constexpr uint32_t BSEC_PROCESS_HUMIDITY = 1 << (BSEC_INPUT_HUMIDITY - 1);
static constexpr uint32_t BSEC_PROCESS_GAS = 1 << (BSEC_INPUT_GASRESISTOR - 1);

namespace bsec_double {
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
inline bsec_output_t outputs[BSEC_NUMBER_OUTPUTS];
inline uint8_t num_outputs = 0;
inline bool armed = false;
// Counts bsec_get_state calls, which the component makes only when it saves its state.
inline int get_state_calls = 0;
// The blob and length the last bsec_set_configuration call received.
inline uint8_t config[BSEC_MAX_PROPERTY_BLOB_SIZE]{};
inline uint32_t config_size = 0;
// The inputs the last bsec_do_steps call received.
inline bsec_input_t inputs[BSEC_MAX_PHYSICAL_SENSOR]{};
inline uint8_t num_inputs = 0;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

inline void arm(const bsec_output_t *reading, uint8_t count) {
  std::memcpy(outputs, reading, count * sizeof(bsec_output_t));
  num_outputs = count;
  armed = true;
  bme68x_double::new_data = true;
}
}  // namespace bsec_double

inline bsec_library_return_t bsec_init() { return BSEC_OK; }
inline bsec_library_return_t bsec_get_version(bsec_version_t *version) {
  *version = {};
  return BSEC_OK;
}
inline bsec_library_return_t bsec_set_configuration(const uint8_t *config, uint32_t size, uint8_t *, uint32_t) {
  std::memcpy(bsec_double::config, config, size < sizeof(bsec_double::config) ? size : sizeof(bsec_double::config));
  bsec_double::config_size = size;
  return BSEC_OK;
}
inline bsec_library_return_t bsec_update_subscription(const bsec_sensor_configuration_t *, uint8_t,
                                                      bsec_sensor_configuration_t *, uint8_t *) {
  return BSEC_OK;
}
// Asks for data processing, without a measurement, only while a reading is armed. trigger_measurement stays 0, so
// read_() runs in the same loop() pass; on hardware it runs later from the measurement timeout.
inline bsec_library_return_t bsec_sensor_control(int64_t, bsec_bme_settings_t *settings) {
  *settings = {};
  if (bsec_double::armed)
    settings->process_data =
        BSEC_PROCESS_TEMPERATURE | BSEC_PROCESS_HUMIDITY | BSEC_PROCESS_PRESSURE | BSEC_PROCESS_GAS;
  return BSEC_OK;
}
inline bsec_library_return_t bsec_do_steps(const bsec_input_t *inputs, uint8_t num_inputs, bsec_output_t *outputs,
                                           uint8_t *num_outputs) {
  bsec_double::num_inputs = num_inputs < BSEC_MAX_PHYSICAL_SENSOR ? num_inputs : BSEC_MAX_PHYSICAL_SENSOR;
  std::memcpy(bsec_double::inputs, inputs, bsec_double::num_inputs * sizeof(bsec_input_t));
  std::memcpy(outputs, bsec_double::outputs, bsec_double::num_outputs * sizeof(bsec_output_t));
  *num_outputs = bsec_double::num_outputs;
  bsec_double::armed = false;
  bme68x_double::new_data = false;
  return BSEC_OK;
}
inline bsec_library_return_t bsec_set_state(const uint8_t *, uint32_t, uint8_t *, uint32_t) { return BSEC_OK; }
inline bsec_library_return_t bsec_get_state(uint8_t, uint8_t *, uint32_t, uint8_t *, uint32_t,
                                            uint32_t *num_serialized_state) {
  bsec_double::get_state_calls++;
  *num_serialized_state = 0;
  return BSEC_OK;
}
