"""ESP32 Wi-Fi driver helpers shared by the components that use the radio (wifi, espnow)."""

import esphome.config_validation as cv

CODEOWNERS = ["@esphome/core"]
DOMAIN = "esp32_wifi"

CONFIG_SCHEMA = cv.All(cv.Schema({}), cv.only_on_esp32)
