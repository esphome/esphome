import importlib
import pkgutil
from typing import Any

from esphome import pins
import esphome.codegen as cg
from esphome.components import display, spi
from esphome.components.const import (
    BYTE_ORDER_BIG,
    BYTE_ORDER_LITTLE,
    CONF_BYTE_ORDER,
    CONF_DRAW_ROUNDING,
)
from esphome.components.display import CONF_SHOW_TEST_CARD
from esphome.components.esp32 import (
    VARIANT_ESP32P4,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
    only_on_variant,
)
from esphome.components.mipi import (
    COLOR_ORDERS,
    CONF_DE_PIN,
    CONF_HSYNC_BACK_PORCH,
    CONF_HSYNC_FRONT_PORCH,
    CONF_HSYNC_PULSE_WIDTH,
    CONF_PCLK_FREQUENCY,
    CONF_PCLK_INVERTED,
    CONF_PCLK_PIN,
    CONF_PIXEL_MODE,
    CONF_USE_AXIS_FLIPS,
    CONF_VSYNC_BACK_PORCH,
    CONF_VSYNC_FRONT_PORCH,
    CONF_VSYNC_PULSE_WIDTH,
    MODE_RGB,
    PIXEL_MODE_16BIT,
    PIXEL_MODES,
    DriverChip,
    dimension_schema,
    map_sequence,
    model_schema_extractor,
    power_of_two,
    requires_buffer,
)
from esphome.components.spi import (
    CONF_SPI_MODE,
    SPI_DATA_RATE_SCHEMA,
    SPI_MODE_OPTIONS,
    SPIComponent,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_AUTO_CLEAR_ENABLED,
    CONF_BLUE,
    CONF_COLOR_ORDER,
    CONF_CS_PIN,
    CONF_DATA_PINS,
    CONF_DATA_RATE,
    CONF_DC_PIN,
    CONF_DIMENSIONS,
    CONF_DITHER,
    CONF_ENABLE_PIN,
    CONF_GREEN,
    CONF_HSYNC_PIN,
    CONF_ID,
    CONF_IGNORE_STRAPPING_WARNING,
    CONF_INIT_SEQUENCE,
    CONF_INVERT_COLORS,
    CONF_MODEL,
    CONF_NUMBER,
    CONF_RED,
    CONF_RESET_PIN,
    CONF_ROTATION,
    CONF_SPI_ID,
    CONF_SWAP_XY,
    CONF_TRANSFORM,
    CONF_VSYNC_PIN,
    CONF_WIDTH,
)
from esphome.core import CORE
from esphome.final_validate import full_config
from esphome.types import ConfigType

from . import models, register_enable_pin
from .models import RgbDriverChip

CONF_PALETTE = "palette"


def AUTO_LOAD() -> list[str]:
    return ["rp2_pio"] if CORE.is_rp2 else []


mipi_rgb_ns = cg.esphome_ns.namespace("mipi_rgb")
mipi_rgb = mipi_rgb_ns.class_("MipiRgb", display.Display, cg.Component)
mipi_rgb_spi = mipi_rgb_ns.class_(
    "MipiRgbSpi", mipi_rgb, display.Display, cg.Component, spi.SPIDevice
)
ColorOrder = display.display_ns.enum("ColorMode")

DATA_PIN_SCHEMA = pins.internal_gpio_output_pin_schema

RgbDriverChip("CUSTOM")

# Import all models dynamically from the models package

for module_info in pkgutil.iter_modules(models.__path__):
    importlib.import_module(f".models.{module_info.name}", package=__package__)

MODELS = DriverChip.get_models()


def data_pin_validate(value: Any) -> ConfigType:
    """
    It is safe to use strapping pins as RGB output data bits, as they are outputs only,
    and not initialised until after boot.
    """
    if not isinstance(value, dict):
        try:
            return DATA_PIN_SCHEMA(
                {CONF_NUMBER: value, CONF_IGNORE_STRAPPING_WARNING: True}
            )
        except cv.Invalid:
            pass
    return DATA_PIN_SCHEMA(value)


def data_pin_set(length: int) -> cv.All:
    return cv.All(
        [data_pin_validate],
        cv.Length(min=length, max=length, msg=f"Exactly {length} data pins required"),
    )


def model_schema(config: ConfigType) -> cv.Schema:
    model = MODELS[config[CONF_MODEL].upper()]
    transform = model.transform_schema()
    # RPI model does not use an init sequence, indicates with empty list
    if model.initsequence is None:
        # Custom model requires an init sequence
        iseqconf = cv.Required(CONF_INIT_SEQUENCE)
        uses_spi = True
    else:
        iseqconf = cv.Optional(CONF_INIT_SEQUENCE)
        uses_spi = CONF_INIT_SEQUENCE in config or len(model.initsequence) != 0
    # Dimensions are optional if the model has a default width and the x-y transform is not overridden
    transform_config = config.get(CONF_TRANSFORM, {})
    is_swapped = (
        isinstance(transform_config, dict)
        and transform_config.get(CONF_SWAP_XY, False) is True
    )
    cv_dimensions = (
        cv.Optional if model.get_default(CONF_WIDTH) and not is_swapped else cv.Required
    )

    pixel_modes = (*PIXEL_MODES, *(mode.removesuffix("bit") for mode in PIXEL_MODES))
    schema = display.FULL_DISPLAY_SCHEMA.extend(
        {
            model.option(CONF_RESET_PIN, cv.UNDEFINED): pins.gpio_output_pin_schema,
            cv.GenerateID(): cv.declare_id(mipi_rgb_spi if uses_spi else mipi_rgb),
            cv_dimensions(CONF_DIMENSIONS): dimension_schema(
                model.get_default(CONF_DRAW_ROUNDING, 1)
            ),
            **display.enable_pin_schema(model, config),
            model.option(CONF_COLOR_ORDER, MODE_RGB): cv.enum(COLOR_ORDERS, upper=True),
            model.option(CONF_DRAW_ROUNDING, 2): power_of_two,
            model.option(CONF_PIXEL_MODE, PIXEL_MODE_16BIT): cv.one_of(
                *pixel_modes, lower=True
            ),
            cv.Optional(CONF_TRANSFORM): transform,
            cv.Optional(CONF_PALETTE): cv.All(
                cv.only_on_rp2, cv.one_of("FIXED", "LVGL", upper=True)
            ),
            cv.Optional(CONF_DITHER): cv.All(
                cv.only_on_rp2, cv.one_of("NONE", "BAYER", upper=True)
            ),
            cv.Required(CONF_MODEL): cv.one_of(model.name, upper=True),
            model.option(CONF_INVERT_COLORS, False): cv.boolean,
            model.option(CONF_USE_AXIS_FLIPS, True): cv.boolean,
            model.option(CONF_PCLK_FREQUENCY, "40MHz"): cv.All(
                cv.frequency, cv.Range(min=4e6, max=100e6)
            ),
            model.option(CONF_PCLK_INVERTED, True): cv.boolean,
            iseqconf: cv.ensure_list(map_sequence),
            model.option(CONF_BYTE_ORDER, BYTE_ORDER_BIG): cv.one_of(
                BYTE_ORDER_LITTLE, BYTE_ORDER_BIG, lower=True
            ),
            model.option(CONF_HSYNC_PULSE_WIDTH): cv.int_,
            model.option(CONF_HSYNC_BACK_PORCH): cv.int_,
            model.option(CONF_HSYNC_FRONT_PORCH): cv.int_,
            model.option(CONF_VSYNC_PULSE_WIDTH): cv.int_,
            model.option(CONF_VSYNC_BACK_PORCH): cv.int_,
            model.option(CONF_VSYNC_FRONT_PORCH): cv.int_,
            model.option(CONF_DATA_PINS): cv.Any(
                data_pin_set(16),
                cv.Schema(
                    {
                        cv.Required(CONF_RED): data_pin_set(5),
                        cv.Required(CONF_GREEN): data_pin_set(6),
                        cv.Required(CONF_BLUE): data_pin_set(5),
                    }
                ),
            ),
            model.option(
                CONF_DE_PIN, cv.UNDEFINED
            ): pins.internal_gpio_output_pin_schema,
            model.option(CONF_PCLK_PIN): pins.internal_gpio_output_pin_schema,
            model.option(
                CONF_HSYNC_PIN, cv.UNDEFINED
            ): pins.internal_gpio_output_pin_schema,
            model.option(
                CONF_VSYNC_PIN, cv.UNDEFINED
            ): pins.internal_gpio_output_pin_schema,
            model.option(CONF_RESET_PIN, cv.UNDEFINED): pins.gpio_output_pin_schema,
        }
    )
    if uses_spi:
        schema = schema.extend(
            {
                cv.GenerateID(CONF_SPI_ID): cv.use_id(SPIComponent),
                model.option(CONF_DC_PIN, cv.UNDEFINED): pins.gpio_output_pin_schema,
                model.option(CONF_DATA_RATE, "1MHz"): SPI_DATA_RATE_SCHEMA,
                model.option(CONF_SPI_MODE, "MODE0"): cv.enum(
                    SPI_MODE_OPTIONS, upper=True
                ),
                model.option(CONF_CS_PIN, cv.UNDEFINED): pins.gpio_output_pin_schema,
            }
        )
    return schema


@model_schema_extractor(MODELS, model_schema)
def _config_schema(config: ConfigType) -> ConfigType:
    config = cv.Schema(
        {
            cv.Required(CONF_MODEL): cv.one_of(*MODELS, upper=True),
        },
        extra=cv.ALLOW_EXTRA,
    )(config)
    model = MODELS[config[CONF_MODEL]]
    if CORE.is_rp2:
        from .rp2 import validate_model

        validate_model(model, config)
    else:
        cv.All(
            cv.only_on_esp32,
            only_on_variant(
                supported=[VARIANT_ESP32S3, VARIANT_ESP32P4, VARIANT_ESP32S31]
            ),
        )(config)
    # Check before the schema, which would fail on default pins of a missing expander
    model.check_requirements()
    config = model_schema(config)(config)
    width, height, _offset_width, _offset_height, _pad_width, _pad_height = (
        model.get_dimensions(config)
    )
    display.add_metadata(
        config[CONF_ID],
        width,
        height,
        has_hardware_rotation=True,
        byte_order=config[CONF_BYTE_ORDER],
        has_writer=requires_buffer(config)
        or config.get(CONF_AUTO_CLEAR_ENABLED) is True,
        rotation=config.get(CONF_ROTATION, 0),
        draw_rounding=config.get(CONF_DRAW_ROUNDING, 0),
    )
    return config


CONFIG_SCHEMA = _config_schema


def _lvgl_config(full: ConfigType, config: ConfigType) -> ConfigType | None:
    return next(
        (ui for ui in full.get("lvgl", []) if config[CONF_ID] in ui["displays"]), None
    )


def _final_validate(config: ConfigType) -> None:
    global_config = full_config.get()

    from esphome.components.lvgl import DOMAIN as LVGL_DOMAIN

    if CORE.is_rp2:
        from .rp2 import validate_scanout

        validate_scanout(MODELS[config[CONF_MODEL]], config, global_config)
        if (
            config.get(CONF_PALETTE) == "LVGL"
            and _lvgl_config(global_config, config) is None
        ):
            raise cv.Invalid(
                "palette: LVGL requires an LVGL configuration for this display"
            )
    if not requires_buffer(config) and LVGL_DOMAIN not in global_config:
        # If no drawing methods are configured, and LVGL is not enabled, show a test card
        config[CONF_SHOW_TEST_CARD] = True
    if CONF_SPI_ID in config:
        spi.final_validate_device_schema(
            "mipi_rgb", require_miso=False, require_mosi=True
        )(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    model = MODELS[config[CONF_MODEL].upper()]
    width, height, _offset_width, _offset_height, _pad_width, _pad_height = (
        model.get_dimensions(config)
    )
    var = cg.new_Pvariable(config[CONF_ID], width, height)
    if CORE.is_rp2:
        from esphome.components import rp2

        from .pio import PIO_SOURCE

        rp2.add_pio_file(__name__, "rgb_scanout", PIO_SOURCE)
        # Generated PIO symbols are available in main.cpp only.
        programs = [
            cg.RawExpression(f"{{&{name}_program, {name}_program_get_default_config}}")
            for name in ("rgb_sync", "rgb_colour", "rgb_index")
        ]
        cg.add(var.set_pio_programs(*programs))
        if config.get(CONF_DITHER) == "BAYER":
            cg.add_define("USE_MIPI_RGB_BAYER")
        if config.get(CONF_PALETTE) == "LVGL":
            from .palette import build_palette

            cg.add_define("USE_MIPI_RGB_LVGL_PALETTE")
            colours = build_palette(_lvgl_config(CORE.config, config))
            palette = cg.shared_progmem_array("mipi_rgb_palette", cg.uint16, colours)
            cg.add(var.set_palette(palette))
    cg.add(var.set_model(model.name))
    for pin in config.get(CONF_ENABLE_PIN, ()):
        cg.add(register_enable_pin(var, await cg.gpio_pin_expression(pin)))

    if CONF_SPI_ID in config:
        await spi.register_spi_device(var, config, write_only=True)
        sequence = model.get_sequence(config, add_reset=True)
        table = cg.shared_progmem_array("mipi_rgb_init_sequence", cg.uint8, sequence)
        cg.add(var.set_init_sequence(table, len(sequence)))

    cg.add(var.set_color_mode(COLOR_ORDERS[config[CONF_COLOR_ORDER]]))
    cg.add(var.set_big_endian(config[CONF_BYTE_ORDER] == BYTE_ORDER_BIG))
    cg.add(var.set_invert_colors(config[CONF_INVERT_COLORS]))
    cg.add(var.set_hsync_pulse_width(config[CONF_HSYNC_PULSE_WIDTH]))
    cg.add(var.set_hsync_back_porch(config[CONF_HSYNC_BACK_PORCH]))
    cg.add(var.set_hsync_front_porch(config[CONF_HSYNC_FRONT_PORCH]))
    cg.add(var.set_vsync_pulse_width(config[CONF_VSYNC_PULSE_WIDTH]))
    cg.add(var.set_vsync_back_porch(config[CONF_VSYNC_BACK_PORCH]))
    cg.add(var.set_vsync_front_porch(config[CONF_VSYNC_FRONT_PORCH]))
    cg.add(var.set_pclk_inverted(config[CONF_PCLK_INVERTED]))
    cg.add(var.set_pclk_frequency(config[CONF_PCLK_FREQUENCY]))
    dpins = []
    if CONF_RED in config[CONF_DATA_PINS]:
        red_pins = config[CONF_DATA_PINS][CONF_RED]
        green_pins = config[CONF_DATA_PINS][CONF_GREEN]
        blue_pins = config[CONF_DATA_PINS][CONF_BLUE]
        dpins.extend(blue_pins)
        dpins.extend(green_pins)
        dpins.extend(red_pins)
        # swap bytes to match big-endian format
        dpins = dpins[8:16] + dpins[0:8]
    else:
        dpins = config[CONF_DATA_PINS]
    for index, pin in enumerate(dpins):
        data_pin = await cg.gpio_pin_expression(pin)
        cg.add(var.add_data_pin(data_pin, index))

    await cg.add_pin(var.set_dc_pin, config.get(CONF_DC_PIN))
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))

    if model.rotation_as_transform(config):
        config[CONF_ROTATION] = 0

    await cg.add_pin(var.set_de_pin, config.get(CONF_DE_PIN))
    await cg.add_pin(var.set_pclk_pin, config[CONF_PCLK_PIN])
    await cg.add_pin(var.set_hsync_pin, config.get(CONF_HSYNC_PIN))
    await cg.add_pin(var.set_vsync_pin, config.get(CONF_VSYNC_PIN))

    await display.register_display(var, config)
    await display.add_writer(var, config)
