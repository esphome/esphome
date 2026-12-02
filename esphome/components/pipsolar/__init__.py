from collections.abc import Callable, Iterable

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_BATTERY_VOLTAGE, CONF_POWER, CONF_PROTOCOL
import esphome.final_validate as fv
from esphome.types import ConfigType

DEPENDENCIES = ["uart"]
CODEOWNERS = ["@andreashergert1984"]
AUTO_LOAD = ["binary_sensor", "text_sensor", "sensor", "switch", "output"]
DOMAIN = "pipsolar"
MULTI_CONF = True

CONF_PIPSOLAR_ID = "pipsolar_id"
CONF_STATE_OF_CHARGE = "state_of_charge"
CONF_CHARGING_VOLTAGE = "charging_voltage"
CONF_FLOAT_VOLTAGE = "float_voltage"
CONF_CUTOFF_VOLTAGE = "cutoff_voltage"
CONF_MAX_CHARGING_CURRENT = "max_charging_current"
CONF_MAX_DISCHARGING_CURRENT = "max_discharging_current"
CONF_STOP_CHARGING = "stop_charging"
CONF_STOP_DISCHARGING = "stop_discharging"
CONF_FORCE_CHARGING = "force_charging"
CONF_MAX_FEED_IN_POWER = "max_feed_in_power"

PROTOCOL_PI30 = "PI30"
PROTOCOL_PI17 = "PI17"

pipsolar_ns = cg.esphome_ns.namespace("pipsolar")
PipsolarComponent = pipsolar_ns.class_("Pipsolar", cg.Component)

PROTOCOLS = {
    PROTOCOL_PI30: pipsolar_ns.PROTOCOL_PI30,
    PROTOCOL_PI17: pipsolar_ns.PROTOCOL_PI17,
}

PIPSOLAR_COMPONENT_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_PIPSOLAR_ID): cv.use_id(PipsolarComponent),
    }
)


def validate_protocol(
    types: Iterable[str],
    *,
    pi17: Iterable[str] = (),
    shared: Iterable[str] = (),
) -> Callable[[ConfigType], None]:
    """Final validator for a platform: reject the entities the hub's protocol does not supply.

    `pi17` names the entities only PI17 supplies and `shared` the ones both do; the rest are PI30 only.
    """
    pi17, shared = frozenset(pi17), frozenset(shared)
    supported = {
        PROTOCOL_PI30: frozenset(types) - pi17,
        PROTOCOL_PI17: pi17 | shared,
    }

    def validator(config: ConfigType) -> None:
        protocol = fv.get_declaring_config(config[CONF_PIPSOLAR_ID])[CONF_PROTOCOL]
        for key in types:
            if key in config and key not in supported[protocol]:
                raise cv.Invalid(
                    f"'{key}' is not available with the {protocol} protocol",
                    path=[key],
                )

    return validator


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PipsolarComponent),
            cv.Optional(CONF_PROTOCOL, default=PROTOCOL_PI30): cv.enum(
                PROTOCOLS, upper=True
            ),
        }
    )
    .extend(cv.polling_component_schema("1s"))
    .extend(uart.UART_DEVICE_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    await uart.new_uart_component(config, config[CONF_PROTOCOL])


automation.register_apply_action(
    "pipsolar.set_bms_info",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(PipsolarComponent),
            cv.Required(CONF_BATTERY_VOLTAGE): cv.templatable(cv.voltage),
            cv.Required(CONF_STATE_OF_CHARGE): cv.templatable(
                cv.float_range(min=0, max=100)
            ),
            cv.Required(CONF_CHARGING_VOLTAGE): cv.templatable(cv.voltage),
            cv.Required(CONF_FLOAT_VOLTAGE): cv.templatable(cv.voltage),
            cv.Required(CONF_CUTOFF_VOLTAGE): cv.templatable(cv.voltage),
            cv.Required(CONF_MAX_CHARGING_CURRENT): cv.templatable(cv.current),
            cv.Required(CONF_MAX_DISCHARGING_CURRENT): cv.templatable(cv.current),
            cv.Optional(CONF_STOP_CHARGING, default=False): cv.templatable(cv.boolean),
            cv.Optional(CONF_STOP_DISCHARGING, default=False): cv.templatable(
                cv.boolean
            ),
            cv.Optional(CONF_FORCE_CHARGING, default=False): cv.templatable(cv.boolean),
        }
    ),
    automation.ApplyCall(
        "send_bms_info({}, {}, {}, {}, {}, {}, {}, {}, {}, {})",
        (
            (CONF_BATTERY_VOLTAGE, cg.float_),
            (CONF_STATE_OF_CHARGE, cg.float_),
            (CONF_CHARGING_VOLTAGE, cg.float_),
            (CONF_FLOAT_VOLTAGE, cg.float_),
            (CONF_CUTOFF_VOLTAGE, cg.float_),
            (CONF_MAX_CHARGING_CURRENT, cg.float_),
            (CONF_MAX_DISCHARGING_CURRENT, cg.float_),
            (CONF_STOP_CHARGING, cg.bool_),
            (CONF_STOP_DISCHARGING, cg.bool_),
            (CONF_FORCE_CHARGING, cg.bool_),
        ),
    ),
)

automation.register_apply_action(
    "pipsolar.set_energy_meter_info",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(PipsolarComponent),
            cv.Required(CONF_POWER): cv.templatable(cv.float_),
            cv.Required(CONF_MAX_FEED_IN_POWER): cv.templatable(cv.positive_float),
        }
    ),
    automation.ApplyCall(
        "send_energy_meter_info({}, {})",
        ((CONF_POWER, cg.float_), (CONF_MAX_FEED_IN_POWER, cg.float_)),
    ),
)
