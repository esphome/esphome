import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_PIPSOLAR_ID, PIPSOLAR_COMPONENT_SCHEMA, validate_protocol

DEPENDENCIES = ["uart"]

CONF_DEVICE_MODE = "device_mode"
CONF_LAST_QPIGS = "last_qpigs"
CONF_LAST_QPIRI = "last_qpiri"
CONF_LAST_QMOD = "last_qmod"
CONF_LAST_QFLAG = "last_qflag"
CONF_LAST_QPIWS = "last_qpiws"
CONF_LAST_QT = "last_qt"
CONF_LAST_QMN = "last_qmn"
CONF_LAST_QET = "last_qet"
CONF_LAST_QLT = "last_qlt"
CONF_LAST_GS = "last_gs"
CONF_LAST_PS = "last_ps"
CONF_LAST_ET = "last_et"

PI17_TYPES = [CONF_LAST_GS, CONF_LAST_PS, CONF_LAST_ET]

TYPES = [
    CONF_DEVICE_MODE,
    CONF_LAST_QPIGS,
    CONF_LAST_QPIRI,
    CONF_LAST_QMOD,
    CONF_LAST_QFLAG,
    CONF_LAST_QPIWS,
    CONF_LAST_QT,
    CONF_LAST_QMN,
    CONF_LAST_QET,
    CONF_LAST_QLT,
    *PI17_TYPES,
]

CONFIG_SCHEMA = PIPSOLAR_COMPONENT_SCHEMA.extend(
    {cv.Optional(type): text_sensor.text_sensor_schema() for type in TYPES}
)

FINAL_VALIDATE_SCHEMA = validate_protocol(TYPES, pi17=PI17_TYPES)


async def to_code(config: ConfigType) -> None:
    paren = await cg.get_variable(config[CONF_PIPSOLAR_ID])

    for type in TYPES:
        if type in config:
            conf = config[type]
            var = await text_sensor.new_text_sensor(conf)
            cg.add(getattr(paren, f"set_{type}")(var))
