import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

scheduler_concurrent_cancel_component_ns = cg.esphome_ns.namespace(
    "scheduler_concurrent_cancel_component"
)
SchedulerConcurrentCancelComponent = scheduler_concurrent_cancel_component_ns.class_(
    "SchedulerConcurrentCancelComponent", cg.Component
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SchedulerConcurrentCancelComponent),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
