#ifndef ESPHOME_TEST_BME68X_DOUBLE_H
#define ESPHOME_TEST_BME68X_DOUBLE_H

// Host double for the BME68x sensor API: just the types, constants and calls the BSEC components use.
// Shared by the bme680_bsec and bme68x_bsec2 tests, whose doubles end up in one all-components test binary, so
// the types and the inline functions have one definition. An include guard, not #pragma once: the bme68x_bsec2
// tests reach this file through a copy in their own build directory.
#include <cstdint>

static constexpr int8_t BME68X_OK = 0;
static constexpr int8_t BME68X_W_NO_NEW_DATA = 2;
static constexpr uint8_t BME68X_ENABLE = 1;
static constexpr uint8_t BME68X_SLEEP_MODE = 0;
static constexpr uint8_t BME68X_FORCED_MODE = 1;
static constexpr uint8_t BME68X_PARALLEL_MODE = 2;
static constexpr uint8_t BME68X_FILTER_OFF = 0;
static constexpr uint8_t BME68X_ODR_NONE = 8;
static constexpr uint8_t BME68X_NEW_DATA_MSK = 0x80;
static constexpr uint8_t BME68X_GASM_VALID_MSK = 0x20;

enum bme68x_intf { BME68X_SPI_INTF, BME68X_I2C_INTF };

struct bme68x_dev {
  void *intf_ptr;
  bme68x_intf intf;
  int8_t amb_temp;
  int8_t (*read)(uint8_t, uint8_t *, uint32_t, void *);
  int8_t (*write)(uint8_t, const uint8_t *, uint32_t, void *);
  void (*delay_us)(uint32_t, void *);
};
struct bme68x_conf {
  uint8_t os_hum, os_temp, os_pres, filter, odr;
};
struct bme68x_heatr_conf {
  uint8_t enable;
  uint16_t heatr_temp;
  uint16_t heatr_dur;
  uint16_t *heatr_temp_prof;
  uint16_t *heatr_dur_prof;
  uint8_t profile_len;
  uint16_t shared_heatr_dur;
};
struct bme68x_data {
  uint8_t status;
  uint8_t gas_index;
  float temperature;
  float pressure;
  float humidity;
  float gas_resistance;
};

namespace bme68x_double {
// Whether bme68x_get_data has a new field to hand out. The BSEC 1.x double sets it while a reading is armed.
inline bool new_data = false;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
// The field bme68x_get_data hands out; the new data flag is added to its status.
inline bme68x_data reading{};  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
}  // namespace bme68x_double

inline int8_t bme68x_init(bme68x_dev *) { return BME68X_OK; }
inline int8_t bme68x_get_conf(bme68x_conf *conf, bme68x_dev *) {
  *conf = {};
  return BME68X_OK;
}
inline int8_t bme68x_set_conf(bme68x_conf *, bme68x_dev *) { return BME68X_OK; }
inline int8_t bme68x_set_heatr_conf(uint8_t, const bme68x_heatr_conf *, bme68x_dev *) { return BME68X_OK; }
inline int8_t bme68x_set_op_mode(uint8_t, bme68x_dev *) { return BME68X_OK; }
inline int8_t bme68x_get_op_mode(uint8_t *op_mode, bme68x_dev *) {
  *op_mode = BME68X_SLEEP_MODE;
  return BME68X_OK;
}
inline uint32_t bme68x_get_meas_dur(uint8_t, bme68x_conf *, bme68x_dev *) { return 0; }
inline int8_t bme68x_get_data(uint8_t, bme68x_data *data, uint8_t *n_data, bme68x_dev *) {
  if (!bme68x_double::new_data) {
    *n_data = 0;
    return BME68X_W_NO_NEW_DATA;
  }
  *data = bme68x_double::reading;
  data->status |= BME68X_NEW_DATA_MSK;
  *n_data = 1;
  return BME68X_OK;
}

#endif  // ESPHOME_TEST_BME68X_DOUBLE_H
