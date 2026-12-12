"""ESP32 Wi-Fi driver helpers shared by the components that use the radio (wifi, espnow); not configured directly."""

from esphome.components.esp32 import include_builtin_idf_component
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
DOMAIN = "esp32_wifi"


async def to_code(config: ConfigType) -> None:
    include_builtin_idf_component("esp_wifi")
