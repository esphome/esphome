import esphome.codegen as cg
from esphome.config_helpers import filter_source_files_from_defines

CODEOWNERS = ["@clydebarrow"]
DOMAIN = "mipi_rgb"

register_enable_pin = cg.slot_list(
    "MIPI_RGB_ENABLE_PIN_COUNT", "register_enable_pin", DOMAIN
)

FILTER_SOURCE_FILES = filter_source_files_from_defines({"mipi_rgb_spi.cpp": "USE_SPI"})
