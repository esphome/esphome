import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC, ICON_FLASH
from esphome.types import ConfigType

from . import CONF_FUSB302B_ID, FUSB302B, fusb302b_ns

DEPENDENCIES = ["fusb302b"]

CONF_CONTRACT = "contract"
CONF_SOURCE_CAPABILITIES: str = "source_capabilities"
CONF_CHARGER: str = "charger"
CONF_POWER_SHARING: str = "power_sharing"

SourceInfoTextSensor: cg.MockObjClass = fusb302b_ns.class_(
    "SourceInfoTextSensor", text_sensor.TextSensor
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_FUSB302B_ID): cv.use_id(FUSB302B),
        cv.Optional(CONF_CONTRACT): text_sensor.text_sensor_schema(
            icon=ICON_FLASH,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        **{
            cv.Optional(key): text_sensor.text_sensor_schema(
                SourceInfoTextSensor,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            )
            for key in (CONF_SOURCE_CAPABILITIES, CONF_CHARGER, CONF_POWER_SHARING)
        },
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_FUSB302B_ID])
    text_sensors = text_sensor.sub_text_sensors(config)
    await text_sensors(CONF_CONTRACT, hub.set_contract_text_sensor)
    for var, capacity in (
        (
            await text_sensors(
                CONF_SOURCE_CAPABILITIES, hub.set_source_capabilities_text_sensor
            ),
            255,
        ),
        (await text_sensors(CONF_CHARGER, hub.set_charger_text_sensor), 255),
        (await text_sensors(CONF_POWER_SHARING, hub.set_power_sharing_text_sensor), 16),
    ):
        if var is not None:
            cg.add_define("USE_FUSB302B_SOURCE_INFO")
            cg.add(var.reserve_state(capacity))
    if CONF_CHARGER in config:
        cg.add(hub.set_query_source_info(True))
