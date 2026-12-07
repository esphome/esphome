"""Test peripheral for the bluetooth_proxy 0x3e fallback (esphome#23518): refuses connections on command (accept
list filter, so the central sees 0x3e), several random static identities, an optional drop N ms after connect, and a
medium or large GATT table."""

import os

import esphome.codegen as cg
from esphome.components.nrf52.framework import (
    bluetooth_west_projects,
    include_west_project,
)
from esphome.components.zephyr import zephyr_add_prj_conf
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DOMAIN = "blref"
blref_ns = cg.esphome_ns.namespace("blref")
BlRef = blref_ns.class_("BlRef", cg.Component)
CONF_LARGE = "large"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BlRef),
        cv.Optional(CONF_LARGE, default=False): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    for project in bluetooth_west_projects():
        include_west_project(project)
    if config[CONF_LARGE]:
        cg.add_define("BLREF_LARGE")
    for k, v in (
        ("BT", True),
        ("BT_PERIPHERAL", True),
        ("BT_FILTER_ACCEPT_LIST", True),
        ("BT_ID_MAX", 6),
        ("BT_RX_STACK_SIZE", 2048),
        ("BT_GAP_AUTO_UPDATE_CONN_PARAMS", False),
        ("BT_DEVICE_NAME", "blref"),
        ("SYSTEM_WORKQUEUE_STACK_SIZE", 2048),
        ("BT_USER_PHY_UPDATE", True),
        ("BT_AUTO_PHY_UPDATE", os.environ.get("BLREF_PHY", "0") == "1"),
    ):
        zephyr_add_prj_conf(k, v)
