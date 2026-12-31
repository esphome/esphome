from logging import getLogger
from typing import Any

from esphome import automation, core
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components.const import CONF_ON_STATE_CHANGE
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_DELAY,
    CONF_DEVICE_CLASS,
    CONF_ENTITY_CATEGORY,
    CONF_FILTERS,
    CONF_ICON,
    CONF_ID,
    CONF_INVALID_COOLDOWN,
    CONF_INVERTED,
    CONF_MAX_LENGTH,
    CONF_MIN_LENGTH,
    CONF_MQTT_ID,
    CONF_ON_CLICK,
    CONF_ON_DOUBLE_CLICK,
    CONF_ON_MULTI_CLICK,
    CONF_ON_PRESS,
    CONF_ON_RAW_VALUE,
    CONF_ON_RELEASE,
    CONF_ON_STATE,
    CONF_PUBLISH_INITIAL_STATE,
    CONF_STATE,
    CONF_TIMING,
    CONF_TRIGGER_ID,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_BATTERY_CHARGING,
    DEVICE_CLASS_CARBON_MONOXIDE,
    DEVICE_CLASS_COLD,
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_DOOR,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_GARAGE_DOOR,
    DEVICE_CLASS_GAS,
    DEVICE_CLASS_GLASS_BREAK,
    DEVICE_CLASS_HEAT,
    DEVICE_CLASS_LIGHT,
    DEVICE_CLASS_LOCK,
    DEVICE_CLASS_MOISTURE,
    DEVICE_CLASS_MOTION,
    DEVICE_CLASS_MOVING,
    DEVICE_CLASS_OCCUPANCY,
    DEVICE_CLASS_OPENING,
    DEVICE_CLASS_PLUG,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_PRESENCE,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_RUNNING,
    DEVICE_CLASS_SAFETY,
    DEVICE_CLASS_SMOKE,
    DEVICE_CLASS_SOUND,
    DEVICE_CLASS_TAMPER,
    DEVICE_CLASS_UPDATE,
    DEVICE_CLASS_VIBRATION,
    DEVICE_CLASS_WINDOW,
)
from esphome.core import CORE, ID, CoroPriority, coroutine_with_priority, entity_helpers
from esphome.core.entity_helpers import (
    SubEntities,
    entity_duplicate_validator,
    lazy_load_setup,
    lazy_load_validator,
    mqtt_component_class,
    queue_entity_register,
    setup_device_class,
    setup_entity,
)
from esphome.cpp_generator import MockObj, MockObjClass
from esphome.types import ConfigType
from esphome.util import Registry

CODEOWNERS = ["@esphome/core"]

NO_MAX_LENGTH = 4294967294  # Matches NO_MAX_LENGTH in automation.cpp
DEVICE_CLASSES = [
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_BATTERY_CHARGING,
    DEVICE_CLASS_CARBON_MONOXIDE,
    DEVICE_CLASS_COLD,
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_DOOR,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_GARAGE_DOOR,
    DEVICE_CLASS_GAS,
    DEVICE_CLASS_GLASS_BREAK,
    DEVICE_CLASS_HEAT,
    DEVICE_CLASS_LIGHT,
    DEVICE_CLASS_LOCK,
    DEVICE_CLASS_MOISTURE,
    DEVICE_CLASS_MOTION,
    DEVICE_CLASS_MOVING,
    DEVICE_CLASS_OCCUPANCY,
    DEVICE_CLASS_OPENING,
    DEVICE_CLASS_PLUG,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_PRESENCE,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_RUNNING,
    DEVICE_CLASS_SAFETY,
    DEVICE_CLASS_SMOKE,
    DEVICE_CLASS_SOUND,
    DEVICE_CLASS_TAMPER,
    DEVICE_CLASS_UPDATE,
    DEVICE_CLASS_VIBRATION,
    DEVICE_CLASS_WINDOW,
]
DOMAIN = "binary_sensor"

IS_PLATFORM_COMPONENT = True

CONF_TIME_OFF = "time_off"
CONF_TIME_ON = "time_on"
CONF_TRIGGER_ON_INITIAL_STATE = "trigger_on_initial_state"
CONF_PRESS_TRACKER_ID = "press_tracker_id"
CONF_ON_LONG_PRESS = "on_long_press"
CONF_ON_SHORT_CLICK = "on_short_click"

DEFAULT_DELAY = "1s"
DEFAULT_TIME_OFF = "100ms"
DEFAULT_TIME_ON = "900ms"


binary_sensor_ns = cg.esphome_ns.namespace("binary_sensor")
BinarySensor = binary_sensor_ns.class_("BinarySensor", cg.EntityBase)
BinarySensorInitiallyOff = binary_sensor_ns.class_(
    "BinarySensorInitiallyOff", BinarySensor
)
BinarySensorPtr = BinarySensor.operator("ptr")

# Triggers
ClickDetector = binary_sensor_ns.class_("ClickDetector")
DoubleClickDetector = binary_sensor_ns.class_("DoubleClickDetector")
PressTracker = binary_sensor_ns.class_("PressTracker", cg.Component)
LongPressAutomation = binary_sensor_ns.struct("LongPressAutomation")
MultiClickAutomation = binary_sensor_ns.struct("MultiClickAutomation")
MultiClickState = binary_sensor_ns.struct("MultiClickState")
MultiClickTriggerEvent = binary_sensor_ns.struct("MultiClickTriggerEvent")


# Filters
Filter = binary_sensor_ns.class_("Filter")
TimeoutFilter = binary_sensor_ns.class_("TimeoutFilter", Filter)
InvertFilter = binary_sensor_ns.class_("InvertFilter", Filter)
AutorepeatFilter = binary_sensor_ns.class_("AutorepeatFilter", Filter)
AutorepeatFilterTiming = binary_sensor_ns.struct("AutorepeatFilterTiming")
SettleFilter = binary_sensor_ns.class_("SettleFilter", Filter)

_LOGGER = getLogger(__name__)

FILTER_REGISTRY = Registry()
validate_filters = cv.validate_registry("filter", FILTER_REGISTRY)


def register_filter(name, filter_type, schema):
    return FILTER_REGISTRY.register(name, filter_type, schema)


ApplyFilter = binary_sensor_ns.class_("ApplyFilter", Filter)
APPLY_FILTER = automation.ApplyFilterDomain(
    FILTER_REGISTRY,
    ApplyFilter,
    cg.optional.template(cg.bool_),
    ((Filter.operator("ptr"), "filter"), (cg.bool_, "x")),
)


@register_filter("invert", InvertFilter, {})
async def invert_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id)


@register_filter(
    "timeout",
    TimeoutFilter,
    cv.templatable(cv.positive_time_period_milliseconds),
)
async def timeout_filter_to_code(config, filter_id):
    var = cg.new_Pvariable(filter_id)
    template_ = await cg.templatable(config, [], cg.uint32)
    cg.add(var.set_timeout_value(template_))
    return var


_DELAY = ((automation.WHOLE_CONFIG, cg.uint32),)
_DELAY_EITHER = automation.ApplyCall(
    "return binary_sensor::delay_output(filter, {}, x);", _DELAY
)
_DELAY_SCHEMA = cv.templatable(cv.positive_time_period_milliseconds)
_DELAY_ON_OFF_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TIME_ON): _DELAY_SCHEMA,
        cv.Required(CONF_TIME_OFF): _DELAY_SCHEMA,
    }
)
# The delay for the edge is picked in the generated code, so only that value is evaluated
_DELAY_ON_OFF = automation.ApplyCall(
    "return binary_sensor::delay_output(filter, x ? {} : {}, x);",
    ((CONF_TIME_ON, cg.uint32), (CONF_TIME_OFF, cg.uint32)),
)
# delayed_on and delayed_off: the delayed value waits, the other drops the pending output and passes
_PASS_AT_ONCE = "return binary_sensor::cancel_and_pass(filter, x);"
_DELAY_ON = automation.ApplyCall(
    "if (x) return binary_sensor::delay_output(filter, {}, x);", _DELAY
)
_DELAY_OFF = automation.ApplyCall(
    "if (!x) return binary_sensor::delay_output(filter, {}, x);", _DELAY
)


@register_filter(
    "delayed_on_off",
    ApplyFilter,
    cv.Any(
        _DELAY_SCHEMA,
        _DELAY_ON_OFF_SCHEMA,
        msg="'delayed_on_off' filter requires either a delay time to be used for both "
        "turn-on and turn-off delays, or two parameters 'time_on' and 'time_off' if "
        "different delay times are required.",
    ),
)
async def delayed_on_off_filter_to_code(config: Any, filter_id: ID) -> MockObj:
    if isinstance(config, core.Lambda):
        # One function per edge, so each keeps its own static state as before
        config = {CONF_TIME_ON: config, CONF_TIME_OFF: config}
    statement, schema = (
        (_DELAY_ON_OFF, _DELAY_ON_OFF_SCHEMA)
        if isinstance(config, dict)
        else (_DELAY_EITHER, _DELAY_SCHEMA)
    )
    return await APPLY_FILTER.build(
        "delayed_on_off", config, filter_id, statement, schema=schema
    )


APPLY_FILTER.register("delayed_on", _DELAY_SCHEMA, _DELAY_ON, _PASS_AT_ONCE)
APPLY_FILTER.register("delayed_off", _DELAY_SCHEMA, _DELAY_OFF, _PASS_AT_ONCE)


AUTOREPEAT_TIMING_SCHEMA = cv.Schema(
    {
        cv.Optional(
            CONF_DELAY, default=DEFAULT_DELAY
        ): cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_TIME_OFF, default=DEFAULT_TIME_OFF
        ): cv.positive_time_period_milliseconds,
        cv.Optional(
            CONF_TIME_ON, default=DEFAULT_TIME_ON
        ): cv.positive_time_period_milliseconds,
    }
)


@register_filter(
    "autorepeat",
    AutorepeatFilter,
    cv.All(cv.ensure_list(AUTOREPEAT_TIMING_SCHEMA), cv.Length(max=254)),
)
async def autorepeat_filter_to_code(config: list[ConfigType], filter_id: ID) -> MockObj:
    config = config or [AUTOREPEAT_TIMING_SCHEMA({})]
    timings = [
        cg.StructInitializer(
            AutorepeatFilterTiming,
            ("delay", conf[CONF_DELAY].total_milliseconds),
            ("time_off", conf[CONF_TIME_OFF].total_milliseconds),
            ("time_on", conf[CONF_TIME_ON].total_milliseconds),
        )
        for conf in config
    ]
    # A never-run delay ends the table, so the filter stores no count.
    timings.append(
        cg.StructInitializer(
            AutorepeatFilterTiming, ("delay", cg.RawExpression("SCHEDULER_DONT_RUN"))
        )
    )
    table = cg.shared_progmem_array(
        "binary_sensor_autorepeat_timings",
        AutorepeatFilterTiming,
        cg.ArrayInitializer(*timings),
    )
    return cg.new_Pvariable(filter_id, table)


@register_filter("lambda", ApplyFilter, cv.returning_lambda)
async def lambda_filter_to_code(config, filter_id):
    # The body is its own function of x, so it cannot see or clash with the filter parameter
    lambda_ = await cg.process_lambda(
        config, [(bool, "x")], return_type=APPLY_FILTER.return_type
    )
    fn = automation.apply_static_function(
        filter_id,
        APPLY_FILTER.return_type,
        [(cg.bool_, "x")],
        lambda_.body_lines,
        suffix="lambda",
    )
    return APPLY_FILTER.new(filter_id, [f"return {fn}(x);"])


@register_filter(
    "settle",
    SettleFilter,
    cv.templatable(cv.positive_time_period_milliseconds),
)
async def settle_filter_to_code(config, filter_id):
    var = cg.new_Pvariable(filter_id)
    template_ = await cg.templatable(config, [], cg.uint32)
    cg.add(var.set_delay(template_))
    return var


MULTI_CLICK_TIMING_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_STATE): cv.boolean,
        cv.Optional(CONF_MIN_LENGTH): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_MAX_LENGTH): cv.positive_time_period_milliseconds,
    }
)


def parse_multi_click_timing_str(value):
    if not isinstance(value, str):
        return value

    parts = value.lower().split(" ")
    if len(parts) != 5:
        raise cv.Invalid(
            f"Multi click timing grammar consists of exactly 5 words, not {len(parts)}"
        )
    try:
        state = cv.boolean(parts[0])
    except cv.Invalid:
        raise cv.Invalid(
            f"First word must either be ON or OFF, not {parts[0]}"
        ) from None

    if parts[1] != "for":
        raise cv.Invalid(f"Second word must be 'for', got {parts[1]}")

    if parts[2] == "at":
        if parts[3] == "least":
            key = CONF_MIN_LENGTH
        elif parts[3] == "most":
            key = CONF_MAX_LENGTH
        else:
            raise cv.Invalid(
                f"Third word after at must either be 'least' or 'most', got {parts[3]}"
            )
        try:
            length = cv.positive_time_period_milliseconds(parts[4])
        except cv.Invalid as err:
            raise cv.Invalid(
                f"Multi Click Grammar Parsing length failed: {err}"
            ) from err
        return {CONF_STATE: state, key: str(length)}

    if parts[3] != "to":
        raise cv.Invalid("Multi click grammar: 4th word must be 'to'")

    try:
        min_length = cv.positive_time_period_milliseconds(parts[2])
    except cv.Invalid as err:
        raise cv.Invalid(
            f"Multi Click Grammar Parsing minimum length failed: {err}"
        ) from err

    try:
        max_length = cv.positive_time_period_milliseconds(parts[4])
    except cv.Invalid as err:
        raise cv.Invalid(
            f"Multi Click Grammar Parsing maximum length failed: {err}"
        ) from err

    return {
        CONF_STATE: state,
        CONF_MIN_LENGTH: str(min_length),
        CONF_MAX_LENGTH: str(max_length),
    }


def validate_multi_click_timing(value):
    if not isinstance(value, list):
        raise cv.Invalid("Timing option must be a *list* of times!")
    timings = []
    state = None
    for i, v_ in enumerate(value):
        v_ = MULTI_CLICK_TIMING_SCHEMA(v_)
        min_length = v_.get(CONF_MIN_LENGTH)
        max_length = v_.get(CONF_MAX_LENGTH)
        if min_length is None and max_length is None:
            raise cv.Invalid("At least one of min_length and max_length is required!")
        if min_length is None and max_length is not None:
            min_length = core.TimePeriodMilliseconds(milliseconds=0)

        new_state = v_.get(CONF_STATE, not state)
        if new_state == state:
            raise cv.Invalid(
                f"Timings must have alternating state. Indices {i - 1} and {i} have the same state {state}"
            )
        if max_length is not None and max_length < min_length:
            raise cv.Invalid(
                f"Max length ({max_length}) must be larger than min length ({min_length})."
            )

        state = new_state
        tim = {
            CONF_STATE: new_state,
            CONF_MIN_LENGTH: min_length,
        }
        if max_length is not None:
            tim[CONF_MAX_LENGTH] = max_length
        timings.append(tim)
    return timings


validate_device_class = cv.one_of(*DEVICE_CLASSES, lower=True, space="_")


def validate_click_timing(value):
    for v in value:
        min_length = v.get(CONF_MIN_LENGTH)
        max_length = v.get(CONF_MAX_LENGTH)
        if max_length < min_length:
            raise cv.Invalid(
                f"Max length ({max_length}) must be larger than min length ({min_length})."
            )

    return value


def _click_automation_schema(detector: MockObjClass) -> cv.All:
    return cv.All(
        automation.validate_automation(
            {
                cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(detector),
                cv.Optional(
                    CONF_MIN_LENGTH, default="50ms"
                ): cv.positive_time_period_milliseconds,
                cv.Optional(
                    CONF_MAX_LENGTH, default="350ms"
                ): cv.positive_time_period_milliseconds,
            }
        ),
        validate_click_timing,
    )


def validate_publish_initial_state(value):
    value = cv.boolean(value)
    _LOGGER.warning(
        "The 'publish_initial_state' option has been replaced by 'trigger_on_initial_state' and will be removed in a future release"
    )
    return value


_BINARY_SENSOR_SCHEMA = (
    cv.ENTITY_BASE_SCHEMA.extend(entity_helpers.WEBSERVER_SORTING_SCHEMA)
    .extend(cv.MQTT_COMPONENT_SCHEMA)
    .extend(entity_helpers.ZIGBEE_BINARY_SENSOR_SCHEMA)
    .extend(
        {
            cv.GenerateID(): cv.declare_id(BinarySensor),
            cv.OnlyWith(CONF_MQTT_ID, "mqtt"): cv.declare_id(
                mqtt_component_class("MQTTBinarySensorComponent")
            ),
            cv.Exclusive(
                CONF_PUBLISH_INITIAL_STATE, CONF_TRIGGER_ON_INITIAL_STATE
            ): validate_publish_initial_state,
            cv.Exclusive(
                CONF_TRIGGER_ON_INITIAL_STATE, CONF_TRIGGER_ON_INITIAL_STATE
            ): cv.boolean,
            cv.Optional(
                CONF_DEVICE_CLASS, visibility=cv.Visibility.ADVANCED
            ): validate_device_class,
            cv.Optional(
                CONF_FILTERS, visibility=cv.Visibility.ADVANCED
            ): validate_filters,
            cv.Optional(CONF_ON_PRESS): automation.validate_automation({}),
            cv.Optional(CONF_ON_RELEASE): automation.validate_automation({}),
            cv.Optional(CONF_ON_CLICK): _click_automation_schema(ClickDetector),
            cv.Optional(CONF_ON_DOUBLE_CLICK): _click_automation_schema(
                DoubleClickDetector
            ),
            cv.Optional(CONF_ON_MULTI_CLICK): automation.validate_automation(
                {
                    cv.Required(CONF_TIMING): cv.All(
                        [parse_multi_click_timing_str],
                        validate_multi_click_timing,
                        cv.Length(min=1, max=255),
                    ),
                    cv.Optional(
                        CONF_INVALID_COOLDOWN,
                        default="1s",
                    ): cv.positive_time_period_milliseconds,
                }
            ),
            # Fires once the press has lasted min_length, while still held. One per sensor: a
            # second, longer one would always fire after the first, so they could not be exclusive
            cv.Optional(CONF_ON_LONG_PRESS): automation.validate_automation(
                {
                    cv.Optional(CONF_MIN_LENGTH, default="1s"): cv.All(
                        cv.positive_not_null_time_period,
                        cv.positive_time_period_milliseconds,
                    ),
                },
                single=True,
            ),
            # On release, only if on_long_press did not fire during that press.
            # Names match LVGL's on_long_press / on_short_click
            cv.Optional(CONF_ON_SHORT_CLICK): automation.validate_automation(
                {
                    cv.Optional(
                        CONF_MIN_LENGTH, default="50ms"
                    ): cv.positive_time_period_milliseconds,
                },
                single=True,
            ),
            cv.Optional(CONF_ON_STATE): automation.validate_automation({}),
            cv.Optional(CONF_ON_RAW_VALUE): automation.validate_automation({}),
            cv.Optional(CONF_ON_STATE_CHANGE): automation.validate_automation({}),
        }
    )
)


def _validate_short_click(config: ConfigType) -> ConfigType:
    """on_short_click fires only when no long press did, so it needs on_long_press."""
    if CONF_ON_SHORT_CLICK in config and CONF_ON_LONG_PRESS not in config:
        raise cv.Invalid(
            "on_short_click needs on_long_press, as it fires only when no long press did. "
            "For a press on its own, use on_click",
            path=[CONF_ON_SHORT_CLICK],
        )
    return config


def _declare_press_tracker(config: ConfigType) -> ConfigType:
    """Give a sensor with timed press triggers the id of its PressTracker, which register_component needs."""
    # `on_multi_click: []` is valid, and a tracker with nothing to run would be compiled out
    if config.get(CONF_ON_MULTI_CLICK) or CONF_ON_LONG_PRESS in config:
        config[CONF_PRESS_TRACKER_ID] = cv.declare_id(PressTracker)(None)
    return config


_BINARY_SENSOR_SCHEMA.add_extra(entity_duplicate_validator("binary_sensor"))
_BINARY_SENSOR_SCHEMA.add_extra(_validate_short_click)
_BINARY_SENSOR_SCHEMA.add_extra(_declare_press_tracker)
_BINARY_SENSOR_SCHEMA.add_extra(lazy_load_validator("zigbee", "validate_binary_sensor"))


def binary_sensor_schema(
    class_: MockObjClass = cv.UNDEFINED,
    *,
    icon: str = cv.UNDEFINED,
    entity_category: str = cv.UNDEFINED,
    device_class: str = cv.UNDEFINED,
    filters: list = cv.UNDEFINED,
) -> cv.Schema:
    schema = {}

    if class_ is not cv.UNDEFINED:
        # Not cv.optional
        schema[cv.GenerateID()] = cv.declare_id(class_)

    for key, default, validator in [
        (CONF_ICON, icon, cv.icon),
        (CONF_ENTITY_CATEGORY, entity_category, cv.entity_category),
        (CONF_DEVICE_CLASS, device_class, validate_device_class),
        (CONF_FILTERS, filters, validate_filters),
    ]:
        if default is not cv.UNDEFINED:
            schema[cv.Optional(key, default=default)] = validator

    return _BINARY_SENSOR_SCHEMA.extend(schema)


_CLICK_DETECTORS = (
    (CONF_ON_CLICK, ClickDetector),
    (CONF_ON_DOUBLE_CLICK, DoubleClickDetector),
)

STATE_LISTENERS = cg.EntityListeners(
    BinarySensor, "state_callbacks_", [(cg.bool_, "state")]
)
# Also run on the first state after boot and, without a value, when the state becomes unknown
_OPTIONAL_BOOL = cg.optional.template(cg.bool_)
FULL_STATE_LISTENERS = cg.EntityListeners(
    BinarySensor,
    "full_state_callbacks_",
    [(_OPTIONAL_BOOL, "previous"), (_OPTIONAL_BOOL, "state")],
)


# Run a call (built with parent_ref and STATE_LISTENERS.param("state")) or method=(obj, Class, "name")
# with the state on each state change, from flash
register_state_listener = STATE_LISTENERS.register


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_PRESS,
        STATE_LISTENERS,
        forwarder=automation.TriggerOnTrueForwarder,
    ),
    automation.CallbackAutomation(
        CONF_ON_RELEASE,
        STATE_LISTENERS,
        forwarder=automation.TriggerOnFalseForwarder,
    ),
    automation.CallbackAutomation(CONF_ON_STATE, STATE_LISTENERS, args=[(bool, "x")]),
    automation.CallbackAutomation(
        CONF_ON_RAW_VALUE, "add_on_raw_state_callback", [(bool, "x")]
    ),
    automation.CallbackAutomation(
        CONF_ON_STATE_CHANGE,
        "add_full_state_callback",
        [(cg.optional.template(bool), "x_previous"), (cg.optional.template(bool), "x")],
    ),
    *(
        automation.CallbackAutomation(
            conf_key,
            STATE_LISTENERS,
            params=[(bool, "state")],
            forward=[],
            when=automation.ApplyCall(
                "{}->check(state, {}, {})",
                (
                    (CONF_TRIGGER_ID, detector.operator("ptr")),
                    (CONF_MIN_LENGTH, cg.uint32),
                    (CONF_MAX_LENGTH, cg.uint32),
                ),
            ),
        )
        for conf_key, detector in _CLICK_DETECTORS
    ),
)


@coroutine_with_priority(CoroPriority.AUTOMATION)
async def _build_binary_sensor_automations(var, config):
    # The detectors must exist before the automations that name them are built
    if clicks := [c for key, _ in _CLICK_DETECTORS for c in config.get(key, ())]:
        cg.add_define("USE_BINARY_SENSOR_CLICK_TRIGGER")
    for conf in clicks:
        cg.new_Pvariable(conf[CONF_TRIGGER_ID])
    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)

    if config.get(CONF_ON_RAW_VALUE):
        cg.add_define("USE_BINARY_SENSOR_RAW_CALLBACK")
    if CONF_PRESS_TRACKER_ID in config:
        await _build_press_tracker(var, config)


async def _build_press_tracker(var: MockObj, config: ConfigType) -> None:
    """One PressTracker per sensor, for its on_multi_click, on_long_press and on_short_click."""
    sensor_id: ID = config[CONF_ID]
    tracker_id: ID = config[CONF_PRESS_TRACKER_ID]
    builds = []
    if multi_clicks := config.get(CONF_ON_MULTI_CLICK):
        cg.add_define("USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER")
        table, states, count = _multi_click_table(
            sensor_id, tracker_id, multi_clicks, builds
        )
        tracker = cg.new_Pvariable(tracker_id, var, table, states, count)
        register_state_listener(
            var, method=(tracker, PressTracker, "on_state"), follower=True
        )
    else:
        tracker = cg.new_Pvariable(tracker_id, var)
    if (long_conf := config.get(CONF_ON_LONG_PRESS)) is not None:
        cg.add_define("USE_BINARY_SENSOR_LONG_PRESS_TRIGGER")
        long_fire, build = automation.declare_automation_function([], long_conf)
        builds.append(build)
        short_fire, short_length = cg.nullptr, 0
        if (short_conf := config.get(CONF_ON_SHORT_CLICK)) is not None:
            short_fire, build = automation.declare_automation_function([], short_conf)
            builds.append(build)
            short_length = short_conf[CONF_MIN_LENGTH].total_milliseconds
        entry = cg.shared_progmem_array(
            f"{sensor_id.id}_long_press",
            LongPressAutomation,
            cg.ArrayInitializer(
                cg.StructInitializer(
                    LongPressAutomation,
                    ("long_press", long_fire),
                    ("short_click", short_fire),
                    (
                        "long_press_length",
                        long_conf[CONF_MIN_LENGTH].total_milliseconds,
                    ),
                    ("short_click_length", short_length),
                )
            ),
            share=False,
        )
        cg.add(tracker.set_long_press(entry))
    await cg.register_component(tracker, {})
    for build in builds:
        await build()


def _multi_click_table(
    sensor_id: ID, tracker_id: ID, multi_clicks: list[ConfigType], builds: list
) -> tuple[MockObj, MockObj, int]:
    """A PROGMEM entry and a state slot per on_multi_click automation."""
    entries = []
    for conf in multi_clicks:
        timings = [
            cg.StructInitializer(
                MultiClickTriggerEvent,
                ("state", tim[CONF_STATE]),
                ("min_length", tim[CONF_MIN_LENGTH]),
                ("max_length", tim.get(CONF_MAX_LENGTH, NO_MAX_LENGTH)),
            )
            for tim in conf[CONF_TIMING]
        ]
        timing = cg.shared_progmem_array(
            "multi_click_timing", MultiClickTriggerEvent, cg.ArrayInitializer(*timings)
        )
        fire, build = automation.declare_automation_function([], conf)
        builds.append(build)
        entries.append(
            cg.StructInitializer(
                MultiClickAutomation,
                ("timing", timing),
                ("fire", fire),
                ("invalid_cooldown", conf[CONF_INVALID_COOLDOWN].total_milliseconds),
                ("timing_count", len(timings)),
            )
        )
    count = len(entries)
    table = cg.shared_progmem_array(
        f"{sensor_id.id}_multi_clicks",
        MultiClickAutomation,
        cg.ArrayInitializer(*entries),
        share=False,
    )
    states = cg.static_buffer(tracker_id, MultiClickState, count)
    return table, states, count


@setup_entity("binary_sensor")
async def setup_binary_sensor_core_(var, config):
    setup_device_class(config)
    trigger = config.get(CONF_TRIGGER_ON_INITIAL_STATE, False) or config.get(
        CONF_PUBLISH_INITIAL_STATE, False
    )
    cg.add(var.set_trigger_on_initial_state(trigger))
    if inverted := config.get(CONF_INVERTED):
        cg.add(var.set_inverted(inverted))
    if filters_config := config.get(CONF_FILTERS):
        cg.add_define("USE_BINARY_SENSOR_FILTER")
        filters = await cg.build_registry_list(FILTER_REGISTRY, filters_config)
        for filter_ in filters:
            cg.add(var.add_filter(filter_))

    CORE.add_job(_build_binary_sensor_automations, var, config)

    if (
        mqtt_ := await entity_helpers.setup_entity_integrations(var, config)
    ) is not None:
        from esphome.components import mqtt

        mqtt.register_companion_listener(
            STATE_LISTENERS,
            var,
            mqtt_,
            mqtt.MQTTBinarySensorComponent,
            "on_binary_sensor_state",
        )

    await lazy_load_setup("zigbee", "setup_binary_sensor", var, config)


async def register_binary_sensor(var, config):
    if not CORE.has_id(config[CONF_ID]):
        var = cg.Pvariable(config[CONF_ID], var)
    queue_entity_register("binary_sensor", config)
    CORE.register_platform_component("binary_sensor", var)
    await setup_binary_sensor_core_(var, config)


async def new_binary_sensor(config, *args):
    var = cg.new_Pvariable(config[CONF_ID], *args)
    await register_binary_sensor(var, config)
    return var


def sub_binary_sensors(
    config: ConfigType,
    *,
    parent: MockObj | ID | None = None,
    hub: MockObj | ID | None = None,
) -> SubEntities:
    """Return a SubEntities bound to new_binary_sensor."""
    return SubEntities(
        new_binary_sensor, config, parent, hub=hub, domain="binary_sensor"
    )


BINARY_SENSOR_CONDITION_SCHEMA = maybe_simple_id(
    {
        cv.Required(CONF_ID): cv.use_id(BinarySensor),
    }
)


automation.register_apply_condition(
    "binary_sensor.is_on", BINARY_SENSOR_CONDITION_SCHEMA, "state"
)
automation.register_apply_condition(
    "binary_sensor.is_off", BINARY_SENSOR_CONDITION_SCHEMA, "state == false"
)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(binary_sensor_ns.using)


automation.register_apply_action(
    "binary_sensor.invalidate_state",
    cv.maybe_simple_value(
        {
            cv.Required(CONF_ID): cv.use_id(BinarySensor),
        },
        key=CONF_ID,
    ),
    automation.ApplyCall("invalidate_state()"),
)


# automation.cpp only implements the click/double_click/multi_click/long_press triggers
FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {
        "automation.cpp": (
            "USE_BINARY_SENSOR_CLICK_TRIGGER",
            "USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER",
            "USE_BINARY_SENSOR_LONG_PRESS_TRIGGER",
        ),
        "filter.cpp": "USE_BINARY_SENSOR_FILTER",
    }
)
