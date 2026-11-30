"""Tests for the ESP32 Zigbee code generation helpers."""

from unittest.mock import patch

from esphome.components.zigbee.const_esp32 import CONF_CLUSTERS, DEVICE_TYPE
from esphome.components.zigbee.zigbee_esp32 import add_zigbee_defines


def test_add_zigbee_defines() -> None:
    ep_dict = {
        1: {
            DEVICE_TYPE: "DOOR_LOCK",
            CONF_CLUSTERS: [
                {"id": "DOOR_LOCK"},
                {"id": "BASIC"},
                {"id": "IDENTIFY"},
            ],
        },
        2: {
            DEVICE_TYPE: "LEVEL_CONTROL_SWITCH",
            CONF_CLUSTERS: [{"id": "BASIC"}],
        },
    }

    with patch("esphome.components.zigbee.zigbee_esp32.cg.add_define") as add_define:
        add_zigbee_defines(ep_dict)

    assert {call.args[0] for call in add_define.call_args_list} == {
        "USE_ZB_DEVICE_DOOR_LOCK",
        "USE_ZB_CLUSTER_DOOR_LOCK",
    }
