import esphome.codegen as cg
from esphome.components.esp32 import add_idf_sdkconfig_option, request_bluetooth
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

genisim_ns = cg.esphome_ns.namespace("genisim")
GeniSim = genisim_ns.class_("GeniSim", cg.Component)

CONFIG_SCHEMA = cv.Schema({cv.GenerateID(): cv.declare_id(GeniSim)}).extend(
    cv.COMPONENT_SCHEMA
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    request_bluetooth()
    add_idf_sdkconfig_option("CONFIG_BT_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_BLUEDROID_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_BLE_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_GATTS_ENABLE", True)
    add_idf_sdkconfig_option("CONFIG_BT_GATTC_ENABLE", False)
    add_idf_sdkconfig_option("CONFIG_BT_BLE_SMP_ENABLE", True)
    add_idf_sdkconfig_option("CONFIG_BT_BLE_42_FEATURES_SUPPORTED", True)
    add_idf_sdkconfig_option("CONFIG_BT_BLE_50_FEATURES_SUPPORTED", False)
