#pragma once

#ifdef USE_ESP32_VARIANT_ESP32S3

#include <array>

#include "config_register.h"
#include "epaper_parallel.h"

namespace esphome::epaper_parallel {

/// A panel whose LE, STV, OE, MODE and power switch are outputs of a 74HCT4094 shift register, as on the LilyGo
/// T5-ePaper-S3. The register inputs are LCD data lines 10 to 12, so each line starts with the register writes that
/// pulse LE, and SPH is the inverted data line. Between frames the CPU drives the register inputs to switch the
/// panel power.
class EPaperParallelShiftRegister final : public EPaperParallel {
 public:
  using EPaperParallel::EPaperParallel;

  void set_config_register_pins(uint8_t data, uint8_t clock, uint8_t strobe) {
    this->register_pins_ = {data, clock, strobe};
  }
  // Holds the bus words of the first line: first_line_size(width) of them
  void set_first_line_buffer(uint32_t *buffer) { this->first_line_words_ = buffer; }
  static constexpr size_t first_line_size(size_t width) { return (ConfigRegister::LATCH_WORDS + width / 4) / 2; }

 protected:
  void setup_control() override;
  uint8_t configure_bus(esp_lcd_rgb_panel_config_t &config) override;
  void request_power(bool on) override;
  // The register switches the power on in request_power()
  bool power_good() const override { return true; }
  void set_panel_outputs(bool on) override;
  void prepare_frames() override;
  void dump_control_config() override;
  void powerdown_control() override;

  // Takes the register inputs from the LCD, the strobe first, so a frame still running cannot latch a value it
  // has only partly shifted in
  void take_register_pins_();
  // Writes the register from the CPU, between updates or when one stops early
  void write_register_(uint8_t value);

  // Data, clock and strobe, in the order of the bus lines
  std::array<uint8_t, 3> register_pins_{};
  // The row latch words at the start of each line after the first
  alignas(4) std::array<uint16_t, ConfigRegister::LATCH_WORDS> prefix_words_{};
  // Every bus word of the first line, built once in configure_bus()
  uint32_t *first_line_words_{nullptr};
  // What the register outputs now, without LE
  uint8_t value_{0};
  // The CPU drives the register inputs, not the LCD
  bool on_gpio_{false};
};

}  // namespace esphome::epaper_parallel
#endif  // USE_ESP32_VARIANT_ESP32S3
