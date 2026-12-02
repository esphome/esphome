"""The Seeed reTerminal Sticky's panel: an SSD1677 on version 1, an SSD2677 on version 2.

The driver tells them apart at setup by the busy line, which each drives at an opposite level once out of reset, so
one build serves both versions.
"""

from typing import Any

from esphome import pins
import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import CONF_TEMPERATURE_SENSOR
from esphome.components.mipi import flatten_sequence
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUSY_PIN,
    CONF_DATA_RATE,
    CONF_ID,
    CONF_INIT_SEQUENCE,
    CONF_INVERTED,
)
from esphome.core import CORE
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

from . import MONOCHROME, EpaperModel
from .ssd1677 import CONF_BORDER_WAVEFORM, SSD1677
from .ssd2677 import SSD2677

# The hardware both versions have in common
SEEED_STICKY: dict[str, Any] = {
    "width": 800,
    "height": 480,
    "mirror_x": True,
    "enable_pin": 47,
    "cs_pin": 15,
    "dc_pin": 16,
    "reset_pin": 17,
    "busy_pin": 18,
    "requires": {"psram"},
    # The SSD2677 needs the longer reset
    "reset_duration": "20ms",
    # Each byte of the SSD2677's stream, and each SSD1677 gray4 plane byte, is built from whole buffer bytes
    "width_multiple": 8,
}


STICKY_SOURCES = (
    "epaper_spi_mono.cpp",
    "epaper_spi_ssd1677.cpp",
    "epaper_spi_ultrachip.cpp",
    "epaper_spi_ssd2677.cpp",
    "epaper_spi_sticky.cpp",
)


class SeeedSticky(EpaperModel):
    def __init__(
        self,
        name: str,
        class_name: str,
        variant: str,
        border_waveform: int,
        source_files: tuple[str, ...] = STICKY_SOURCES,
        **defaults: Any,
    ) -> None:
        # The define that has epaper_spi_sticky.cpp build this variant
        self.variant_define = f"USE_EPAPER_SPI_STICKY_{variant}"
        defaults[CONF_DATA_RATE] = "10MHz"
        defaults[CONF_BORDER_WAVEFORM] = border_waveform
        super().__init__(
            name,
            class_name=class_name,
            source_files=source_files,
            **SEEED_STICKY,
            **defaults,
        )

    def get_config_options(self) -> dict:
        return {
            **super().get_config_options(),
            self.option(CONF_BORDER_WAVEFORM): cv.hex_uint8_t,
            # Used on version 2 only, to choose the refresh waveform
            cv.Optional(CONF_TEMPERATURE_SENSOR): cv.use_id(sensor.Sensor),
        }

    def validate_config(self, config: ConfigType) -> ConfigType:
        config = super().validate_config(config)
        # The driver sets the busy pin's inversion, which only the ESP32's pin class allows
        if not CORE.is_esp32:
            raise cv.Invalid(f"{self.name} is only on the ESP32")
        # The two versions need different sequences, so one given here can't be applied to both
        if CONF_INIT_SEQUENCE in config:
            raise cv.Invalid(
                f"{self.name} finds its panel version at setup, so it takes no {CONF_INIT_SEQUENCE}",
                path=[CONF_INIT_SEQUENCE],
            )
        busy_pin = config[CONF_BUSY_PIN]
        # The driver inverts the pin for version 2, which only the chip's own pins allow
        if any(
            key in pins.PIN_SCHEMA_REGISTRY and key != CORE.target_platform
            for key in busy_pin
        ):
            raise cv.Invalid(
                f"{self.name} needs the busy pin on the ESP32 itself",
                path=[CONF_BUSY_PIN],
            )
        # Read active high to tell the versions apart; the driver inverts it for version 2
        busy_pin[CONF_INVERTED] = False
        return config

    # The version 1 sequence goes to the constructor as the display's own, the version 2 sequence after it
    def get_init_sequence(self, config: dict) -> tuple:
        return SSD1677.get_init_sequence(self, config)

    def get_constructor_args(self, config: dict) -> tuple:
        sequence = flatten_sequence(SSD2677.get_init_sequence(self, config))
        array = cg.static_const_array(
            cg.unique_global_id(f"{config[CONF_ID].id}_v2_init_sequence", cg.uint8),
            sequence,
        )
        return array, len(sequence)

    async def to_code(self, var: MockObj, config: dict) -> dict:
        cg.add_define(self.variant_define)
        if (temperature_sensor := config.get(CONF_TEMPERATURE_SENSOR)) is not None:
            cg.add(
                var.set_temperature_sensor(await cg.get_variable(temperature_sensor))
            )
        return config


# Monochrome
SeeedSticky(
    "seeed-reterminal-sticky",
    class_name="EPaperStickyMono",
    variant="MONO",
    border_waveform=0x01,
    partial_update=True,
)

# 4 level grayscale; partial updates only in black and white, on request
SeeedSticky(
    "seeed-reterminal-sticky-gray4",
    class_name="EPaperStickyGray4",
    variant="GRAY4",
    border_waveform=0x00,
    source_files=(*STICKY_SOURCES, "epaper_spi_ssd1677_gray4.cpp"),
    partial_update=MONOCHROME,
)
