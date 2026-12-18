from collections.abc import Callable
from dataclasses import dataclass, field
import enum
import logging

import esphome.automation as auto
import esphome.codegen as cg
from esphome.components import power_supply
from esphome.components.const import CONF_CHANNEL_COLORS, CONF_IS_WRGB
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_COLD_WHITE_COLOR_TEMPERATURE,
    CONF_COLOR_CORRECT,
    CONF_CONSTANT_BRIGHTNESS,
    CONF_DEFAULT_TRANSITION_LENGTH,
    CONF_EFFECT,
    CONF_EFFECTS,
    CONF_ENTITY_CATEGORY,
    CONF_FLASH_TRANSITION_LENGTH,
    CONF_GAMMA_CORRECT,
    CONF_ICON,
    CONF_ID,
    CONF_INITIAL_STATE,
    CONF_IS_RGBW,
    CONF_MQTT_ID,
    CONF_NAME,
    CONF_ON_STATE,
    CONF_ON_TURN_OFF,
    CONF_ON_TURN_ON,
    CONF_OUTPUT_ID,
    CONF_POWER_SUPPLY,
    CONF_RESTORE_MODE,
    CONF_RESTORE_STATE,
    CONF_RGB_ORDER,
    CONF_SETUP_PRIORITY,
    CONF_STATE,
    CONF_WARM_WHITE_COLOR_TEMPERATURE,
)
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    EsphomeError,
    HexInt,
    core_data_accessor,
    coroutine_with_priority,
    entity_helpers,
)
from esphome.core.entity_helpers import (
    RESTORE_STATE_NONE,
    entity_duplicate_validator,
    lazy_load_setup,
    lazy_load_validator,
    mqtt_component_class,
    queue_entity_register,
    setup_entity,
)
from esphome.cpp_generator import (
    Expression,
    MockObj,
    MockObjClass,
    VariableDeclarationExpression,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from .automation import LIGHT_STATE_SCHEMA
from .effects import (
    ADDRESSABLE_EFFECTS,
    BINARY_EFFECTS,
    EFFECTS_REGISTRY,
    MONOCHROMATIC_EFFECTS,
    RGB_EFFECTS,
    validate_effects,
)
from .restore_state import (
    LEGACY_RESTORE_MODES,
    RESTORE_STATE_SCHEMA,
    _build_state_lambda,
    _initial_state_overridden_by_legacy_mode,
    _initial_state_statements,
    _legacy_cold_boot_statements,
    _legacy_restore_statements,
    _restore_state_statements,
)
from .types import (  # noqa: F401
    AddressableLight,
    AddressableLightState,
    BufferColorAccessor,
    ChannelColors,
    ColorMode,
    ConstantBrightness,
    GammaTable,
    LightEffect,
    LightOutput,
    LightState,
    LightStateRTCState,
    PowerEstimation,
    light_ns,
)

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@esphome/core"]
IS_PLATFORM_COMPONENT = True

DOMAIN = "light"
CONF_GAMMA_TABLE_ID = "gamma_table_id"
CONF_RESUME_EFFECT = "resume_effect"
CONF_WRITE_ON_SETUP = "write_on_setup"

CONF_POWER_ESTIMATION = "power_estimation"
CONF_MA_PER_LED_RED = "ma_per_led_red"
CONF_MA_PER_LED_GREEN = "ma_per_led_green"
CONF_MA_PER_LED_BLUE = "ma_per_led_blue"
CONF_MA_PER_LED_WHITE = "ma_per_led_white"
CONF_IDLE_MA_PER_LED = "idle_ma_per_led"
CONF_MAX_CURRENT_MA = "max_current_ma"

POWER_ESTIMATION_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_MA_PER_LED_RED, default=20.0): cv.positive_float,
        cv.Optional(CONF_MA_PER_LED_GREEN, default=20.0): cv.positive_float,
        cv.Optional(CONF_MA_PER_LED_BLUE, default=20.0): cv.positive_float,
        cv.Optional(CONF_MA_PER_LED_WHITE, default=20.0): cv.positive_float,
        cv.Optional(CONF_IDLE_MA_PER_LED, default=1.0): cv.positive_float,
        cv.Optional(CONF_MAX_CURRENT_MA): cv.positive_not_null_float,
    }
)


@dataclass
class EffectRef:
    """A pending effect name reference from a light action to validate."""

    light_id: ID
    effect_name: str
    component_path: list[str | int]  # path_context when the action was validated


@dataclass
class EffectCycleRef:
    """A pending light.effect.next/previous action to validate.

    Records that the referenced light needs at least one effect configured.
    """

    light_id: ID
    component_path: list[str | int]


@dataclass
class LightData:
    gamma_tables: dict = field(default_factory=dict)  # gamma_value -> fwd_arr
    effect_refs: list[EffectRef] = field(default_factory=list)
    effect_cycle_refs: list[EffectCycleRef] = field(default_factory=list)
    # id() of a light's ID -> (that ID, its type); the ID is kept so its id() is not reused
    light_types: dict[int, tuple[ID, "LightType"]] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, LightData)


def generate_gamma_table(gamma_correct: float) -> list[HexInt]:
    """Generate a 256-entry uint16 gamma lookup table.

    For gamma > 0, non-zero indices are clamped to a minimum of 1 to preserve
    the invariant that non-zero input always produces non-zero output. Without
    this, small brightness values (e.g. 1%) get quantized to exactly 0.0,
    which breaks zero_means_zero logic in FloatOutput.
    """
    if gamma_correct > 0:
        return [
            HexInt(
                max(1, min(65535, int(round((i / 255.0) ** gamma_correct * 65535))))
                if i > 0
                else HexInt(0)
            )
            for i in range(256)
        ]
    return [HexInt(int(round(i / 255.0 * 65535))) for i in range(256)]


def gamma_table_initializer(gamma_correct: float) -> str:
    """C++ initializer for a light::GammaTable: the lookup table, then gamma * 100."""
    lut = ", ".join(f"0x{int(v):04X}" for v in generate_gamma_table(gamma_correct))
    # gamma_x100 is a uint16_t; platforms that redefine gamma_correct leave it unbounded, so saturate here
    return f"{{{{{lut}}}, {min(0xFFFF, round(gamma_correct * 100))}}}"


def _get_or_create_gamma_table(gamma_correct: float, table_id: ID) -> cg.RawExpression:
    data = _get_data()
    if gamma_correct in data.gamma_tables:
        return data.gamma_tables[gamma_correct]

    # table_id is generated and resolved against every declared ID, so it can't collide with a
    # YAML ID; lights sharing a gamma reuse the first light's table.
    cg.add(
        cg.RawStatement(
            f"static constexpr light::GammaTable {table_id} PROGMEM = "
            f"{gamma_table_initializer(gamma_correct)};"
        )
    )
    table = cg.RawExpression(f"&{table_id}")
    data.gamma_tables[gamma_correct] = table
    return table


def find_effect_index(effects: list, effect_name: str) -> int | None:
    """Find the 1-based index of an effect by name (case-insensitive).

    Returns 0 for "None" (no effect), the 1-based index if found, or None if not found.
    """
    effect_name_lower = effect_name.lower()
    if effect_name_lower == "none":
        return 0
    for i, effect_conf in enumerate(effects):
        key = next(iter(effect_conf))
        if effect_conf[key][CONF_NAME].lower() == effect_name_lower:
            return i + 1
    return None


def available_effects_str(effects: list) -> str:
    """Return a comma-separated string of available effect names."""
    available = [
        effect_conf[next(iter(effect_conf))][CONF_NAME] for effect_conf in effects
    ]
    return ", ".join(f"'{name}'" for name in available) if available else "none"


def effect_not_found_message(effect_name: str, effects: list, light: str) -> str:
    """Return the error for an effect name that `light` (e.g. "this light") lacks."""
    return (
        f"Effect '{effect_name}' not found for {light}. "
        f"Available effects: {available_effects_str(effects)}"
    )


# Accepted values of the deprecated `rgb_order` key.
RGB_ORDERS = ("RGB", "RBG", "GRB", "GBR", "BGR", "BRG")

_RGB_CHANNELS = frozenset("RGB")
_RGBW_CHANNELS = frozenset("RGBW")


def validate_channel_colors(value: str) -> str:
    """Validate the channel order of an addressable strip, e.g. "GRB" or "WRGB"."""
    value = cv.string_strict(value).upper()
    channels = frozenset(value)
    if len(channels) != len(value) or channels not in (_RGB_CHANNELS, _RGBW_CHANNELS):
        raise cv.Invalid(
            f"'{value}' is not a valid channel order. List each of R, G and B exactly "
            "once, optionally with a single W, in the order the strip expects them "
            "(for example GRB, GRBW or WRGB)"
        )
    return value


def channel_colors_struct(value: str) -> cg.MockObj:
    """Build the C++ `light::ChannelColors` for a validated channel order string."""
    return ChannelColors(
        *(value.index(channel) for channel in "RGBW" if channel in value)
    )


def static_led_buffer(
    output_id: ID,
    num_leds: int,
    bytes_per_led: int,
    extra_bytes: int | Expression = 0,
    *,
    psram: bool = False,
) -> MockObj:
    """Static block for `BufferColorAccessor::set_buffer`: `buffer_bytes()`, then `extra_bytes`.

    With `psram=True` a build with PSRAM allocates it instead, see `cg.static_buffer`.
    """
    size = BufferColorAccessor.static_("buffer_bytes")(num_leds, bytes_per_led)
    if extra_bytes:
        size = size + extra_bytes
    return cg.static_buffer(output_id, cg.uint8, size, psram=psram)


def _quote_and_join(keys: list[str]) -> str:
    """Quote each key and join them into a readable list, e.g. "'a', 'b' and 'c'"."""
    quoted = [f"'{key}'" for key in keys]
    if len(quoted) == 1:
        return quoted[0]
    return f"{', '.join(quoted[:-1])} and {quoted[-1]}"


def migrate_channel_colors(
    *, removed_in: str, component: str
) -> Callable[[ConfigType], ConfigType]:
    """Fold the deprecated `rgb_order`, `is_rgbw` and `is_wrgb` keys into `channel_colors`.

    This also enforces that `channel_colors` is set, which the schema cannot do on its
    own while the deprecated keys are still accepted. After this runs, `to_code` only
    ever sees `channel_colors`.
    """

    def validator(config: ConfigType) -> ConfigType:
        config = config.copy()
        deprecated = [
            key for key in (CONF_RGB_ORDER, CONF_IS_RGBW, CONF_IS_WRGB) if key in config
        ]
        if CONF_CHANNEL_COLORS in config:
            if deprecated:
                raise cv.Invalid(
                    f"'{CONF_CHANNEL_COLORS}' cannot be combined with "
                    f"{_quote_and_join(deprecated)}"
                )
            return config
        if CONF_RGB_ORDER not in config:
            raise cv.Invalid(
                f"'{CONF_CHANNEL_COLORS}' is required", path=[CONF_CHANNEL_COLORS]
            )
        rgb_order = config.pop(CONF_RGB_ORDER)
        is_rgbw = config.pop(CONF_IS_RGBW, False)
        is_wrgb = config.pop(CONF_IS_WRGB, False)
        if is_rgbw and is_wrgb:
            raise cv.Invalid(
                f"'{CONF_IS_RGBW}' and '{CONF_IS_WRGB}' cannot both be enabled"
            )
        if is_wrgb:
            channel_colors = f"W{rgb_order}"
        elif is_rgbw:
            channel_colors = f"{rgb_order}W"
        else:
            channel_colors = rgb_order
        _LOGGER.warning(
            "[%s] %s %s deprecated, use '%s: %s'. Will be removed in %s",
            component,
            _quote_and_join(deprecated),
            "are" if len(deprecated) > 1 else "is",
            CONF_CHANNEL_COLORS,
            channel_colors,
            removed_in,
        )
        config[CONF_CHANNEL_COLORS] = channel_colors
        return config

    return validator


def _final_validate(config: ConfigType) -> None:
    """Validate every configured light's own resolved config, and all recorded
    effect name references against their target lights.

    FINAL_VALIDATE_SCHEMA for a platform-based domain like `light:` runs once for
    the whole domain, not once per entry -- `config` is the full list of light
    platform entries across the file, not a single light's own config.
    """
    for light_config in config:
        initial_state = light_config.get(CONF_INITIAL_STATE) or {}
        cold_boot_state = initial_state.get(CONF_STATE, False)
        restore_mode = light_config.get(CONF_RESTORE_MODE)
        if restore_mode is not None:
            legacy = LEGACY_RESTORE_MODES[restore_mode]
            cold_boot_state = legacy.cold_boot_state
            if _initial_state_overridden_by_legacy_mode(
                legacy, light_config.get(CONF_INITIAL_STATE)
            ):
                _LOGGER.warning(
                    "[%s] 'initial_state: state' is ignored because 'restore_mode: %s' "
                    "always sets the light %s at boot; use 'restore_state:' instead for "
                    "per-field control",
                    light_config.get(CONF_NAME) or light_config[CONF_ID],
                    restore_mode,
                    "ON" if legacy.cold_boot_state else "OFF",
                )
        effect_name = initial_state.get(CONF_EFFECT, "none")
        if (
            effect_name.lower() != "none"
            and not cold_boot_state
            and not light_config.get(CONF_RESUME_EFFECT)
        ):
            _LOGGER.warning(
                "[%s] 'initial_state: effect: %s' does not start at boot because the "
                "light boots OFF; add 'resume_effect: true' to start it at the first "
                "turn-on",
                light_config.get(CONF_NAME) or light_config[CONF_ID],
                effect_name,
            )

    data = _get_data()
    if not data.effect_refs and not data.effect_cycle_refs:
        return

    # Drain the lists so each recorded reference is only validated once.
    refs = data.effect_refs
    data.effect_refs = []
    cycle_refs = data.effect_cycle_refs
    data.effect_cycle_refs = []

    fconf = fv.full_config.get()

    for ref in refs:
        try:
            light_config = fv.get_declaring_config(ref.light_id, fconf)
        except KeyError:
            # Light ID not found — ID validation will have already reported this
            continue

        effects = light_config.get(CONF_EFFECTS, [])

        if find_effect_index(effects, ref.effect_name) is None:
            raise cv.FinalExternalInvalid(
                effect_not_found_message(
                    ref.effect_name, effects, f"light '{ref.light_id}'"
                ),
                path=[cv.ROOT_CONFIG_PATH] + ref.component_path,
            )

    for ref in cycle_refs:
        try:
            light_config = fv.get_declaring_config(ref.light_id, fconf)
        except KeyError:
            continue

        if not light_config.get(CONF_EFFECTS):
            raise cv.FinalExternalInvalid(
                f"Light '{ref.light_id}' has no effects configured, but a "
                f"'light.effect.next' or 'light.effect.previous' action "
                f"references it. Add at least one effect to the light.",
                path=[cv.ROOT_CONFIG_PATH] + ref.component_path,
            )


FINAL_VALIDATE_SCHEMA = _final_validate


# Schema default that also matches the C++ initializer in light_state.h; codegen
# skips the setter when the config equals it.
DEFAULT_FLASH_TRANSITION_LENGTH = "0s"
CONF_TRANSITION_STATE_PUBLISH_INTERVAL = "transition_state_publish_interval"

# `effect` stays out of LIGHT_STATE_SCHEMA: light.control defines it templatable and transformer-exclusive
INITIAL_STATE_SCHEMA = LIGHT_STATE_SCHEMA.extend(
    {
        cv.Optional(CONF_EFFECT): cv.string,
    }
)

_LIGHT_SCHEMA = (
    cv.ENTITY_BASE_SCHEMA.extend(entity_helpers.WEBSERVER_SORTING_SCHEMA)
    .extend(cv.MQTT_COMMAND_COMPONENT_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
    .extend(entity_helpers.ZIGBEE_LIGHT_SCHEMA)
    .extend(
        {
            cv.GenerateID(): cv.declare_id(LightState),
            cv.GenerateID(CONF_GAMMA_TABLE_ID): cv.declare_id(GammaTable),
            cv.OnlyWith(CONF_MQTT_ID, "mqtt"): cv.declare_id(
                mqtt_component_class("MQTTJSONLightComponent")
            ),
            cv.Exclusive(CONF_RESTORE_MODE, "restore"): cv.one_of(
                *LEGACY_RESTORE_MODES, upper=True, space="_"
            ),
            cv.Exclusive(CONF_RESTORE_STATE, "restore"): RESTORE_STATE_SCHEMA,
            cv.Optional(CONF_ON_TURN_ON): auto.validate_automation(),
            cv.Optional(CONF_ON_TURN_OFF): auto.validate_automation(),
            cv.Optional(CONF_ON_STATE): auto.validate_automation(),
            cv.Optional(CONF_INITIAL_STATE): INITIAL_STATE_SCHEMA,
            cv.Optional(CONF_RESUME_EFFECT, default=False): cv.boolean,
            cv.Optional(CONF_WRITE_ON_SETUP, default=False): cv.boolean,
        }
    )
)

_LIGHT_SCHEMA.add_extra(entity_duplicate_validator("light"))
_LIGHT_SCHEMA.add_extra(lazy_load_validator("zigbee", "validate_light"))


def _validate_initial_state_effect(config: ConfigType) -> ConfigType:
    """Check that `initial_state: effect` names an effect of this light."""
    initial_state = config.get(CONF_INITIAL_STATE) or {}
    if (effect_name := initial_state.get(CONF_EFFECT)) is not None:
        effects = config.get(CONF_EFFECTS, [])
        if find_effect_index(effects, effect_name) is None:
            raise cv.Invalid(
                effect_not_found_message(effect_name, effects, "this light"),
                path=[CONF_INITIAL_STATE, CONF_EFFECT],
            )
    return config


_LIGHT_SCHEMA.add_extra(_validate_initial_state_effect)


def _initial_effect_index(config: ConfigType) -> int:
    """Resolve `initial_state: effect` to its effect index, 0 when not set."""
    effect_name = (config.get(CONF_INITIAL_STATE) or {}).get(CONF_EFFECT, "none")
    effects = config.get(CONF_EFFECTS, [])
    if (index := find_effect_index(effects, effect_name)) is not None:
        return index
    # Safety net for a light whose schema skipped _validate_initial_state_effect
    raise EsphomeError(
        effect_not_found_message(effect_name, effects, f"light '{config[CONF_ID]}'")
    )


class LightType(enum.IntEnum):
    """Light type enum."""

    BINARY = 0
    BRIGHTNESS_ONLY = 1
    RGB = 2
    ADDRESSABLE = 3


def _set_light_type(type_: LightType) -> Callable[[ConfigType], ConfigType]:
    def validator(config: ConfigType) -> ConfigType:
        # Kept beside the config, not in it, so the output of `esphome config` still validates
        light_id = config[CONF_ID]
        _get_data().light_types[id(light_id)] = (light_id, type_)
        return config

    return validator


def _light_type(config: ConfigType) -> LightType | None:
    """The type a typed light schema recorded; None for one built on the bare `light.LIGHT_SCHEMA`."""
    light_id = config[CONF_ID]
    entry = _get_data().light_types.get(id(light_id))
    return entry[1] if entry is not None and entry[0] is light_id else None


_BINARY_LIGHT_SCHEMA = _LIGHT_SCHEMA.extend(
    {
        cv.Optional(CONF_EFFECTS): validate_effects(BINARY_EFFECTS),
    }
)

_BRIGHTNESS_ONLY_LIGHT_SCHEMA = _LIGHT_SCHEMA.extend(
    {
        cv.Optional(CONF_GAMMA_CORRECT, default=2.8): cv.positive_float,
        cv.Optional(
            CONF_DEFAULT_TRANSITION_LENGTH, default="1s"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_FLASH_TRANSITION_LENGTH, default=DEFAULT_FLASH_TRANSITION_LENGTH
        ): cv.positive_time_period_milliseconds,
        # Below 150ms a device cannot publish any faster and only spends CPU and traffic
        cv.Optional(CONF_TRANSITION_STATE_PUBLISH_INTERVAL): cv.time_period_range(
            cv.positive_time_period_milliseconds, min="150ms"
        ),
        cv.Optional(CONF_EFFECTS): validate_effects(MONOCHROMATIC_EFFECTS),
    }
)

_RGB_LIGHT_SCHEMA = _BRIGHTNESS_ONLY_LIGHT_SCHEMA.extend(
    {
        cv.Optional(CONF_EFFECTS): validate_effects(RGB_EFFECTS),
    }
)

_ADDRESSABLE_LIGHT_SCHEMA = _RGB_LIGHT_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(AddressableLightState),
        # The addressable transformer writes the LED buffer directly, so there is no
        # intermediate state to publish
        cv.Optional(CONF_TRANSITION_STATE_PUBLISH_INTERVAL): cv.invalid(
            "transition_state_publish_interval is not supported on addressable lights"
        ),
        cv.Optional(CONF_EFFECTS): validate_effects(ADDRESSABLE_EFFECTS),
        cv.Optional(CONF_COLOR_CORRECT): cv.All(
            [cv.percentage], cv.Length(min=3, max=4)
        ),
        cv.Optional(CONF_POWER_SUPPLY): cv.use_id(power_supply.PowerSupply),
        cv.Optional(CONF_POWER_ESTIMATION): POWER_ESTIMATION_SCHEMA,
    }
)


def _apply_default_restore_mode(
    default_restore_mode: str,
) -> Callable[[ConfigType], ConfigType]:
    # cv.Exclusive has no default, so apply the default here if neither key is configured.
    def validator(config: ConfigType) -> ConfigType:
        if CONF_RESTORE_MODE not in config and CONF_RESTORE_STATE not in config:
            config[CONF_RESTORE_MODE] = cv.one_of(
                *LEGACY_RESTORE_MODES, upper=True, space="_"
            )(default_restore_mode)
        return config

    return validator


_BASE_SCHEMAS: dict[LightType, cv.Schema] = {
    LightType.BINARY: _BINARY_LIGHT_SCHEMA,
    LightType.BRIGHTNESS_ONLY: _BRIGHTNESS_ONLY_LIGHT_SCHEMA,
    LightType.RGB: _RGB_LIGHT_SCHEMA,
    LightType.ADDRESSABLE: _ADDRESSABLE_LIGHT_SCHEMA,
}
for _type, _schema in _BASE_SCHEMAS.items():
    _schema.add_extra(_set_light_type(_type))


def light_schema(
    class_: MockObjClass,
    type_: LightType,
    *,
    entity_category: str = cv.UNDEFINED,
    icon: str = cv.UNDEFINED,
    default_restore_mode: str = cv.UNDEFINED,
) -> cv.Schema:
    schema = {
        cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(class_),
    }

    for key, default, validator in [
        (CONF_ENTITY_CATEGORY, entity_category, cv.entity_category),
        (CONF_ICON, icon, cv.icon),
    ]:
        if default is not cv.UNDEFINED:
            schema[cv.Optional(key, default=default)] = validator

    result = _BASE_SCHEMAS[type_].extend(schema)
    if default_restore_mode is not cv.UNDEFINED:
        result.add_extra(_apply_default_restore_mode(default_restore_mode))
    return result


CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY = "color_temperature_priority"
CONSTANT_BRIGHTNESS_MODES = {
    False: ConstantBrightness.CONSTANT_BRIGHTNESS_DISABLED,
    True: ConstantBrightness.CONSTANT_BRIGHTNESS_ENABLED,
    CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY: ConstantBrightness.CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY,
}
# constant_brightness of the cwww and rgbww platforms: a boolean or color_temperature_priority
validate_constant_brightness = cv.All(
    cv.Any(
        cv.boolean,
        cv.one_of(CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY, lower=True),
    ),
    # Always passes; lists all three values for the schema dumper, which keeps one Any branch
    cv.one_of(*CONSTANT_BRIGHTNESS_MODES),
)

CONF_COLD_TO_WARM_RATIO = "cold_to_warm_ratio"


def _normalised_relative_brightness(config: ConfigType) -> tuple[float, float] | None:
    """Return the channels' light at full output with the stronger at 1.0, or None for a ratio of 1."""
    ratio = config[CONF_COLD_TO_WARM_RATIO]
    if ratio == 1.0:
        return None
    # Only the ratio matters; normalising keeps the device's values within 1 / 100 .. 1
    return min(ratio, 1.0), min(1.0 / ratio, 1.0)


# The constant_brightness keys shared by the cwww and rgbww platforms
CONSTANT_BRIGHTNESS_SCHEMA = cv.Schema(
    {
        cv.Optional(
            CONF_CONSTANT_BRIGHTNESS, default=False
        ): validate_constant_brightness,
        # The range bounds the ratio and rejects NaN and infinity
        cv.Optional(CONF_COLD_TO_WARM_RATIO, default=1.0): cv.float_range(
            min=0.01, max=100.0
        ),
    }
)


def constant_brightness_to_code(var: MockObj, config: ConfigType) -> None:
    mode = config[CONF_CONSTANT_BRIGHTNESS]
    if mode == CONSTANT_BRIGHTNESS_COLOR_TEMPERATURE_PRIORITY:
        cg.add_define("USE_LIGHT_COLOR_TEMPERATURE_PRIORITY")
    cg.add(var.set_constant_brightness(CONSTANT_BRIGHTNESS_MODES[mode]))
    if (relative := _normalised_relative_brightness(config)) is not None:
        cg.add_define("USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS")
        cg.add(var.set_white_relative_brightness(*relative))


def _deprecated_schema_constant(
    schema: cv.Schema, type_: LightType | None
) -> cv.Schema:
    """A copy of `schema` that warns when a platform builds on it instead of light_schema()."""
    name = f"{type_.name}_LIGHT_SCHEMA" if type_ is not None else "LIGHT_SCHEMA"
    light_type = type_.name if type_ is not None else "<type>"

    def validator(config: ConfigType) -> ConfigType:
        _LOGGER.warning(
            "Using `light.%s` is deprecated and will be removed in ESPHome 2027.7.0. "
            "Please use `light.light_schema(<class>, type_=light.LightType.%s)` instead, see "
            "https://developers.esphome.io/architecture/components/light/#configuration-schema. "
            "If you are seeing this, report an issue to the external_component author and ask them to update it.",
            name,
            light_type,
        )
        return config

    result = schema.extend({})
    result.add_extra(validator)
    return result


# Deprecated in 2027.1.0, to be removed in 2027.7.0
LIGHT_SCHEMA = _deprecated_schema_constant(_LIGHT_SCHEMA, None)
BINARY_LIGHT_SCHEMA = _deprecated_schema_constant(
    _BINARY_LIGHT_SCHEMA, LightType.BINARY
)
BRIGHTNESS_ONLY_LIGHT_SCHEMA = _deprecated_schema_constant(
    _BRIGHTNESS_ONLY_LIGHT_SCHEMA, LightType.BRIGHTNESS_ONLY
)
RGB_LIGHT_SCHEMA = _deprecated_schema_constant(_RGB_LIGHT_SCHEMA, LightType.RGB)
ADDRESSABLE_LIGHT_SCHEMA = _deprecated_schema_constant(
    _ADDRESSABLE_LIGHT_SCHEMA, LightType.ADDRESSABLE
)


def validate_color_temperature_channels(value):
    if (
        CONF_COLD_WHITE_COLOR_TEMPERATURE in value
        and CONF_WARM_WHITE_COLOR_TEMPERATURE in value
        and value[CONF_COLD_WHITE_COLOR_TEMPERATURE]
        >= value[CONF_WARM_WHITE_COLOR_TEMPERATURE]
    ):
        raise cv.Invalid(
            "Color temperature of the cold white channel must be colder than that of the warm white channel.",
            path=[CONF_COLD_WHITE_COLOR_TEMPERATURE],
        )
    return value


def _effects_table(effects: list[MockObj]) -> MockObj:
    """Emit the flash table of a light's effect pointers; each must be a static address."""
    return cg.shared_progmem_array(
        "light_effects",
        LightEffect.operator("ptr"),
        cg.ArrayInitializer(*effects),
        share=False,
        constexpr=False,
    )


def _register_callbacks(
    light_var: MockObj, light_id: ID, method: str, suffix: str, callbacks: list[MockObj]
) -> None:
    """Register the callbacks as one: alone, or called in order from a generated function."""
    if not callbacks:
        return
    callback = callbacks[0]
    if len(callbacks) > 1:
        callback = auto.apply_static_function(
            light_id,
            cg.void,
            [],
            [cg.statement(MockObj(cb)()) for cb in callbacks],
            suffix=suffix,
        )
    cg.add(getattr(light_var, method)(callback))


async def _light_triggers_to_code(
    light_var: MockObj, light_id: ID, config: ConfigType
) -> None:
    """Build on_turn_on, on_turn_off and on_state as callbacks on the light's two callback lists.

    Built in that order, as the Trigger objects were, so a lambda can name an automation built
    before it. Each on_turn_on keeps the state it last saw in a static of its own.
    """
    light = auto.parent_ref(light_var)
    on_turn_on: list[MockObj] = []
    for index, conf in enumerate(config.get(CONF_ON_TURN_ON, [])):
        last_id = cg.unique_global_id(f"{light_var}_on_turn_on_{index}_last", cg.bool_)
        last = MockObj(last_id)
        CORE.register_variable(last_id, last)
        cg.add_global(VariableDeclarationExpression(cg.bool_, "", last, static=True))
        when = light_ns.update_turned_on(last, light.remote_values.is_on())
        on_turn_on.append(
            await auto.build_trigger_callback([], conf, [], when=str(when))
        )
    on_turn_off = [
        await auto.build_trigger_callback(
            [],
            conf,
            [],
            when="!{parent}->current_values.is_on()",
            parent=light_var,
        )
        for conf in config.get(CONF_ON_TURN_OFF, [])
    ]
    on_state = [
        await auto.build_trigger_callback([], conf, [])
        for conf in config.get(CONF_ON_STATE, [])
    ]
    _register_callbacks(
        light_var,
        light_id,
        "add_remote_values_callback",
        "remote_values",
        on_turn_on + on_state,
    )
    _register_callbacks(
        light_var,
        light_id,
        "add_target_state_reached_callback",
        "target_state_reached",
        on_turn_off,
    )


@setup_entity("light")
async def setup_light_core_(light_var, config, output_var):
    # All 8 legacy restore_mode values, and the restore_state key, are just different
    # ways to build the same state callback and save_enabled flag that LightState's
    # runtime actually understands.
    initial_state_config = config.get(CONF_INITIAL_STATE)
    initial_statements = await _initial_state_statements(
        initial_state_config, _initial_effect_index(config)
    )
    if config[CONF_RESUME_EFFECT]:
        cg.add_define("USE_LIGHT_RESUME_EFFECT")
        cg.add(light_var.set_resume_effect(True))
    if config[CONF_WRITE_ON_SETUP]:
        cg.add_define("USE_LIGHT_WRITE_ON_SETUP")
        cg.add(light_var.set_write_on_setup(True))

    restore_mode = config.get(CONF_RESTORE_MODE)
    restore_state_config = config.get(CONF_RESTORE_STATE)
    if restore_state_config == RESTORE_STATE_NONE:
        # restore_state: none is explicit shorthand for "no restoring at all" --
        restore_state_config = None

    if restore_mode is not None:
        legacy = LEGACY_RESTORE_MODES[restore_mode]
        initial_statements.extend(
            _legacy_cold_boot_statements(legacy, initial_state_config)
        )
        restore_statements = _legacy_restore_statements(legacy)
        save_enabled = legacy.save_enabled
    elif restore_state_config is not None:
        restore_statements = await _restore_state_statements(
            restore_state_config, initial_state_config
        )
        save_enabled = True
    else:
        # Neither key configured: no persistence, and no cold-boot forcing either.
        restore_statements = []
        save_enabled = False

    if (
        lamb := await _build_state_lambda(
            initial_statements, restore_statements, save_enabled
        )
    ) is not None:
        cg.add(light_var.set_state_callback(lamb))
    if save_enabled:  # matches LightState::save_enabled_'s own default of false
        cg.add_define("USE_LIGHT_PREFERENCES")
        cg.add(light_var.set_save_enabled(save_enabled))

    if (
        default_transition_length := config.get(CONF_DEFAULT_TRANSITION_LENGTH)
    ) is not None:
        cg.add(light_var.set_default_transition_length(default_transition_length))
    # Skip the setter when the config matches the C++ initializer.
    if (
        flash_transition_length := config.get(CONF_FLASH_TRANSITION_LENGTH)
    ) is not None and flash_transition_length != cv.time_period(
        DEFAULT_FLASH_TRANSITION_LENGTH
    ):
        cg.add_define("USE_LIGHT_FLASH_TRANSITION_LENGTH")
        cg.add(light_var.set_flash_transition_length(flash_transition_length))
    # Setting an interval opts this light in and compiles the feature in
    if (interval := config.get(CONF_TRANSITION_STATE_PUBLISH_INTERVAL)) is not None:
        cg.add(light_var.set_transition_state_publish_interval(interval))
        cg.add_define("USE_LIGHT_TRANSITION_PUBLISH_INTERVAL")
    if (gamma_correct := config.get(CONF_GAMMA_CORRECT)) is not None:
        fwd_arr = _get_or_create_gamma_table(gamma_correct, config[CONF_GAMMA_TABLE_ID])
        cg.add(light_var.set_gamma_table(fwd_arr))
        cg.add_define("USE_LIGHT_GAMMA_LUT")
    effects = await cg.build_registry_list(
        EFFECTS_REGISTRY, config.get(CONF_EFFECTS, [])
    )
    if effects:
        cg.add_define("USE_LIGHT_EFFECTS")
        cg.add(light_var.add_effects(_effects_table(effects), len(effects)))

    await _light_triggers_to_code(light_var, config[CONF_ID], config)

    if (color_correct := config.get(CONF_COLOR_CORRECT)) is not None:
        cg.add(output_var.set_correction(*color_correct))

    await cg.add_variable(output_var.set_power_supply, config.get(CONF_POWER_SUPPLY))

    if (power_estimation := config.get(CONF_POWER_ESTIMATION)) is not None:
        cg.add_define("USE_LIGHT_POWER_ESTIMATION")
        cg.add(
            output_var.set_power_estimation(
                cg.static_buffer(config[CONF_OUTPUT_ID], PowerEstimation, 1),
                power_estimation[CONF_MA_PER_LED_RED],
                power_estimation[CONF_MA_PER_LED_GREEN],
                power_estimation[CONF_MA_PER_LED_BLUE],
                power_estimation[CONF_MA_PER_LED_WHITE],
                power_estimation[CONF_IDLE_MA_PER_LED],
            )
        )
        if (max_current_ma := power_estimation.get(CONF_MAX_CURRENT_MA)) is not None:
            cg.add(output_var.set_max_current_ma(max_current_ma))

    await entity_helpers.setup_entity_integrations(light_var, config)
    await lazy_load_setup("zigbee", "setup_light", light_var, config)


def _light_component_config(config: ConfigType) -> ConfigType:
    """An addressable light's output takes setup_priority from the same config, and must be set up first."""
    is_addressable = config[CONF_ID].type.inherits_from(AddressableLightState)
    if (priority := config.get(CONF_SETUP_PRIORITY)) is None or not is_addressable:
        return config
    # The same gap as the defaults, HARDWARE and HARDWARE - 1
    return {**config, CONF_SETUP_PRIORITY: priority - 1}


async def register_light(output_var, config):
    if _light_type(config) != LightType.BINARY:
        # Compiles in color modes and transitions; a build with only on/off lights leaves them out
        cg.add_define("USE_LIGHT_BRIGHTNESS")
    light_var = cg.new_Pvariable(config[CONF_ID], output_var)
    queue_entity_register("light", config)
    CORE.register_platform_component("light", light_var)
    await cg.register_component(light_var, _light_component_config(config))
    await setup_light_core_(light_var, config, output_var)


async def new_light(config, *args):
    output_var = cg.new_Pvariable(config[CONF_OUTPUT_ID], *args)
    await register_light(output_var, config)
    return output_var


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(light_ns.using)


# light_json_schema.cpp is only used by mqtt and web_server, which both
# auto load json; USE_JSON alone is too broad since other components load it.
FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {"light_json_schema.cpp": ("USE_MQTT", "USE_WEBSERVER")}
)
