#pragma once

// Host double for the BSEC2 and BME68x libraries: just the types, constants and calls the component uses.
// Every call succeeds; the tests drive the publish path directly.
#include <cstdint>

// Shared with the BSEC 1.x double in bme680_bsec/__sdk; see that file.
#include <bsec_types.h>

// Shared with the BSEC 1.x double in bme680_bsec/__sdk; see that file.
#include <bme68x_double.h>

static constexpr uint32_t BSEC_INSTANCE_SIZE = 8;
static constexpr uint16_t BSEC_TOTAL_HEAT_DUR = 140;
#define BSEC_CHECK_INPUT(x, shift) ((x) & (1 << ((shift) - 1)))

namespace bsec2_double {
// Counts bsec_get_state_m calls, which the component makes only when it saves its state.
inline int get_state_calls = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace bsec2_double

inline bsec_library_return_t bsec_init_m(void *) { return BSEC_OK; }
inline bsec_library_return_t bsec_get_version_m(void *, bsec_version_t *version) {
  *version = {};
  return BSEC_OK;
}
inline bsec_library_return_t bsec_set_configuration_m(void *, const uint8_t *, uint32_t, uint8_t *, uint32_t) {
  return BSEC_OK;
}
inline bsec_library_return_t bsec_update_subscription_m(void *, const bsec_sensor_configuration_t *, uint8_t,
                                                        bsec_sensor_configuration_t *, uint8_t *) {
  return BSEC_OK;
}
inline bsec_library_return_t bsec_sensor_control_m(void *, int64_t, bsec_bme_settings_t *settings) {
  *settings = {};
  return BSEC_OK;
}
inline bsec_library_return_t bsec_do_steps_m(void *, const bsec_input_t *, uint8_t, bsec_output_t *,
                                             uint8_t *num_outputs) {
  *num_outputs = 0;
  return BSEC_OK;
}
inline bsec_library_return_t bsec_set_state_m(void *, const uint8_t *, uint32_t, uint8_t *, uint32_t) {
  return BSEC_OK;
}
inline bsec_library_return_t bsec_get_state_m(void *, uint8_t, uint8_t *, uint32_t, uint8_t *, uint32_t,
                                              uint32_t *num_serialized_state) {
  bsec2_double::get_state_calls++;
  *num_serialized_state = 0;
  return BSEC_OK;
}
