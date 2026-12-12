from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_TYPE, DEVICE_CLASS_MOTION, ICON_VIBRATE
from esphome.types import ConfigType

from . import CONF_BMI270_ID, FEATURE_STATUS, FEATURE_STATUS_PUBLISHER, BMI270Component
from .motion import CONF_ANY_MOTION, CONF_NO_MOTION, CONF_SIGNIFICANT_MOTION, INTERRUPTS

AUTO_LOAD = ["bmi270"]

ICON_VIBRATE_OFF = "mdi:vibrate-off"


def _schema(icon: str) -> cv.Schema:
    return binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_MOTION, icon=icon
    ).extend({cv.GenerateID(CONF_BMI270_ID): cv.use_id(BMI270Component)})


CONFIG_SCHEMA = cv.typed_schema(
    {
        CONF_ANY_MOTION: _schema(ICON_VIBRATE),
        CONF_SIGNIFICANT_MOTION: _schema(ICON_VIBRATE),
        CONF_NO_MOTION: _schema(ICON_VIBRATE_OFF),
    }
)


async def to_code(config: ConfigType) -> None:
    var = await binary_sensor.new_binary_sensor(config)
    parent = await cg.get_variable(config[CONF_BMI270_ID])
    state = cg.RawExpression(
        f"({FEATURE_STATUS} & {INTERRUPTS[config[CONF_TYPE]]:#04x}) != 0"
    )
    FEATURE_STATUS_PUBLISHER.add(parent, parent_ref(var).publish_state(state))
