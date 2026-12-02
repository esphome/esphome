#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MAX31855_LINEARIZE

namespace esphome::max31855 {

/// NIST ITS-90 range of the type K inverse polynomials, in mV.
static constexpr float K_TYPE_MV_MIN = -5.891f;
static constexpr float K_TYPE_MV_MAX = 54.886f;
/// One MAX31855 step (0.25 °C at 41.276 uV/°C), in mV. The range ends above are
/// rounded to 1 uV and the chip rounds to its steps, so a reading at either end
/// can land up to this far outside; such readings are clamped to the end.
static constexpr float K_TYPE_MV_TOLERANCE = 0.25f * 0.041276f;

/// Type K thermoelectric voltage in mV for a temperature in °C (NIST ITS-90).
float k_type_mv(float t);

/// Type K temperature in °C for a thermoelectric voltage in mV (NIST ITS-90
/// inverse). NAN more than K_TYPE_MV_TOLERANCE outside K_TYPE_MV_MIN..K_TYPE_MV_MAX;
/// within the tolerance, the end of the range.
float k_type_celsius(float mv);

/// Correct a MAX31855 reading. The chip reports t_chip = t_cj + V_tc / 41.276 uV/°C,
/// a straight-line approximation of the type K curve. Recover V_tc, add the NIST
/// voltage of the cold junction, and convert the sum back with the NIST inverse.
/// NAN when the result falls outside the NIST range.
float k_type_linearize(float t_chip, float t_cj);

}  // namespace esphome::max31855

#endif  // USE_MAX31855_LINEARIZE
