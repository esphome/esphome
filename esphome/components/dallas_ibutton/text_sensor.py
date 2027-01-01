from esphome import automation
import esphome.codegen as cg
from esphome.components import one_wire, text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL
from esphome.types import ConfigType

DEPENDENCIES = ["one_wire"]

CONF_ID_FORMAT = "id_format"
CONF_ON_IBUTTON = "on_ibutton"
CONF_ON_IBUTTON_REMOVED = "on_ibutton_removed"
CONF_RESET_VALUE_AFTER = "reset_value_after"

dallas_ibutton_ns = cg.esphome_ns.namespace("dallas_ibutton")
DallasIbuttonComponent = dallas_ibutton_ns.class_(
    "DallasIbuttonComponent", text_sensor.TextSensor, cg.PollingComponent
)

IdFormat = dallas_ibutton_ns.enum("IdFormat", is_class=True)
ID_FORMATS = {
    "family_first": IdFormat.ID_FORMAT_FAMILY_FIRST,
    "crc_first": IdFormat.ID_FORMAT_CRC_FIRST,
    "serial_number": IdFormat.ID_FORMAT_SERIAL_NUMBER,
}

_AUTOMATION_LISTS = (
    automation.AutomationList(
        CONF_ON_IBUTTON, "DALLAS_IBUTTON_ON_IBUTTON_COUNT", [(cg.std_string, "x")]
    ),
    automation.AutomationList(
        CONF_ON_IBUTTON_REMOVED,
        "DALLAS_IBUTTON_ON_IBUTTON_REMOVED_COUNT",
        [(cg.std_string, "x")],
    ),
)


def _validate_reset_value_after(config: ConfigType) -> ConfigType:
    reset_ms = config[CONF_RESET_VALUE_AFTER].total_milliseconds
    if reset_ms <= config[CONF_UPDATE_INTERVAL].total_milliseconds:
        raise cv.Invalid(
            f"{CONF_RESET_VALUE_AFTER} must be longer than {CONF_UPDATE_INTERVAL}",
            path=[CONF_RESET_VALUE_AFTER],
        )
    return config


CONFIG_SCHEMA = cv.All(
    text_sensor.text_sensor_schema(DallasIbuttonComponent, icon="mdi:key")
    .extend(
        {
            cv.GenerateID(one_wire.CONF_ONE_WIRE_ID): cv.use_id(one_wire.OneWireBus),
            cv.Optional(CONF_ID_FORMAT, default="family_first"): cv.enum(
                ID_FORMATS, lower=True
            ),
            cv.Optional(
                CONF_RESET_VALUE_AFTER, default="3s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_ON_IBUTTON): automation.validate_automation(),
            cv.Optional(CONF_ON_IBUTTON_REMOVED): automation.validate_automation(),
        }
    )
    .extend(cv.polling_component_schema("1s")),
    _validate_reset_value_after,
)


async def to_code(config: ConfigType) -> None:
    bus = await cg.get_variable(config[one_wire.CONF_ONE_WIRE_ID])
    var = await text_sensor.new_text_sensor(
        config,
        bus,
        config[CONF_RESET_VALUE_AFTER].total_milliseconds,
        config[CONF_ID_FORMAT],
    )
    await cg.register_component(var, config)
    await automation.build_automation_lists(var, config, _AUTOMATION_LISTS)
