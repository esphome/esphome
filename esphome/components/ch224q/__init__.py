import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MAX_VOLTAGE
from esphome.core import CORE, ID
from esphome.types import ConfigType

CODEOWNERS = ["@anabolyc"]
DEPENDENCIES = ["i2c"]
DOMAIN = "ch224q"
MULTI_CONF = True

CONF_CH224Q_ID = "ch224q_id"

ch224q_ns = cg.esphome_ns.namespace("ch224q")
CH224QComponent = ch224q_ns.class_(
    "CH224QComponent", cg.PollingComponent, i2c.I2CDevice
)

# Fixed voltages in V; the position of each one is its code in the voltage control register
VOLTAGES = (5, 9, 12, 15, 20, 28)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CH224QComponent),
            cv.Optional(CONF_MAX_VOLTAGE, default="20V"): cv.All(
                cv.voltage, cv.one_of(*VOLTAGES, int=True)
            ),
        }
    )
    .extend(cv.polling_component_schema("1s"))
    .extend(i2c.i2c_device_schema(0x22))
)


def allowed_voltages(hub_id: ID) -> tuple[int, ...]:
    """Return the voltages that the hub's max_voltage allows, in register code order."""
    hub = next(conf for conf in CORE.config[DOMAIN] if conf[CONF_ID] == hub_id)
    return VOLTAGES[: VOLTAGES.index(hub[CONF_MAX_VOLTAGE]) + 1]


async def to_code(config: ConfigType) -> None:
    await i2c.new_i2c_component(config, VOLTAGES.index(config[CONF_MAX_VOLTAGE]))
