import esphome.codegen as cg
from esphome.components import logger
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["logger"]

scheduler_log_reentry_component_ns = cg.esphome_ns.namespace(
    "scheduler_log_reentry_component"
)
SchedulerLogReentryComponent = scheduler_log_reentry_component_ns.class_(
    "SchedulerLogReentryComponent", cg.Component
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SchedulerLogReentryComponent),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    logger.request_log_listener()
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
