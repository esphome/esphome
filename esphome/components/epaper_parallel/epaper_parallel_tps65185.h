#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32S3) && defined(USE_EPAPER_PARALLEL_TPS65185)

#include "epaper_parallel.h"
#include "esphome/components/tps65185/tps65185.h"
#include "esphome/core/gpio.h"

namespace esphome::epaper_parallel {

/// A panel powered by a TPS65185, with its control lines on GPIOs: LE is the LCD's HSYNC, SPH its DE and STV the
/// inverted data line. OE and MODE are optional pins, high during an update.
class EPaperParallelTPS65185 final : public EPaperParallel {
 public:
  using EPaperParallel::EPaperParallel;

  void set_pmic(tps65185::TPS65185 *pmic) { this->pmic_ = pmic; }
  void set_gate_pins(uint8_t le, uint8_t stv) {
    this->le_pin_ = le;
    this->stv_pin_ = stv;
  }
  void set_oe_pin(GPIOPin *pin) { this->oe_pin_ = pin; }
  void set_mode_pin(GPIOPin *pin) { this->mode_pin_ = pin; }

 protected:
  void setup_control_() override;
  uint8_t configure_bus_(esp_lcd_rgb_panel_config_t &config) override;
  void request_power_(bool on) override { this->pmic_->request_power(on); }
  bool power_good_() const override;
  bool power_failed_() const override;
  void set_panel_outputs_(bool on) override;
  void dump_control_config_() override;

  tps65185::TPS65185 *pmic_{nullptr};
  GPIOPin *oe_pin_{nullptr};
  GPIOPin *mode_pin_{nullptr};
  uint8_t le_pin_{0};
  uint8_t stv_pin_{0};
};

}  // namespace esphome::epaper_parallel
#endif  // USE_ESP32_VARIANT_ESP32S3 && USE_EPAPER_PARALLEL_TPS65185
