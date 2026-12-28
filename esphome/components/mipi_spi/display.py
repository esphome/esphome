import importlib
import logging
import pkgutil

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import display, spi
from esphome.components.const import (
    CONF_BYTE_ORDER,
    CONF_COLOR_DEPTH,
    CONF_DRAW_ROUNDING,
)
from esphome.components.display import CONF_SHOW_TEST_CARD
from esphome.components.mipi import (
    CONF_PIXEL_MODE,
    CONF_USE_AXIS_FLIPS,
    MADCTL,
    MODE_BGR,
    MODE_RGB,
    PAGESEL,
    PAGESEL1,
    PIXFMT,
    DriverChip,
    dimension_schema,
    get_color_depth,
    map_sequence,
    model_schema_extractor,
    power_of_two,
    requires_buffer,
)
from esphome.components.psram import DOMAIN as PSRAM_DOMAIN
from esphome.components.spi import CONF_SPI_MODE, TYPE_OCTAL, TYPE_QUAD, TYPE_SINGLE
import esphome.config_validation as cv
from esphome.config_validation import ALLOW_EXTRA
from esphome.const import (
    CONF_AUTO_CLEAR_ENABLED,
    CONF_BRIGHTNESS,
    CONF_BUFFER_SIZE,
    CONF_COLOR_ORDER,
    CONF_CS_PIN,
    CONF_DATA_RATE,
    CONF_DC_PIN,
    CONF_DIMENSIONS,
    CONF_ENABLE_PIN,
    CONF_ID,
    CONF_INIT_SEQUENCE,
    CONF_INVERT_COLORS,
    CONF_MODE,
    CONF_MODEL,
    CONF_RESET_PIN,
    CONF_ROTATION,
    CONF_SWAP_XY,
    CONF_TRANSFORM,
    CONF_WIDTH,
)
from esphome.core import CORE, ID
from esphome.cpp_generator import MockObjClass, TemplateArguments
from esphome.final_validate import full_config
from esphome.types import ConfigType, TemplateArgsType

from . import CONF_BUS_MODE, CONF_SPI_16, DOMAIN, models, register_enable_pin

DEPENDENCIES = ["spi"]

LOGGER = logging.getLogger(DOMAIN)
KEY_POWER_MODE_TARGETS = "power_mode_targets"
mipi_spi_ns = cg.esphome_ns.namespace("mipi_spi")
MipiSpi = mipi_spi_ns.class_("MipiSpi", display.Display, cg.Component, spi.SPIDevice)
MipiSpiBuffer = mipi_spi_ns.class_(
    "MipiSpiBuffer", MipiSpi, display.Display, cg.Component, spi.SPIDevice
)
ColorOrder = display.display_ns.enum("ColorMode")
ColorBitness = display.display_ns.enum("ColorBitness")
Model = mipi_spi_ns.enum("Model")

PixelMode = mipi_spi_ns.enum("PixelMode")
BusType = mipi_spi_ns.enum("BusType")

COLOR_ORDERS = {
    MODE_RGB: ColorOrder.COLOR_ORDER_RGB,
    MODE_BGR: ColorOrder.COLOR_ORDER_BGR,
}

COLOR_DEPTHS = {
    8: PixelMode.PIXEL_MODE_8,
    16: PixelMode.PIXEL_MODE_16,
    18: PixelMode.PIXEL_MODE_18,
}

DATA_PIN_SCHEMA = pins.internal_gpio_output_pin_schema

BusTypes = {
    TYPE_SINGLE: BusType.BUS_TYPE_SINGLE,
    TYPE_QUAD: BusType.BUS_TYPE_QUAD,
    TYPE_OCTAL: BusType.BUS_TYPE_OCTAL,
}

DriverChip("CUSTOM")

# Import all models dynamically from the models package
for module_info in pkgutil.iter_modules(models.__path__):
    importlib.import_module(f".models.{module_info.name}", package=__package__)

MODELS = DriverChip.get_models()


def _power_mode_wake_delay(model: DriverChip) -> int:
    """Milliseconds a panel needs after a power mode command, 0 when unverified."""
    return model.get_default("sleep_wake_delay", 0)


def _power_mode_targets() -> tuple[ID, ...]:
    """Every display an action or condition asks for a power mode, by id."""
    return tuple(CORE.data.get(DOMAIN, {}).get(KEY_POWER_MODE_TARGETS, ()))


def _power_mode_targeted(config: ConfigType) -> bool:
    """Whether anything asks this display for a power mode.

    The action and the condition register into the same list, so either one on its
    own is enough to opt the display in.
    """
    return any(target.id == config[CONF_ID].id for target in _power_mode_targets())


DISPLAY_18BIT = "18bit"
DISPLAY_16BIT = "16bit"

DISPLAY_PIXEL_MODES = {
    DISPLAY_16BIT: (0x55, PixelMode.PIXEL_MODE_16),
    DISPLAY_18BIT: (0x66, PixelMode.PIXEL_MODE_18),
}


def denominator(config: ConfigType) -> int:
    """
    Calculate the best denominator for a buffer size fraction.
    The denominator should be a number between 2 and 16 that divides the display height evenly,
    and the fraction represented by the denominator must be less than or equal to the given fraction.
    :config: The configuration dictionary containing the buffer size fraction and display dimensions
    :return: The denominator to use for the buffer size fraction
    """
    model = MODELS[config[CONF_MODEL]]
    frac = config.get(CONF_BUFFER_SIZE)
    _width, height, _offset_width, _offset_height, _pad_width, _pad_height = (
        model.get_dimensions(config)
    )
    if frac is None or frac > 0.75 or height < 32:
        return 1
    try:
        return next(x for x in range(2, 17) if frac >= 1 / x and height % x == 0)
    except StopIteration:
        # No exact divisor, just use the closest.
        return next(x for x in range(2, 17) if frac >= 1 / x)


def model_schema(config: ConfigType) -> cv.All | cv.Schema:
    model = MODELS[config[CONF_MODEL]]
    bus_mode = config[CONF_BUS_MODE]
    transform = model.transform_schema()
    # CUSTOM model will need to provide a custom init sequence
    iseqconf = (
        cv.Required(CONF_INIT_SEQUENCE)
        if model.initsequence is None
        else cv.Optional(CONF_INIT_SEQUENCE)
    )
    # Dimensions are optional if the model has a default width and the x-y transform is not overridden
    transform_config = config.get(CONF_TRANSFORM, {})
    is_swapped = (
        isinstance(transform_config, dict)
        and transform_config.get(CONF_SWAP_XY, False) is True
    )
    cv_dimensions = (
        cv.Optional if model.get_default(CONF_WIDTH) and not is_swapped else cv.Required
    )
    pixel_modes = DISPLAY_PIXEL_MODES if bus_mode == TYPE_SINGLE else (DISPLAY_16BIT,)
    color_depth = (
        ("16", "8", "16bit", "8bit") if bus_mode == TYPE_SINGLE else ("16", "16bit")
    )
    other_options = [
        CONF_INVERT_COLORS,
        CONF_USE_AXIS_FLIPS,
    ]
    if bus_mode == TYPE_SINGLE:
        other_options.append(CONF_SPI_16)
    # Calculate default SPI mode. Mode3 for octal bus or single bus with no cs pin, mode0 otherwise.
    spi_mode = (
        cv.UNDEFINED if CONF_SPI_MODE in config else model.get_default(CONF_SPI_MODE)
    )
    if not spi_mode:
        if bus_mode == TYPE_OCTAL or (
            bus_mode == TYPE_SINGLE
            and config.get(CONF_CS_PIN, model.get_default(CONF_CS_PIN)) is False
        ):
            spi_mode = "MODE3"
            if bus_mode == TYPE_SINGLE:
                LOGGER.warning(
                    "No SPI mode specified, defaulting to MODE3 due to lack of CS pin. If you experience issues, try setting SPI mode explicitly to MODE0 or MODE3."
                )
        else:
            spi_mode = "MODE0"

    schema = (
        display.FULL_DISPLAY_SCHEMA.extend(
            spi.spi_device_schema(
                cs_pin_required=False,
                default_mode=spi_mode,
                default_data_rate=model.get_default(CONF_DATA_RATE, 10_000_000),
                mode=bus_mode,
            )
        )
        .extend(
            {
                model.option(pin, cv.UNDEFINED): pins.gpio_output_pin_schema
                for pin in (CONF_RESET_PIN, CONF_CS_PIN, CONF_DC_PIN)
            }
        )
        .extend(
            {
                cv.GenerateID(): cv.declare_id(MipiSpi),
                cv_dimensions(CONF_DIMENSIONS): dimension_schema(1),
                **display.enable_pin_schema(model, config),
                model.option(CONF_COLOR_ORDER, MODE_BGR): cv.enum(
                    COLOR_ORDERS, upper=True
                ),
                model.option(CONF_BYTE_ORDER, "big_endian"): cv.one_of(
                    "big_endian", "little_endian", lower=True
                ),
                model.option(CONF_COLOR_DEPTH, 16): cv.one_of(*color_depth, lower=True),
                model.option(CONF_DRAW_ROUNDING, 1): power_of_two,
                model.option(CONF_PIXEL_MODE, DISPLAY_16BIT): cv.one_of(
                    *pixel_modes, lower=True
                ),
                cv.Optional(CONF_TRANSFORM): transform,
                cv.Optional(CONF_BUS_MODE, default=bus_mode): cv.one_of(
                    bus_mode, lower=True
                ),
                cv.Required(CONF_MODEL): cv.one_of(model.name, upper=True),
                iseqconf: cv.ensure_list(map_sequence),
                cv.Optional(CONF_BUFFER_SIZE): cv.All(
                    cv.percentage, cv.Range(0.12, 1.0)
                ),
            }
        )
        .extend({model.option(x): cv.boolean for x in other_options})
    )
    if model.get_default(CONF_BRIGHTNESS, None) is not None or model.name == "CUSTOM":
        schema = schema.extend(
            {model.option(CONF_BRIGHTNESS, cv.UNDEFINED): cv.uint8_t}
        )
    if bus_mode != TYPE_SINGLE:
        return cv.All(schema, cv.only_on_esp32)
    return schema


@model_schema_extractor(MODELS, model_schema, extra={CONF_BUS_MODE: TYPE_SINGLE})
def customise_schema(config: ConfigType) -> ConfigType:
    """
    Create a customised config schema for a specific model and validate the configuration.
    :param config: The configuration dictionary to validate
    :return: The validated configuration dictionary
    :raises cv.Invalid: If the configuration is invalid
    """
    # First get the model and bus mode
    config = cv.Schema(
        {
            cv.Required(CONF_MODEL): cv.one_of(*MODELS, upper=True),
        },
        extra=ALLOW_EXTRA,
    )(config)
    model = MODELS[config[CONF_MODEL]]
    model.check_requirements()
    bus_modes = (TYPE_SINGLE, TYPE_QUAD, TYPE_OCTAL)
    config = cv.Schema(
        {
            model.option(CONF_BUS_MODE, TYPE_SINGLE): cv.one_of(*bus_modes, lower=True),
            cv.Required(CONF_MODEL): cv.one_of(*MODELS, upper=True),
        },
        extra=ALLOW_EXTRA,
    )(config)
    bus_mode = config[CONF_BUS_MODE]
    config = model_schema(config)(config)
    # Check for invalid combinations of MADCTL config
    if init_sequence := config.get(CONF_INIT_SEQUENCE):
        commands = [x[0] for x in init_sequence]
        # If there is page swapping, we can't rely on recognising common commands
        if PAGESEL not in commands and PAGESEL1 not in commands:
            if MADCTL in commands and CONF_TRANSFORM in config:
                raise cv.Invalid(
                    f"transform is not supported when MADCTL ({MADCTL:#X}) is in the init sequence"
                )
            if PIXFMT in commands:
                raise cv.Invalid(
                    f"PIXFMT ({PIXFMT:#X}) should not be in the init sequence, it will be set automatically"
                )

    if bus_mode == TYPE_QUAD and CONF_DC_PIN in config:
        raise cv.Invalid("DC pin is not supported in quad mode")
    if bus_mode != TYPE_QUAD and CONF_DC_PIN not in config:
        raise cv.Invalid(f"DC pin is required in {bus_mode} mode")
    denominator(config)
    model = MODELS[config[CONF_MODEL]]
    has_hardware_transform = model.has_hardware_transform(config)
    width, height, _offset_width, _offset_height, _pad_width, _pad_height = (
        model.get_dimensions(config, not has_hardware_transform)
    )
    display.add_metadata(
        config[CONF_ID],
        width,
        height,
        has_hardware_transform,
        byte_order=config[CONF_BYTE_ORDER],
        has_writer=requires_buffer(config)
        or config.get(CONF_AUTO_CLEAR_ENABLED) is True,
        rotation=config.get(CONF_ROTATION, 0),
        draw_rounding=config.get(CONF_DRAW_ROUNDING, 0),
    )
    return config


CONFIG_SCHEMA = customise_schema


def _final_validate(config: ConfigType) -> None:
    model = MODELS[config[CONF_MODEL]]
    if not _power_mode_wake_delay(model) and _power_mode_targeted(config):
        raise cv.Invalid(
            f"Panel power modes are not supported by {config[CONF_MODEL]}",
            path=[CONF_MODEL],
        )
    global_config = full_config.get()

    from esphome.components.lvgl import DOMAIN as LVGL_DOMAIN

    if config[CONF_BUS_MODE] == TYPE_SINGLE:
        spi.final_validate_device_schema(DOMAIN, require_miso=False, require_mosi=True)(
            config
        )
    if not requires_buffer(config) and LVGL_DOMAIN not in global_config:
        # If no drawing methods are configured, and LVGL is not enabled, show a test card
        config[CONF_SHOW_TEST_CARD] = True

    # Always call this to check dimensions during validation
    width, height, _offset_width, _offset_height, _pad_width, _pad_height = (
        model.get_dimensions(config)
    )

    if PSRAM_DOMAIN not in global_config and CONF_BUFFER_SIZE not in config:
        # If PSRAM is not enabled, choose a small buffer size by default
        if not requires_buffer(config):
            return  # No need to pick a size
        color_depth = get_color_depth(config)
        frac = denominator(config)
        buffer_size = color_depth // 8 * width * height // frac
        # Target a buffer size of 20kB, except for large displays, which shouldn't end up here
        fraction = min(20000.0, buffer_size // 4) / buffer_size
        config[CONF_BUFFER_SIZE] = 1.0 / next(
            (x for x in range(2, 8) if fraction >= 1 / x), 8
        )


FINAL_VALIDATE_SCHEMA = _final_validate


def get_instance(config: ConfigType) -> tuple[MockObjClass, list]:
    """
    Get the type of MipiSpi instance to create based on the configuration,
    and the template arguments.
    :param config:
    :return: type, template arguments
    """
    model = MODELS[config[CONF_MODEL]]
    has_hardware_transform = model.has_hardware_transform(config)
    width, height, offset_width, offset_height, pad_width, pad_height = (
        model.get_dimensions(config, not has_hardware_transform)
    )

    color_depth = int(config[CONF_COLOR_DEPTH].removesuffix("bit"))
    bufferpixels = COLOR_DEPTHS[color_depth]

    display_pixel_mode = DISPLAY_PIXEL_MODES[config[CONF_PIXEL_MODE]][1]
    bus_type = config[CONF_BUS_MODE]
    if bus_type == TYPE_SINGLE and config.get(CONF_SPI_16, False):
        # If the bus mode is single and spi_16 is set, use single 16-bit mode
        bus_type = BusType.BUS_TYPE_SINGLE_16
    else:
        bus_type = BusTypes[bus_type]
    buffer_type = cg.uint8 if color_depth == 8 else cg.uint16
    frac = denominator(config)
    madctl = model.get_madctl(model.get_base_transform(config), config)
    templateargs = [
        buffer_type,
        bufferpixels,
        config[CONF_BYTE_ORDER] == "big_endian",
        display_pixel_mode,
        bus_type,
        width,
        height,
        offset_width,
        offset_height,
        pad_width,
        pad_height,
        madctl,
        has_hardware_transform,
    ]
    # If a buffer is required, use MipiSpiBuffer, otherwise use MipiSpi
    if requires_buffer(config):
        templateargs.extend(
            [
                frac,
                config[CONF_DRAW_ROUNDING],
            ]
        )
        return MipiSpiBuffer, templateargs
    return MipiSpi, templateargs


PowerMode = mipi_spi_ns.enum("PowerMode", is_class=True)
POWER_MODES = {
    "ON": PowerMode.POWER_MODE_ON,
    "DISPLAY_OFF": PowerMode.POWER_MODE_DISPLAY_OFF,
    "SLEEP": PowerMode.POWER_MODE_SLEEP,
}

# The action and the condition take the same keys -- a display and a mode -- so
# they share one schema and cannot drift apart.
POWER_MODE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(MipiSpi),
        cv.Required(CONF_MODE): cv.enum(POWER_MODES, upper=True),
    }
)

POWER_MODE_BUILDER = automation.apply_action_builder(
    "mipi_spi.set_power_mode",
    POWER_MODE_SCHEMA,
    automation.ApplyField(CONF_MODE, "set_power_mode", PowerMode),
)

POWER_MODE_CHECK = automation.ApplyCall(
    "is_power_mode({})", ((CONF_MODE, PowerMode),)
)


def _register_power_mode_target(config: ConfigType) -> ConfigType:
    # IDs are resolved only after the regular action/condition schemas run.
    targets = CORE.data.setdefault(DOMAIN, {}).setdefault(KEY_POWER_MODE_TARGETS, [])
    targets.append(config[CONF_ID])
    return config


@automation.register_action(
    "mipi_spi.set_power_mode",
    automation.ApplyAction,
    cv.All(POWER_MODE_SCHEMA, _register_power_mode_target),
    synchronous=True,
)
async def set_power_mode_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> cg.MockObj:
    return await POWER_MODE_BUILDER(config, action_id, template_arg, args)


# Reading the mode registers the target just like setting it does, so a config
# that only ever asks the question still gets the panel support checked.
automation.register_apply_condition(
    "mipi_spi.is_power_mode",
    cv.All(POWER_MODE_SCHEMA, _register_power_mode_target),
    POWER_MODE_CHECK,
)


async def to_code(config: ConfigType) -> None:
    model = MODELS[config[CONF_MODEL]]
    var_id = config[CONF_ID]
    init_sequence = model.get_sequence(config, add_madctl=False, add_reset=True)
    var_id.type, templateargs = get_instance(config)
    var = cg.new_Pvariable(var_id, TemplateArguments(*templateargs))
    table = cg.shared_progmem_array("mipi_spi_init_sequence", cg.uint8, init_sequence)
    cg.add(var.set_init_sequence(table, len(init_sequence)))
    cg.add(var.set_model(config[CONF_MODEL]))
    if sleep_wake_delay := _power_mode_wake_delay(model):
        cg.add(var.set_sleep_wake_delay(sleep_wake_delay))
    if _power_mode_targeted(config):
        # set_power_mode()/is_power_mode() are compiled in only when an action or
        # a condition asks for them; validation has already refused a panel that
        # cannot do it.
        cg.add_define("USE_MIPI_SPI_POWER_MODE")
    for pin in config.get(CONF_ENABLE_PIN, ()):
        cg.add(register_enable_pin(var, await cg.gpio_pin_expression(pin)))

    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))
    await cg.add_pin(var.set_dc_pin, config.get(CONF_DC_PIN))

    if config.get(CONF_INVERT_COLORS):
        cg.add(var.set_invert_colors(True))
    await display.add_writer(var, config)
    await display.register_display(var, config)
    await spi.register_spi_device(var, config, write_only=True)
