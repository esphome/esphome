from typing import Any

from esphome import pins
import esphome.codegen as cg
from esphome.components import display
from esphome.components.display import CONF_SHOW_TEST_CARD
from esphome.components.esp32 import (
    VARIANT_ESP32S3,
    add_idf_sdkconfig_option,
    only_on_variant,
)
from esphome.components.mipi import CONF_PCLK_FREQUENCY, CONF_PCLK_PIN
from esphome.components.tps65185 import CONF_TPS65185_ID, TPS65185
import esphome.config_validation as cv
from esphome.const import (
    CONF_AUTO_CLEAR_ENABLED,
    CONF_DATA_PINS,
    CONF_FULL_UPDATE_EVERY,
    CONF_HEIGHT,
    CONF_ID,
    CONF_LAMBDA,
    CONF_MIRROR_X,
    CONF_MIRROR_Y,
    CONF_MODEL,
    CONF_OE_PIN,
    CONF_PAGES,
    CONF_ROTATION,
    CONF_TRANSFORM,
    CONF_WIDTH,
)
from esphome.types import ConfigType

from .waveforms import ED047TC1_WHITE_TO_GL16

DEPENDENCIES = ["esp32", "psram", "tps65185"]

CONF_CKV_PIN = "ckv_pin"
CONF_CKV_HIGH_CLOCKS = "ckv_high_clocks"
CONF_CLEAR_FRAMES = "clear_frames"
CONF_LE_PIN = "le_pin"
CONF_MODE_PIN = "mode_pin"
CONF_SPH_PIN = "sph_pin"
CONF_STV_PIN = "stv_pin"

# Bytes in one waveform phase: 16 target levels by 16 source levels, 2 bits each
PHASE_BYTES = 64

epaper_parallel_ns = cg.esphome_ns.namespace("epaper_parallel")
EPaperParallel = epaper_parallel_ns.class_("EPaperParallel", display.Display)
TRANSFORM_MIRROR_X = epaper_parallel_ns.TRANSFORM_MIRROR_X
TRANSFORM_MIRROR_Y = epaper_parallel_ns.TRANSFORM_MIRROR_Y

# Pins that the LCD peripheral drives through the GPIO matrix
INTERNAL_PINS = (CONF_PCLK_PIN, CONF_LE_PIN, CONF_SPH_PIN, CONF_CKV_PIN, CONF_STV_PIN)

MODELS = {
    "lilygo-t5-s3-pro": {
        CONF_WIDTH: 960,
        CONF_HEIGHT: 540,
        CONF_DATA_PINS: [5, 6, 7, 15, 16, 17, 18, 8],
        CONF_PCLK_PIN: 4,
        CONF_LE_PIN: 42,
        CONF_SPH_PIN: 41,
        CONF_CKV_PIN: 48,
        CONF_STV_PIN: 45,
    },
}


# The LCD's line counters are 10 bits: the padded frame plus two vertical sync lines must fit
MAX_HEIGHT = 1004


def _multiple_of_4(value: int) -> int:
    if value % 4:
        raise cv.Invalid("must be a multiple of 4")
    return value


def _check_sizes(config: ConfigType) -> ConfigType:
    # Each bus word carries 4 pixels, and the bounce buffer callback handles 4 words at a time
    if config[CONF_WIDTH] % 16:
        raise cv.Invalid("width must be a multiple of 16", [CONF_WIDTH])
    # CKV must rise at least 4 clocks into the line, after STV has changed at its start
    if (limit := config[CONF_WIDTH] // 4 - 4) < config[CONF_CKV_HIGH_CLOCKS]:
        raise cv.Invalid(
            f"ckv_high_clocks must be at most {limit} for a width of {config[CONF_WIDTH]}",
            [CONF_CKV_HIGH_CLOCKS],
        )
    return config


def _add_metadata(config: ConfigType) -> ConfigType:
    # Rotation goes through the canvas transform, so LVGL needs no rotated copy of each block
    display.add_metadata(
        config[CONF_ID],
        config[CONF_WIDTH],
        config[CONF_HEIGHT],
        has_hardware_rotation=True,
        byte_order=cv.UNDEFINED,
        has_writer=config.get(CONF_AUTO_CLEAR_ENABLED) is True
        or config.get(CONF_PAGES) is not None
        or config.get(CONF_LAMBDA) is not None
        or config.get(CONF_SHOW_TEST_CARD) is True,
        rotation=config.get(CONF_ROTATION, 0),
    )
    return config


def _model_schema(defaults: dict[str, Any]) -> cv.Schema:
    """The display schema with a model's size and pins as defaults, so they are checked like configured ones."""
    return display.FULL_DISPLAY_SCHEMA.extend(
        cv.polling_component_schema("60s")
    ).extend(
        {
            cv.GenerateID(): cv.declare_id(EPaperParallel),
            cv.GenerateID(CONF_TPS65185_ID): cv.use_id(TPS65185),
            cv.Optional(CONF_WIDTH, default=defaults[CONF_WIDTH]): cv.int_range(
                min=16, max=2048
            ),
            cv.Optional(CONF_HEIGHT, default=defaults[CONF_HEIGHT]): cv.int_range(
                min=8, max=MAX_HEIGHT
            ),
            cv.Optional(CONF_DATA_PINS, default=defaults[CONF_DATA_PINS]): cv.All(
                [pins.internal_gpio_output_pin_number], cv.Length(min=8, max=8)
            ),
            **{
                cv.Optional(
                    key, default=defaults[key]
                ): pins.internal_gpio_output_pin_number
                for key in INTERNAL_PINS
            },
            cv.Optional(CONF_OE_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_MODE_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_PCLK_FREQUENCY, default="20MHz"): cv.All(
                cv.frequency, cv.Range(min=1e6, max=40e6)
            ),
            # The gate clock bits are written 4 bus words at a time
            cv.Optional(CONF_CKV_HIGH_CLOCKS, default=60): cv.All(
                cv.int_range(min=4, max=508), _multiple_of_4
            ),
            cv.Optional(CONF_CLEAR_FRAMES, default=8): cv.int_range(min=1, max=50),
            cv.Optional(CONF_TRANSFORM): cv.Schema(
                {
                    cv.Optional(CONF_MIRROR_X, default=False): cv.boolean,
                    cv.Optional(CONF_MIRROR_Y, default=False): cv.boolean,
                }
            ),
            cv.Optional(CONF_FULL_UPDATE_EVERY, default=10): cv.int_range(
                min=1, max=1000
            ),
        }
    )


CONFIG_SCHEMA = cv.All(
    cv.typed_schema(
        {name: _model_schema(defaults) for name, defaults in MODELS.items()},
        key=CONF_MODEL,
        lower=True,
    ),
    only_on_variant(supported=[VARIANT_ESP32S3]),
    _check_sizes,
    _add_metadata,
)


async def to_code(config: ConfigType) -> None:
    # The LCD copies each frame out of PSRAM; with the default 32 KB cache it falls behind
    add_idf_sdkconfig_option("CONFIG_ESP32S3_DATA_CACHE_64KB", True)
    add_idf_sdkconfig_option("CONFIG_ESP32S3_DATA_CACHE_LINE_64B", True)
    pmic = await cg.get_variable(config[CONF_TPS65185_ID])
    var = cg.new_Pvariable(
        config[CONF_ID], config[CONF_WIDTH], config[CONF_HEIGHT], pmic
    )
    await display.register_display(var, config)
    await display.add_writer(var, config)
    cg.add(var.set_data_pins(config[CONF_DATA_PINS]))
    cg.add(var.set_control_pins(*(config[key] for key in INTERNAL_PINS)))
    await cg.add_pin(var.set_oe_pin, config.get(CONF_OE_PIN))
    await cg.add_pin(var.set_mode_pin, config.get(CONF_MODE_PIN))
    cg.add(var.set_pixel_clock(int(config[CONF_PCLK_FREQUENCY])))
    cg.add(var.set_ckv_high_clocks(config[CONF_CKV_HIGH_CLOCKS]))
    cg.add(var.set_clear_frames(config[CONF_CLEAR_FRAMES]))
    if transform := config.get(CONF_TRANSFORM):
        bits = [
            flag
            for key, flag in (
                (CONF_MIRROR_X, TRANSFORM_MIRROR_X),
                (CONF_MIRROR_Y, TRANSFORM_MIRROR_Y),
            )
            if transform[key]
        ]
        if bits:
            cg.add(
                var.set_transform(cg.RawExpression(" | ".join(str(b) for b in bits)))
            )
    cg.add(var.set_full_update_every(config[CONF_FULL_UPDATE_EVERY]))
    waveform = cg.shared_progmem_array(
        "epaper_parallel_waveform", cg.uint8, list(ED047TC1_WHITE_TO_GL16)
    )
    cg.add(var.set_waveform(waveform, len(ED047TC1_WHITE_TO_GL16) // PHASE_BYTES))
