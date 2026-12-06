import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv
from esphome.const import CONF_FACTORY_RESET, ENTITY_CATEGORY_CONFIG, ICON_PULSE
from esphome.types import ConfigType

from . import CALIBRATION_DEFINE, CONF_LD2410S_ID, LD2410SComponent

DEPENDENCIES = ["ld2410s"]

CONF_AUTO_CALIBRATION = "auto_calibration"
CONF_HOLD_FACTOR = "hold_factor"
CONF_TRIGGER_FACTOR = "trigger_factor"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    cv.Optional(CONF_FACTORY_RESET): button.factory_reset_button_schema(
        button.ApplyButton
    ),
    # Thresholds become the highest energy seen during the scan plus these factors, in dB; the vendor's defaults
    # are 2 and 1. The scan time is the scan_time number.
    cv.Optional(CONF_AUTO_CALIBRATION): button.button_schema(
        button.ApplyButton,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon=ICON_PULSE,
    ).extend(
        {
            cv.Optional(CONF_TRIGGER_FACTOR, default=2): cv.int_range(min=0, max=10),
            cv.Optional(CONF_HOLD_FACTOR, default=1): cv.int_range(min=0, max=10),
        }
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    buttons = button.sub_buttons(config, parent=hub)
    if CONF_FACTORY_RESET in config:
        # The reset needs the firmware check and reads the parameters back
        cg.add_define("USE_LD2410S_FACTORY_RESET")
        cg.add_define("USE_LD2410S_PARAMETERS")
    await buttons(CONF_FACTORY_RESET, None, apply="factory_reset()")
    if (calibration := config.get(CONF_AUTO_CALIBRATION)) is not None:
        cg.add_define(CALIBRATION_DEFINE)
        cg.add_define("USE_LD2410S_CALIBRATION_START")
        cg.add_define("USE_LD2410S_PARAMETERS")
        cg.add(
            hub.set_calibration_factors(
                calibration[CONF_TRIGGER_FACTOR], calibration[CONF_HOLD_FACTOR]
            )
        )
    await buttons(CONF_AUTO_CALIBRATION, None, apply="start_calibration()")
