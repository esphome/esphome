import esphome.codegen as cg
from esphome.components import time as time_
from esphome.components.const import CONF_ROLE
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_UPDATE_INTERVAL
from esphome.core import CORE
from esphome.types import ConfigType

from .. import consume_endpoint
from ..const import CONF_CLUSTER_ID, CONF_ZIGBEE_ID, ZigbeeComponent, zigbee_ns
from ..endpoints_zephyr import endpoint_ids
from ..zigbee_ep_esp32 import add_clusters_to_first_ep, get_first_ep_num
from ..zigbee_esp32 import request_setup_slot
from ..zigbee_zephyr import (
    ZigbeeClusterDesc,
    add_zcl_device_handler,
    get_slot_index,
    zigbee_assign,
    zigbee_new_attr_list,
    zigbee_new_cluster_list,
    zigbee_new_variable,
    zigbee_register_ep,
)

DEPENDENCIES = ["zigbee"]

ZigbeeTime = zigbee_ns.class_("ZigbeeTime", time_.RealTimeClock)


def _validate_zigbee_time(config: ConfigType) -> ConfigType:
    if CORE.is_nrf52:
        return consume_endpoint(config)
    if CORE.is_esp32:
        cl = [
            {
                CONF_CLUSTER_ID: "TIME",
                CONF_ROLE: "CLIENT",
            },
            {
                CONF_CLUSTER_ID: "TIME",
                CONF_ROLE: "SERVER",
            },
        ]
        add_clusters_to_first_ep(cl)
    return config


CONFIG_SCHEMA = cv.All(
    time_.TIME_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(ZigbeeTime),
            cv.GenerateID(CONF_ZIGBEE_ID): cv.use_id(ZigbeeComponent),
            cv.SplitDefault(
                CONF_UPDATE_INTERVAL,
                nrf52="1s",
                esp32="15min",
            ): cv.poll_update_interval,  # override default from TIME_SCHEMA. Remove once nrf52 implementation is aligned.
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_zigbee_time,
)


async def to_code(config: ConfigType) -> None:
    if CORE.using_zephyr:
        CORE.add_job(_add_time_zephyr, config)
    if CORE.is_esp32:
        zb = await cg.get_variable(config[CONF_ZIGBEE_ID])
        var = await cg.new_component(config, zb, get_first_ep_num())
        await time_.register_time(var, config)
        request_setup_slot()
        cg.add(zb.add_setup_entity(var))


async def _add_time_zephyr(config: ConfigType) -> None:
    slot_index = get_slot_index()
    ep_id = endpoint_ids().allocate()

    # Create unique names for this sensor's variables based on slot index
    prefix = f"zigbee_ep{slot_index + 1}"
    attrs_name = f"{prefix}_time_attrs"
    attr_list_name = f"{prefix}_time_attrib_list"
    cluster_list_name = f"{prefix}_cluster_list"
    ep_name = f"{prefix}_ep"

    # Create the binary attributes structure
    time_attrs = zigbee_new_variable(attrs_name, "zb_zcl_time_attrs_t")
    zigbee_assign(time_attrs.time, cg.RawExpression("ZB_ZCL_TIME_TIME_INVALID_VALUE"))
    attr_list = zigbee_new_attr_list(
        attr_list_name,
        "ZB_ZCL_DECLARE_TIME_ATTR_LIST",
        str(time_attrs),
    )

    # Create cluster list and register endpoint
    cluster_list_name, clusters = zigbee_new_cluster_list(
        cluster_list_name,
        [
            ZigbeeClusterDesc("ZB_ZCL_CLUSTER_ID_TIME", attr_list),
            ZigbeeClusterDesc("ZB_ZCL_CLUSTER_ID_TIME"),
        ],
    )
    zigbee_register_ep(
        ep_name,
        cluster_list_name,
        0,
        clusters,
        slot_index,
        ep_id,
        "ZB_HA_CUSTOM_ATTR_DEVICE_ID",
    )

    # Create the ZigbeeTime component
    var = cg.new_Pvariable(config[CONF_ID])
    await time_.register_time(var, config)
    await cg.register_component(var, config)

    cg.add(var.set_endpoint(ep_id))
    cg.add(var.set_cluster_attributes(time_attrs))
    await cg.register_parented(var, config[CONF_ZIGBEE_ID])
    await add_zcl_device_handler(config, var, ep_id)
