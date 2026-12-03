// Camera diagnostics for the ESP32-S3-ETH OV5640 kit: XCLK on GPIO3, the SCCB 0x30 to 0x3C readdress and a DVP pin
// activity count.
#pragma once
#include "driver/ledc.h"
#include "driver/gpio.h"
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

static inline void diag_xclk(uint32_t mhz) {
  if (mhz == 0) {
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    ESP_LOGI("diag", "xclk off");
    return;
  }
  ledc_timer_config_t t = {};
  t.speed_mode = LEDC_LOW_SPEED_MODE;
  t.duty_resolution = LEDC_TIMER_1_BIT;
  t.timer_num = LEDC_TIMER_0;
  t.freq_hz = mhz * 1000000;
  t.clk_cfg = LEDC_USE_APB_CLK;
  esp_err_t e = ledc_timer_config(&t);
  ledc_channel_config_t c = {};
  c.gpio_num = 3;
  c.speed_mode = LEDC_LOW_SPEED_MODE;
  c.channel = LEDC_CHANNEL_0;
  c.timer_sel = LEDC_TIMER_0;
  c.duty = 1;
  c.hpoint = 0;
  esp_err_t e2 = ledc_channel_config(&c);
  ESP_LOGI("diag", "xclk %u MHz: timer %s channel %s", (unsigned) mhz, esp_err_to_name(e), esp_err_to_name(e2));
}

static inline int diag_reg16(esphome::i2c::I2CBus *bus, uint8_t addr, uint16_t reg) {
  uint8_t w[2] = {(uint8_t) (reg >> 8), (uint8_t) reg};
  uint8_t r = 0;
  auto err = bus->write_readv(addr, w, 2, &r, 1);
  return err == esphome::i2c::ERROR_OK ? r : -(int) err;
}

// This OV5640 module answers at SCCB 0x30 (SCCB ID 0x60); esp32-camera expects 0x3C. Move it with XCLK running.
static inline void cam_readdress(esphome::i2c::I2CBus *bus) {
  diag_xclk(20);
  esphome::delay(20);
  uint8_t w[3] = {0x31, 0x00, 0x78};
  auto e = bus->write_readv(0x30, w, 3, nullptr, 0);
  ESP_LOGI("camtest", "SCCB 0x30 -> 0x3C: err %d, 0x3C chip id %d %d (negative: read error)", (int) e,
           diag_reg16(bus, 0x3C, 0x300A), diag_reg16(bus, 0x3C, 0x300B));
}

// Count level changes on the DVP control pins over about 50 ms of polling
static inline void diag_pins() {
  const int pins[] = {1, 16, 2, 39, 41, 18, 3};
  for (int p : pins) {
    int last = gpio_get_level((gpio_num_t) p), changes = 0, highs = 0;
    for (int i = 0; i < 200000; i++) {
      int l = gpio_get_level((gpio_num_t) p);
      highs += l;
      if (l != last) {
        changes++;
        last = l;
      }
    }
    ESP_LOGI("camtest", "GPIO%d: %d changes, high %d/200000", p, changes, highs);
  }
}
