import esphome.codegen as cg
from esphome.components import logger
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["logger"]

scheduler_debug_test_component_ns = cg.esphome_ns.namespace(
    "scheduler_debug_test_component"
)
SchedulerDebugTestComponent = scheduler_debug_test_component_ns.class_(
    "SchedulerDebugTestComponent", cg.Component
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SchedulerDebugTestComponent),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    logger.request_log_listener()
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
