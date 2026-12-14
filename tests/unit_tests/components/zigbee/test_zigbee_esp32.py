"""Tests for the ESP32 Zigbee code generation helpers."""

import asyncio
from unittest.mock import Mock, patch

import pytest

from esphome.components.zigbee.const import CONF_REPORT, KEY_ZIGBEE
from esphome.components.zigbee.const_esp32 import (
    CONF_CLUSTERS,
    DEVICE_TYPE,
    KEY_ZIGBEE_EP,
    ROLE as CLUSTER_ROLE,
)
from esphome.components.zigbee.zigbee_ep_esp32 import (
    add_clusters_to_first_ep,
    add_ep,
    create_ep,
)
from esphome.components.zigbee.zigbee_esp32 import _add_zigbee_defines, register_report
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE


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

    with (
        patch.object(CORE, "data", {KEY_ZIGBEE: {KEY_ZIGBEE_EP: ep_dict}}),
        patch("esphome.components.zigbee.zigbee_esp32.cg.add_define") as add_define,
    ):
        asyncio.run(_add_zigbee_defines())

    assert {call.args[0] for call in add_define.call_args_list} == {
        "USE_ZB_DEVICE_DOOR_LOCK",
        "USE_ZB_CLUSTER_DOOR_LOCK",
    }


def test_add_zigbee_report_define_uses_report_count() -> None:
    with (
        patch.object(CORE, "data", {KEY_ZIGBEE: {}}),
        patch("esphome.components.zigbee.zigbee_esp32.cg.add") as add,
        patch("esphome.components.zigbee.zigbee_esp32.cg.add_define") as add_define,
    ):
        for _ in range(3):
            register_report({CONF_REPORT: "attribute"}, Mock())
        asyncio.run(_add_zigbee_defines())

    add_define.assert_called_once_with("ZIGBEE_MAX_REPORTS", 3)
    assert add.call_count == 3


def test_add_zigbee_report_define_is_not_emitted_without_reports() -> None:
    with (
        patch.object(CORE, "data", {KEY_ZIGBEE: {}}),
        patch("esphome.components.zigbee.zigbee_esp32.cg.add_define") as add_define,
    ):
        asyncio.run(_add_zigbee_defines())

    add_define.assert_not_called()


def test_numeric_standard_cluster_id_normalizes_before_endpoint_merge() -> None:
    named_cluster = {CONF_ID: "ON_OFF", CLUSTER_ROLE: "SERVER"}
    numeric_cluster = {CONF_ID: 0x0006, CLUSTER_ROLE: "SERVER"}

    with patch.object(CORE, "data", {}):
        add_ep({CONF_CLUSTERS: [named_cluster]}, None, None, merge_attributes=True)
        add_ep({CONF_CLUSTERS: [numeric_cluster]}, None, None, merge_attributes=True)
        create_ep(router=False)

        endpoints = CORE.data["zigbee"]["zigbee_ep"]

    assert len(endpoints) == 1
    assert endpoints[1][CONF_CLUSTERS] == [named_cluster]
    assert numeric_cluster[CONF_ID] == "ON_OFF"


def test_custom_numeric_cluster_id_is_preserved() -> None:
    custom_cluster = {CONF_ID: 0x8000, CLUSTER_ROLE: "SERVER"}

    with patch.object(CORE, "data", {}):
        add_ep({CONF_CLUSTERS: [custom_cluster]}, 1, None)

    assert custom_cluster[CONF_ID] == 0x8000


def test_add_clusters_to_first_ep_normalizes_before_duplicate_check() -> None:
    numeric_cluster = {CONF_ID: 0x0006, CLUSTER_ROLE: "SERVER"}

    with patch.object(CORE, "data", {}):
        add_clusters_to_first_ep([numeric_cluster])
        assert numeric_cluster[CONF_ID] == "ON_OFF"
        with pytest.raises(cv.Invalid, match="Only one cluster"):
            add_clusters_to_first_ep([{CONF_ID: "ON_OFF", CLUSTER_ROLE: "SERVER"}])


def test_unsupported_standard_numeric_cluster_id_is_rejected() -> None:
    with (
        patch.object(CORE, "data", {}),
        pytest.raises(cv.Invalid, match="Unsupported Zigbee cluster ID 0x000b"),
    ):
        add_ep({CONF_CLUSTERS: [{CONF_ID: 0x000B, CLUSTER_ROLE: "SERVER"}]}, 1, None)
