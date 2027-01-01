from esphome import automation
import esphome.codegen as cg
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_DEVICE_CLASS,
    CONF_ENTITY_CATEGORY,
    CONF_FILTERS,
    CONF_FROM,
    CONF_ICON,
    CONF_ID,
    CONF_MQTT_ID,
    CONF_ON_RAW_VALUE,
    CONF_ON_VALUE,
    CONF_STATE,
    CONF_TIMEOUT,
    CONF_TO,
    CONF_VALUE,
    DEVICE_CLASS_DATE,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_TIMESTAMP,
)
from esphome.core import CORE, ID, CoroPriority, coroutine_with_priority, entity_helpers
from esphome.core.entity_helpers import (
    FollowEntity,
    SubEntities,
    entity_duplicate_validator,
    mqtt_component_class,
    queue_entity_register,
    setup_device_class,
    setup_entity,
)
from esphome.cpp_generator import (
    AssignmentExpression,
    HexIntLiteral,
    MockObj,
    MockObjClass,
    VariableDeclarationExpression,
)
from esphome.types import ConfigType
from esphome.util import Registry

DEVICE_CLASSES = [
    DEVICE_CLASS_DATE,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_TIMESTAMP,
]


DOMAIN = "text_sensor"
IS_PLATFORM_COMPONENT = True

text_sensor_ns = cg.esphome_ns.namespace("text_sensor")
TextSensor = text_sensor_ns.class_("TextSensor", cg.EntityBase)
TextSensorPtr = TextSensor.operator("ptr")

FILTER_REGISTRY = Registry()
validate_filters = cv.validate_registry("filter", FILTER_REGISTRY)

# Filters
Filter = text_sensor_ns.class_("Filter")
ToUpperFilter = text_sensor_ns.class_("ToUpperFilter", Filter)
ToLowerFilter = text_sensor_ns.class_("ToLowerFilter", Filter)
AppendFilter = text_sensor_ns.class_("AppendFilter", Filter)
PrependFilter = text_sensor_ns.class_("PrependFilter", Filter)
SubstituteFilter = text_sensor_ns.class_("SubstituteFilter", Filter)
MapFilter = text_sensor_ns.class_("MapFilter", Filter)
ThrottleFilter = text_sensor_ns.class_("ThrottleFilter", Filter)
ThrottleWithPriorityFilter = text_sensor_ns.class_(
    "ThrottleWithPriorityFilter", ThrottleFilter
)
TimeoutFilterBase = text_sensor_ns.class_("TimeoutFilterBase", Filter, cg.Component)
TimeoutFilterLast = text_sensor_ns.class_("TimeoutFilterLast", TimeoutFilterBase)
TimeoutFilterConfigured = text_sensor_ns.class_(
    "TimeoutFilterConfigured", TimeoutFilterBase
)
TimeoutThrottleFilter = text_sensor_ns.class_(
    "TimeoutThrottleFilter", TimeoutFilterLast
)
Substitution = text_sensor_ns.struct("Substitution")
ApplyFilter = text_sensor_ns.class_("ApplyFilter", Filter)
# The value is modified in place; returning false stops the chain
APPLY_FILTER = automation.ApplyFilterDomain(
    FILTER_REGISTRY, ApplyFilter, cg.bool_, ((cg.std_string.operator("ref"), "x"),)
)


@FILTER_REGISTRY.register("lambda", ApplyFilter, cv.returning_lambda)
async def lambda_filter_to_code(config, filter_id):
    lambda_ = await cg.process_lambda(
        config, [(cg.std_string, "x")], return_type=cg.optional.template(cg.std_string)
    )
    # The value is replaced by the result or dropped, so it is moved into the lambda
    return APPLY_FILTER.new(
        filter_id,
        [
            f"return text_sensor::apply_lambda_filter_result(x, {lambda_}(std::move(x)));"
        ],
    )


@FILTER_REGISTRY.register("to_upper", ToUpperFilter, {})
async def to_upper_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id)


@FILTER_REGISTRY.register("to_lower", ToLowerFilter, {})
async def to_lower_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id)


@FILTER_REGISTRY.register("append", AppendFilter, cv.string)
async def append_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id, config)


@FILTER_REGISTRY.register("prepend", PrependFilter, cv.string)
async def prepend_filter_to_code(config, filter_id):
    return cg.new_Pvariable(filter_id, config)


def validate_mapping(value):
    if not isinstance(value, dict):
        value = cv.string(value)
        if "->" not in value:
            raise cv.Invalid("Mapping must contain '->'")
        a, b = value.split("->", 1)
        value = {CONF_FROM: a.strip(), CONF_TO: b.strip()}

    return cv.Schema(
        {cv.Required(CONF_FROM): cv.string, cv.Required(CONF_TO): cv.string}
    )(value)


def validate_substitute_mapping(value):
    """Reject an empty search. It matches at every index and the loop never ends."""
    validated = validate_mapping(value)
    if validated[CONF_FROM] == "":
        raise cv.Invalid(
            "Substitute 'from' cannot be empty. An empty search matches between every "
            "character and the filter never finishes."
        )
    return validated


def _substitution_table(config: list[ConfigType]) -> MockObj:
    """Shared PROGMEM Substitution table, ended by an empty pair so filters store no count."""
    pairs = [
        cg.StructInitializer(
            Substitution, ("from", conf[CONF_FROM]), ("to", conf[CONF_TO])
        )
        for conf in config
    ]
    end = cg.RawExpression("nullptr")
    pairs.append(cg.StructInitializer(Substitution, ("from", end), ("to", end)))
    return cg.shared_progmem_array(
        "text_sensor_substitutions", Substitution, cg.ArrayInitializer(*pairs)
    )


@FILTER_REGISTRY.register(
    "substitute", SubstituteFilter, cv.ensure_list(validate_substitute_mapping)
)
@FILTER_REGISTRY.register("map", MapFilter, cv.ensure_list(validate_mapping))
async def substitution_filter_to_code(
    config: list[ConfigType], filter_id: ID
) -> MockObj:
    return cg.new_Pvariable(filter_id, _substitution_table(config))


@FILTER_REGISTRY.register(
    "throttle", ThrottleFilter, cv.positive_time_period_milliseconds
)
async def throttle_filter_to_code(config: ConfigType, filter_id: ID) -> MockObj:
    return cg.new_Pvariable(filter_id, config)


THROTTLE_WITH_PRIORITY_SCHEMA = cv.maybe_simple_value(
    {
        cv.Required(CONF_TIMEOUT): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_VALUE, default=[]): cv.ensure_list(cv.string),
    },
    key=CONF_TIMEOUT,
)


@FILTER_REGISTRY.register(
    "throttle_with_priority", ThrottleWithPriorityFilter, THROTTLE_WITH_PRIORITY_SCHEMA
)
async def throttle_with_priority_filter_to_code(
    config: ConfigType, filter_id: ID
) -> MockObj:
    if not (values := config[CONF_VALUE]):
        filter_id = filter_id.copy()
        filter_id.type = ThrottleFilter
        return cg.new_Pvariable(filter_id, config[CONF_TIMEOUT])
    return cg.new_Pvariable(filter_id, config[CONF_TIMEOUT], _priority_table(values))


def _priority_table(values: list[str]) -> MockObj:
    """Shared PROGMEM list of priority texts, ended by nullptr; nullptr without any."""
    if not values:
        return cg.nullptr
    return cg.shared_progmem_array(
        "text_sensor_priorities",
        cg.const_char_ptr,
        cg.ArrayInitializer(*values, cg.nullptr),
    )


def timeout_throttle_filters(priority: str, period_ms: int = 1000) -> list[ConfigType]:
    """Default filters for a text entity: resend the last value after a pause, at most one value a period,
    `priority` at once. Built as one filter, like sensor.TIMEOUT_THROTTLE_FILTERS."""
    period = cv.TimePeriod(milliseconds=period_ms)
    return [
        {"timeout": {CONF_TIMEOUT: period, CONF_VALUE: "last"}},
        {"throttle_with_priority": {CONF_TIMEOUT: period, CONF_VALUE: [priority]}},
    ]


TIMEOUT_SCHEMA = cv.maybe_simple_value(
    {
        cv.Required(CONF_TIMEOUT): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_VALUE, default="last"): cv.string,
    },
    key=CONF_TIMEOUT,
)


@FILTER_REGISTRY.register("timeout", TimeoutFilterBase, TIMEOUT_SCHEMA)
async def timeout_filter_to_code(config: ConfigType, filter_id: ID) -> MockObj:
    filter_id = filter_id.copy()
    args = [config[CONF_TIMEOUT]]
    # "last" is a keyword, so a timeout cannot send that literal text
    if (value := config[CONF_VALUE]) == "last":
        filter_id.type = TimeoutFilterLast
    else:
        filter_id.type = TimeoutFilterConfigured
        args.append(value)
    var = cg.new_Pvariable(filter_id, *args)
    await cg.register_component(var, {})
    return var


validate_device_class = cv.one_of(*DEVICE_CLASSES, lower=True, space="_")

_TEXT_SENSOR_SCHEMA = (
    cv.ENTITY_BASE_SCHEMA.extend(entity_helpers.WEBSERVER_SORTING_SCHEMA)
    .extend(cv.MQTT_COMPONENT_SCHEMA)
    .extend(
        {
            cv.OnlyWith(CONF_MQTT_ID, "mqtt"): cv.declare_id(
                mqtt_component_class("MQTTTextSensor")
            ),
            cv.GenerateID(): cv.declare_id(TextSensor),
            cv.Optional(
                CONF_DEVICE_CLASS, visibility=cv.Visibility.ADVANCED
            ): validate_device_class,
            cv.Optional(
                CONF_FILTERS, visibility=cv.Visibility.ADVANCED
            ): validate_filters,
            cv.Optional(CONF_ON_VALUE): automation.validate_automation({}),
            cv.Optional(CONF_ON_RAW_VALUE): automation.validate_automation({}),
        }
    )
)


_TEXT_SENSOR_SCHEMA.add_extra(entity_duplicate_validator("text_sensor"))


def text_sensor_schema(
    class_: MockObjClass = cv.UNDEFINED,
    *,
    device_class: str = cv.UNDEFINED,
    entity_category: str = cv.UNDEFINED,
    icon: str = cv.UNDEFINED,
    filters: list = cv.UNDEFINED,
) -> cv.Schema:
    schema = {}

    if class_ is not cv.UNDEFINED:
        schema[cv.GenerateID()] = cv.declare_id(class_)

    for key, default, validator in [
        (CONF_ICON, icon, cv.icon),
        (CONF_DEVICE_CLASS, device_class, validate_device_class),
        (CONF_ENTITY_CATEGORY, entity_category, cv.entity_category),
        (CONF_FILTERS, filters, validate_filters),
    ]:
        if default is not cv.UNDEFINED:
            schema[cv.Optional(key, default=default)] = validator

    return _TEXT_SENSOR_SCHEMA.extend(schema)


async def build_filters(config):
    return await cg.build_registry_list(FILTER_REGISTRY, config)


def _timeout_throttle_pair(first: ConfigType, second: ConfigType) -> tuple | None:
    """Period and priority texts of a `timeout` (value `last`) directly followed by a
    `throttle_with_priority` with the same period, or None."""
    if (timeout := first.get(CONF_TIMEOUT)) is None or (
        throttle := second.get("throttle_with_priority")
    ) is None:
        return None
    if timeout[CONF_VALUE] != "last" or timeout[CONF_TIMEOUT] != throttle[CONF_TIMEOUT]:
        return None
    return timeout[CONF_TIMEOUT], throttle[CONF_VALUE]


def _timeout_throttle_merge(first: ConfigType, second: ConfigType) -> tuple | None:
    if (pair := _timeout_throttle_pair(first, second)) is None:
        return None
    period, values = pair
    return TimeoutThrottleFilter, [period, _priority_table(values)]


async def _build_chain_filters(config: list[ConfigType]) -> list:
    """Like build_filters, but merges a `timeout` + `throttle_with_priority` pair into one filter."""
    return await cg.build_registry_list_merged(
        FILTER_REGISTRY, config, _timeout_throttle_merge
    )


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_VALUE, "add_on_state_callback", [(cg.std_string, "x")]
    ),
    automation.CallbackAutomation(
        CONF_ON_RAW_VALUE, "add_on_raw_state_callback", [(cg.std_string, "x")]
    ),
)


@coroutine_with_priority(CoroPriority.AUTOMATION)
async def _build_text_sensor_automations(var, config):
    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)


@setup_entity("text_sensor")
async def setup_text_sensor_core_(var, config):
    setup_device_class(config)

    if config.get(CONF_FILTERS):  # must exist and not be empty
        cg.add_define("USE_TEXT_SENSOR_FILTER")
        filters = await _build_chain_filters(config[CONF_FILTERS])
        for filter_ in filters:
            cg.add(var.add_filter(filter_))

    CORE.add_job(_build_text_sensor_automations, var, config)

    await entity_helpers.setup_entity_integrations(var, config)


async def register_text_sensor(var, config):
    if not CORE.has_id(config[CONF_ID]):
        var = cg.Pvariable(config[CONF_ID], var)
    queue_entity_register("text_sensor", config)
    CORE.register_platform_component("text_sensor", var)
    await setup_text_sensor_core_(var, config)


async def new_text_sensor(config, *args):
    var = cg.new_Pvariable(config[CONF_ID], *args)
    await register_text_sensor(var, config)
    return var


def sub_text_sensors(
    config: ConfigType,
    *,
    parent: MockObj | ID | None = None,
    hub: MockObj | ID | None = None,
) -> SubEntities:
    """Return a SubEntities bound to new_text_sensor."""
    return SubEntities(new_text_sensor, config, parent, hub=hub, domain="text_sensor")


def add_table_on_change(
    function: cg.HubFunction,
    hub: MockObj,
    var: MockObj,
    values: MockObj,
    field: cg.RegisterField,
    *,
    table: MockObj,
    first: int = 0,
    fallback: int | None = None,
) -> None:
    """Publish string ``first + field`` of the PROGMEM_STRING_TABLE ``table`` on ``var``, on change.

    Adds two lines to ``function``, for example::

        static uint8_t esphome__tx__last = 0xFF;
        text_sensor::publish_table_on_change<Strings, 0x07, 5>(::tx, esphome__tx__last, (status[1] >> 4), 8);

    The last field value is one static byte per sensor; a ``Deduplicator<uint8_t>`` would take 3.
    """
    # The C++ sums first + field in a uint8_t index, so a sum past 255 would wrap round the fallback
    if first + field.mask > 0xFF:
        raise ValueError(
            f"add_table_on_change: first {first} + mask {field.mask:#x} is past the 255 string index"
        )
    last = MockObj(f"esphome__{var}__last")
    declaration = VariableDeclarationExpression(cg.uint8, "", last, static=True)
    function.add(
        hub, AssignmentExpression(None, None, declaration, HexIntLiteral(0xFF))
    )
    function.add(
        hub,
        text_sensor_ns.publish_table_on_change.template(
            table,
            HexIntLiteral(field.mask),
            table.LAST_INDEX if fallback is None else fallback,
        )(automation.parent_ref(var), last, field.shifted(values), first),
    )


# Makes a plain text sensor follow another text sensor: follow_text_sensor(entity, source)
follow_text_sensor = FollowEntity(
    "add_on_state_callback", ((cg.std_string_ref.operator("const"), "x"),), "x"
)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(text_sensor_ns.using)


automation.register_apply_condition(
    "text_sensor.state",
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(TextSensor),
            cv.Required(CONF_STATE): cv.templatable(cv.string_strict),
        }
    ),
    automation.ApplyCall("state == {}", ((CONF_STATE, cg.std_string),)),
)


FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {"filter.cpp": "USE_TEXT_SENSOR_FILTER"}
)
