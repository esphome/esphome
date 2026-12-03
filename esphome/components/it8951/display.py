"""
ESPHome configuration for the IT8951 e-paper controller.
"""

from collections.abc import Callable
from typing import Any

from esphome import automation, core, pins
import esphome.codegen as cg
from esphome.components import display, spi
from esphome.components.display import (
    CONF_SHOW_TEST_CARD,
    requires_buffer,
    validate_rotation,
)
from esphome.components.mipi import model_schema_extractor
import esphome.config_validation as cv
from esphome.config_validation import update_interval
from esphome.const import (
    CONF_AUTO_CLEAR_ENABLED,
    CONF_BUSY_PIN,
    CONF_CS_PIN,
    CONF_DATA_RATE,
    CONF_DIMENSIONS,
    CONF_ENABLE_PIN,
    CONF_FULL_UPDATE_EVERY,
    CONF_HEIGHT,
    CONF_ID,
    CONF_INVERT_COLORS,
    CONF_LAMBDA,
    CONF_MIRROR_X,
    CONF_MIRROR_Y,
    CONF_MODE,
    CONF_MODEL,
    CONF_PAGES,
    CONF_RESET_DURATION,
    CONF_RESET_PIN,
    CONF_ROTATION,
    CONF_SLEEP_WHEN_DONE,
    CONF_SWAP_XY,
    CONF_TRANSFORM,
    CONF_UPDATE_INTERVAL,
    CONF_WIDTH,
)
from esphome.cpp_generator import RawExpression
from esphome.types import ConfigType

AUTO_LOAD = ["split_buffer"]
DEPENDENCIES = ["spi"]

CONF_VCOM = "vcom"
CONF_VCOM_REGISTER = "vcom_register"
CONF_FORCE_TEMPERATURE = "force_temperature"
CONF_GRAYSCALE = "grayscale"
CONF_DITHERING = "dithering"
CONF_UPDATE_MODE = "update_mode"
CONF_USE_LEGACY_DPY_AREA = "use_legacy_dpy_area"
CONF_DIRECT_DRAW = "direct_draw"
CONF_CLEAN = "clean"

# VCOM SET sub-command selectors. The IT8951 firmware accepts different
# values across panels; most respond to 0x0001, but a few — e.g. the Seeed
# reTerminal E1003 — only respond to 0x0002 and silently drop 0x0001.
VCOM_REGISTER_DEFAULT = 0x0001
VCOM_REGISTER_ALT = 0x0002
VCOM_REGISTER_OPTIONS = (VCOM_REGISTER_DEFAULT, VCOM_REGISTER_ALT)

it8951_ns = cg.esphome_ns.namespace("it8951")
IT8951Display = it8951_ns.class_("IT8951Display", display.Display, spi.SPIDevice)
IT8951BufferedDisplay = it8951_ns.class_("IT8951BufferedDisplay", IT8951Display)
IT8951DirectDisplay = it8951_ns.class_("IT8951DirectDisplay", IT8951Display)

# Hardware waveform modes exposed to YAML. Strings are mapped to the C++
# UpdateMode enum so the runtime can store the mode as a uint16_t rather
# than a std::string (avoiding a heap-resident member; see ESPHome
# CLAUDE.md "STL Container Guidelines"). "fast" and "full" are
# convenience aliases for DU and GC16 respectively.
UpdateMode = it8951_ns.enum("UpdateMode")
UPDATE_MODE_OPTIONS = {
    "INIT": UpdateMode.UPDATE_MODE_INIT,
    "DU": UpdateMode.UPDATE_MODE_DU,
    "GC16": UpdateMode.UPDATE_MODE_GC16,
    "GL16": UpdateMode.UPDATE_MODE_GL16,
    "GLR16": UpdateMode.UPDATE_MODE_GLR16,
    "GLD16": UpdateMode.UPDATE_MODE_GLD16,
    "DU4": UpdateMode.UPDATE_MODE_DU4,
    "A2": UpdateMode.UPDATE_MODE_A2,
    "FAST": UpdateMode.UPDATE_MODE_DU,
    "FULL": UpdateMode.UPDATE_MODE_GC16,
    "DEFAULT": UpdateMode.UPDATE_MODE_NONE,
}
update_mode = cv.enum(UPDATE_MODE_OPTIONS, upper=True)


# Transform flag values mirror the C++ TRANSFORM_* constants.
_TRANSFORM_NONE = 0
_TRANSFORM_MIRROR_X = 1
_TRANSFORM_MIRROR_Y = 2
_TRANSFORM_SWAP_XY = 4
_TRANSFORM_FLAGS = {
    CONF_MIRROR_X: _TRANSFORM_MIRROR_X,
    CONF_MIRROR_Y: _TRANSFORM_MIRROR_Y,
    CONF_SWAP_XY: _TRANSFORM_SWAP_XY,
}


class IT8951Model:
    """A specific board / panel preset for the IT8951 controller."""

    models: dict[str, "IT8951Model"] = {}

    def __init__(self, name: str, **defaults: Any) -> None:
        name = name.upper()
        self.name = name
        self.defaults = defaults
        IT8951Model.models[name] = self

    def get_default(self, key: str, fallback: Any = None) -> Any:
        return self.defaults.get(key, fallback)

    def get_dimensions(self, config: ConfigType) -> tuple[int, int]:
        # If dimensions are in config, use them; otherwise fall back to model defaults.
        if CONF_DIMENSIONS in config:
            dimensions = config[CONF_DIMENSIONS]
            if isinstance(dimensions, dict):
                return dimensions[CONF_WIDTH], dimensions[CONF_HEIGHT]
            return tuple(dimensions)
        # Model must have defaults if dimensions not in config.
        return self.get_default(CONF_WIDTH), self.get_default(CONF_HEIGHT)


# --- Model presets ----------------------------------------------------------
# The generic model leaves dimensions and pin choices up to the user.
IT8951Model("it8951", vcom=2300, sleep_when_done=True, data_rate=12_000_000)

IT8951Model(
    "m5stack-m5paper",
    width=960,
    height=540,
    busy_pin=27,
    reset_pin=23,
    cs_pin=15,
    vcom=2300,
    sleep_when_done=True,
    data_rate=20_000_000,
)

IT8951Model(
    "seeed-reterminal-e1003",
    width=1872,
    height=1404,
    busy_pin=13,
    reset_pin=12,
    cs_pin=10,
    # Board power-enable rails: 1.8V logic supply (GPIO21) and the EPD supply
    # (GPIO11). Driven high during setup so no separate power_supply is needed, and held low during deep_sleep.
    enable_pin=[{"number": 21, "hold_state": True}, {"number": 11, "hold_state": True}],
    vcom=1400,
    # reTerminal E1003 panel firmware only accepts the 0x0002 VCOM SET
    # selector; using the default 0x0001 leaves VCOM unchanged and breaks
    # grayscale waveforms (GC16/GL16) — INIT still works because it does
    # not depend on VCOM accuracy.
    vcom_register=VCOM_REGISTER_ALT,
    # The reTerminal E1003 ships with on-die temperature sensing disabled,
    # so the host must declare an operating temperature; otherwise the
    # waveform LUT defaults to a value that produces no visible change
    # for grayscale modes.
    force_temperature=25,
    sleep_when_done=False,
    data_rate=20_000_000,
    mirror_x=True,
)

IT8951Model(
    "seeed-ee03",
    width=1872,
    height=1404,
    busy_pin=4,
    reset_pin=38,
    cs_pin=44,
    vcom=1400,
    sleep_when_done=False,
    data_rate=4_000_000,
)

# ---------------------------------------------------------------------------

DIMENSION_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_WIDTH): cv.int_,
        cv.Required(CONF_HEIGHT): cv.int_,
    }
)


def _model_pin_option(
    model: IT8951Model, key: str, schema: Callable[[Any], Any]
) -> tuple[cv.Optional | cv.Required, Callable[[Any], Any]]:
    default = model.get_default(key)
    if default is None:
        return cv.Required(key), schema
    return cv.Optional(key, default=default), schema


def _model_schema(config: ConfigType) -> cv.Schema:
    model = IT8951Model.models[config[CONF_MODEL]]
    has_default_dimensions = (
        model.get_default(CONF_WIDTH) is not None
        and model.get_default(CONF_HEIGHT) is not None
    )
    dimensions_key = (
        cv.Optional(
            CONF_DIMENSIONS,
            default={
                CONF_WIDTH: model.get_default(CONF_WIDTH),
                CONF_HEIGHT: model.get_default(CONF_HEIGHT),
            },
        )
        if has_default_dimensions
        else cv.Required(CONF_DIMENSIONS)
    )

    schema = display.FULL_DISPLAY_SCHEMA.extend(
        spi.spi_device_schema(
            cs_pin_required=False,
            default_mode="MODE0",
            default_data_rate=model.get_default(CONF_DATA_RATE, 10_000_000),
        )
    ).extend(
        {
            cv.GenerateID(): cv.declare_id(IT8951Display),
            cv.Required(CONF_MODEL): cv.one_of(model.name, upper=True, space="-"),
            cv.Optional(CONF_ROTATION, default=0): validate_rotation,
            cv.Optional(CONF_UPDATE_INTERVAL, default=cv.UNDEFINED): update_interval,
            cv.Optional(CONF_FULL_UPDATE_EVERY, default=30): cv.int_range(1, 255),
            cv.Optional(CONF_TRANSFORM): cv.Schema(
                {
                    cv.Required(CONF_MIRROR_X): cv.boolean,
                    cv.Required(CONF_MIRROR_Y): cv.boolean,
                    cv.Optional(CONF_SWAP_XY, default=False): cv.boolean,
                }
            ),
            cv.Optional(
                CONF_INVERT_COLORS, default=model.get_default(CONF_INVERT_COLORS, False)
            ): cv.boolean,
            cv.Optional(
                CONF_SLEEP_WHEN_DONE,
                default=model.get_default(CONF_SLEEP_WHEN_DONE, False),
            ): cv.boolean,
            # Pixel format: true = 4bpp grayscale, false = packed 1bpp
            # monochrome. Monochrome halves the framebuffer and enables fast DU
            # partial refreshes; grayscale gives 16 levels but always uses GC16.
            cv.Optional(
                CONF_GRAYSCALE, default=model.get_default(CONF_GRAYSCALE, True)
            ): cv.boolean,
            # Monochrome only: ordered-dither pale colours so they render as
            # visible stipple. Disable for a crisp hard black/white threshold
            # (better for purely black/white text). No effect in grayscale mode.
            cv.Optional(
                CONF_DITHERING, default=model.get_default(CONF_DITHERING, True)
            ): cv.boolean,
            cv.Optional(
                CONF_VCOM, default=model.get_default(CONF_VCOM, 2300)
            ): cv.int_range(0, 5000),
            cv.Optional(
                CONF_VCOM_REGISTER,
                default=model.get_default(CONF_VCOM_REGISTER, VCOM_REGISTER_DEFAULT),
            ): cv.one_of(*VCOM_REGISTER_OPTIONS, int=True),
            **(
                {
                    cv.Optional(
                        CONF_FORCE_TEMPERATURE,
                        default=model.get_default(CONF_FORCE_TEMPERATURE),
                    ): cv.int_range(min=-40, max=85)
                }
                if model.get_default(CONF_FORCE_TEMPERATURE) is not None
                else {}
            ),
            cv.Optional(
                CONF_USE_LEGACY_DPY_AREA,
                default=model.get_default(CONF_USE_LEGACY_DPY_AREA, False),
            ): cv.boolean,
            cv.Optional(CONF_UPDATE_MODE): update_mode,
            # Stream LVGL's output straight into controller memory instead of
            # keeping a framebuffer on the ESP.
            cv.Optional(CONF_DIRECT_DRAW, default=False): cv.boolean,
            # One or more GPIOs driven high during setup to power on the panel
            # (e.g. board power-enable rails), before reset and init.
            **display.enable_pin_schema(model, config),
            cv.Optional(CONF_RESET_DURATION): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(max=core.TimePeriod(milliseconds=500)),
            ),
            dimensions_key: DIMENSION_SCHEMA,
        }
    )

    # Pin options: required if the model doesn't supply a default.
    pin_specs = (
        (CONF_BUSY_PIN, pins.gpio_input_pin_schema),
        (CONF_RESET_PIN, pins.gpio_output_pin_schema),
        (CONF_CS_PIN, pins.gpio_output_pin_schema),
    )
    pin_extra = {}
    for key, schema_value in pin_specs:
        opt, sv = _model_pin_option(model, key, schema_value)
        pin_extra[opt] = sv
    return schema.extend(pin_extra)


# The generic model would make dimensions and pins look required and leave out
# force_temperature; a board preset shows every key, all optional.
@model_schema_extractor(
    IT8951Model.models,
    lambda _: _model_schema({CONF_MODEL: "SEEED-RETERMINAL-E1003"}),
)
def _customise_schema(config: ConfigType) -> ConfigType:
    config = cv.Schema(
        {
            cv.Required(CONF_MODEL): cv.one_of(
                *IT8951Model.models, upper=True, space="-"
            )
        },
        extra=cv.ALLOW_EXTRA,
    )(config)

    model_config = _model_schema(config)(config)

    model = IT8951Model.models[config[CONF_MODEL].upper()]
    width, height = model.get_dimensions(model_config)

    direct_draw = model_config[CONF_DIRECT_DRAW]
    if direct_draw and requires_buffer(model_config):
        raise cv.Invalid(
            f"'{CONF_DIRECT_DRAW}' cannot be used with 'lambda', 'pages' or "
            f"'{CONF_SHOW_TEST_CARD}', which need a framebuffer.",
            [CONF_DIRECT_DRAW],
        )
    display.add_metadata(
        model_config[CONF_ID],
        width,
        height,
        # Both classes rotate for free: per pixel in the buffered class, by the
        # order the source is read in when packing a direct-draw row.
        has_hardware_rotation=True,
        has_writer=requires_buffer(model_config)
        or model_config.get(CONF_AUTO_CLEAR_ENABLED) is True,
        # Report the configured rotation so LVGL can detect (and reject) a
        # rotation set in the display config instead of the LVGL config.
        rotation=model_config.get(CONF_ROTATION, 0),
        # Direct draw loads each LVGL block as it is: a load starts and ends on a
        # 4-pixel boundary in grayscale, 16 for the 8bpp-packed monochrome load,
        # and an aligned panel width (see _final_validate) keeps mirrored and
        # clipped blocks aligned. The framebuffer has no such need. The 32-pixel X
        # snap a partial refresh needs is applied when presenting, on X only, so
        # rounding LVGL's areas to it would only inflate every redraw.
        draw_rounding=(16 if direct_draw and not model_config[CONF_GRAYSCALE] else 4),
        requires_update_when_display_idle=direct_draw,
    )

    return model_config


CONFIG_SCHEMA = _customise_schema


def _final_validate(config: ConfigType) -> None:
    # IT8951 reads from SPI (DevInfo, VCOM, register reads) so MISO is required.
    spi.final_validate_device_schema("it8951", require_miso=True, require_mosi=True)(
        config
    )

    if config[CONF_DIRECT_DRAW]:
        from esphome.components.lvgl import draws_on_display

        if not draws_on_display(config[CONF_ID]):
            raise cv.Invalid(
                f"'{CONF_DIRECT_DRAW}' requires an LVGL instance that draws on this display.",
                [CONF_DIRECT_DRAW],
            )
        # LVGL lays out the native panel size, which a swap would not match
        if config.get(CONF_TRANSFORM, {}).get(CONF_SWAP_XY):
            raise cv.Invalid(
                f"'{CONF_SWAP_XY}' cannot be used with '{CONF_DIRECT_DRAW}': "
                "set 'rotation' in the LVGL config instead.",
                [CONF_TRANSFORM, CONF_SWAP_XY],
            )
        # They draw at any position, and not only while the panel is idle
        if writers := display.get_external_writers(config[CONF_ID]):
            raise cv.Invalid(
                f"'{CONF_DIRECT_DRAW}' cannot be used with {', '.join(sorted(set(writers)))}, "
                "which draws on the display outside LVGL.",
                [CONF_DIRECT_DRAW],
            )

    drawn_by_writer = CONF_LAMBDA in config or CONF_PAGES in config
    if not drawn_by_writer and display.has_external_writer(config[CONF_ID]):
        if CONF_UPDATE_INTERVAL not in config:
            config[CONF_UPDATE_INTERVAL] = update_interval("never")
    else:
        if not drawn_by_writer:
            config[CONF_SHOW_TEST_CARD] = True
        if CONF_UPDATE_INTERVAL not in config:
            # The schema leaves this undefined so that a panel driven by LVGL is
            # not polled at the core default of one second. A lambda or the test
            # card still needs a clock of its own, though: without one nothing
            # is ever drawn. Same default as epaper_spi.
            config[CONF_UPDATE_INTERVAL] = update_interval("1min")

    # A load into image memory starts and ends on a 4-pixel boundary in grayscale,
    # 16 for the 8bpp-packed monochrome load. The buffered class loads whole rows,
    # so the width itself must be aligned; with direct draw, rotation and mirroring
    # map a rectangle to width - x - w, so LVGL's aligned rectangles stay aligned
    # only on an aligned width. Every model preset satisfies this; a generic model
    # with hand-entered dimensions need not.
    model = IT8951Model.models[config[CONF_MODEL]]
    width, _ = model.get_dimensions(config)
    align = 4 if config[CONF_GRAYSCALE] else 16
    if width % align:
        pixel_format = "grayscale" if config[CONF_GRAYSCALE] else "monochrome"
        raise cv.Invalid(
            f"Width {width} must be a multiple of {align} in {pixel_format}: "
            f"the IT8951 loads image data in blocks of {align} pixels.",
            [CONF_DIMENSIONS],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    model = IT8951Model.models[config[CONF_MODEL]]
    width, height = model.get_dimensions(config)

    var_id = config[CONF_ID]
    if config[CONF_DIRECT_DRAW]:
        var_id.type = IT8951DirectDisplay
        # One row of the widest block in the wire format, as row_bytes() in it8951_pixels.h
        row_bytes = (
            (width + 1) // 2 if config[CONF_GRAYSCALE] else (width + 15) // 16 * 2
        )
        row_buffer = cg.static_buffer(var_id, cg.uint8, row_bytes)
        var = cg.new_Pvariable(var_id, model.name, width, height, row_buffer)
    else:
        var_id.type = IT8951BufferedDisplay
        var = cg.new_Pvariable(var_id, model.name, width, height)
    await display.register_display(var, config)
    await spi.register_spi_device(var, config, write_only=False)

    await display.add_writer(var, config)
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))
    await cg.add_pin(var.set_busy_pin, config.get(CONF_BUSY_PIN))
    if enable_pins := config.get(CONF_ENABLE_PIN):
        cg.add(
            var.set_enable_pins(
                [await cg.gpio_pin_expression(pin) for pin in enable_pins]
            )
        )
    cg.add(var.set_full_update_every(config[CONF_FULL_UPDATE_EVERY]))
    cg.add_optional(var.set_reset_duration, config.get(CONF_RESET_DURATION))
    if config.get(CONF_INVERT_COLORS):
        cg.add(var.set_invert_colors(True))
    if config.get(CONF_SLEEP_WHEN_DONE):
        cg.add(var.set_sleep_when_done(True))
    cg.add(var.set_vcom(config[CONF_VCOM]))
    cg.add(var.set_vcom_register(config[CONF_VCOM_REGISTER]))
    cg.add_optional(var.set_force_temperature, config.get(CONF_FORCE_TEMPERATURE))
    if config.get(CONF_USE_LEGACY_DPY_AREA):
        cg.add(var.set_use_legacy_dpy_area(True))
    cg.add(var.set_grayscale(config[CONF_GRAYSCALE]))
    cg.add(var.set_dithering(config[CONF_DITHERING]))
    cg.add_optional(var.set_update_mode, config.get(CONF_UPDATE_MODE))

    transform = config.get(
        CONF_TRANSFORM,
        {
            CONF_MIRROR_X: model.get_default(CONF_MIRROR_X),
            CONF_MIRROR_Y: model.get_default(CONF_MIRROR_Y),
        },
    )

    transform_value = sum(
        flag for key, flag in _TRANSFORM_FLAGS.items() if transform.get(key)
    )
    if transform_value:
        cg.add(var.set_transform(RawExpression(str(transform_value))))


automation.register_apply_action(
    "it8951.update",
    automation.maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(IT8951Display),
            cv.Optional(CONF_MODE, default="DEFAULT"): cv.templatable(update_mode),
        }
    ),
    automation.ApplyField(CONF_MODE, "update_mode", UpdateMode),
)


automation.register_apply_action(
    "it8951.pause",
    automation.maybe_simple_id({cv.Required(CONF_ID): cv.use_id(IT8951Display)}),
    automation.ApplyCall("set_refresh_paused(true)"),
)

# A mode is always passed on: DEFAULT is UPDATE_MODE_NONE, which both methods
# already read as "the caller named no waveform". Without the default an absent
# key would emit no statement at all, making a bare resume/refresh a no-op.
automation.register_apply_action(
    "it8951.resume",
    automation.maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(IT8951Display),
            cv.Optional(CONF_MODE, default="DEFAULT"): cv.templatable(update_mode),
        }
    ),
    automation.ApplyField(CONF_MODE, "set_refresh_paused(false, {})", UpdateMode),
)

automation.register_apply_action(
    "it8951.refresh",
    automation.maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(IT8951Display),
            cv.Optional(CONF_MODE, default="DEFAULT"): cv.templatable(update_mode),
            # Drive every pixel to the background level first, so a fast waveform
            # shows the frame without a ghost of the previous one
            cv.Optional(CONF_CLEAN, default=False): cv.templatable(cv.boolean),
        }
    ),
    automation.ApplyCall(
        "refresh_now({}, {})", ((CONF_MODE, UpdateMode), (CONF_CLEAN, cg.bool_))
    ),
)
