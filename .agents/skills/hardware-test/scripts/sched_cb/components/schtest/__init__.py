import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DOMAIN = "schtest"
schtest_ns = cg.esphome_ns.namespace("schtest")
SchTest = schtest_ns.class_("SchTest", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SchTest),
        cv.Optional("soak_s", default=600): cv.positive_int,
        cv.Optional("soak_every", default=1): cv.int_range(min=1),
        cv.Optional("bench", default=True): cv.boolean,
        cv.Optional("rx", default=0): cv.positive_int,
        cv.Optional("start_ms", default=15000): cv.int_range(min=3000),
        cv.Optional("idle_loop_ms", default=0): cv.positive_int,
        cv.Optional("idle_mode", default=1): cv.int_range(min=1, max=2),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(
        var.set_params(
            config["soak_s"],
            config["soak_every"],
            config["bench"],
            config["rx"],
            config["start_ms"],
        )
    )
    if idle := config["idle_loop_ms"]:
        cg.add(var.set_idle(idle, config["idle_mode"]))
