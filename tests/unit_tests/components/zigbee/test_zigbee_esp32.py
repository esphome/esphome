"""Tests for the ESP32 Zigbee code generation helpers."""

from unittest.mock import patch

import pytest

from esphome.components.const import CONF_DEVICE_TYPE, CONF_ROLE as CLUSTER_ROLE
from esphome.components.zigbee.const import (
    CONF_ACCESS,
    CONF_ATTRIBUTE_ID,
    CONF_ATTRIBUTES,
    CONF_CLUSTER_ID,
    CONF_CLUSTERS,
    CONF_REPORT,
)
from esphome.components.zigbee.zigbee_ep_esp32 import (
    add_clusters_to_first_ep,
    add_ep,
    create_ep,
)
from esphome.components.zigbee.zigbee_esp32 import (
    ESP32_ENDPOINT_SCHEMA,
    add_zigbee_defines,
)
import esphome.config_validation as cv
from esphome.const import CONF_TYPE, CONF_VALUE
from esphome.core import CORE


def test_add_zigbee_defines() -> None:
    ep_dict = {
        1: {
            CONF_DEVICE_TYPE: "DOOR_LOCK",
            CONF_CLUSTERS: [
                {CONF_CLUSTER_ID: "DOOR_LOCK"},
                {CONF_CLUSTER_ID: "BASIC"},
                {CONF_CLUSTER_ID: "IDENTIFY"},
            ],
        },
        2: {
            CONF_DEVICE_TYPE: "LEVEL_CONTROL_SWITCH",
            CONF_CLUSTERS: [{CONF_CLUSTER_ID: "BASIC"}],
        },
    }

    with patch("esphome.components.zigbee.zigbee_esp32.cg.add_define") as add_define:
        add_zigbee_defines(ep_dict)

    assert {call.args[0] for call in add_define.call_args_list} == {
        "USE_ZB_DEVICE_DOOR_LOCK",
        "USE_ZB_CLUSTER_DOOR_LOCK",
    }


def test_numeric_standard_cluster_id_normalizes_before_endpoint_merge() -> None:
    named_cluster = {CONF_CLUSTER_ID: "ON_OFF", CLUSTER_ROLE: "SERVER"}
    numeric_cluster = {CONF_CLUSTER_ID: 0x0006, CLUSTER_ROLE: "SERVER"}

    with patch.object(CORE, "data", {}):
        add_ep({CONF_CLUSTERS: [named_cluster]}, None, None, merge_attributes=True)
        add_ep({CONF_CLUSTERS: [numeric_cluster]}, None, None, merge_attributes=True)
        create_ep(router=False)

        endpoints = CORE.data["zigbee"]["zigbee_ep"]

    assert len(endpoints) == 1
    assert endpoints[1][CONF_CLUSTERS] == [named_cluster]
    assert numeric_cluster[CONF_CLUSTER_ID] == "ON_OFF"


def test_custom_numeric_cluster_id_is_preserved() -> None:
    custom_cluster = {CONF_CLUSTER_ID: 0xFC00, CLUSTER_ROLE: "SERVER"}

    with patch.object(CORE, "data", {}):
        add_ep({CONF_CLUSTERS: [custom_cluster]}, 1, None)

    assert custom_cluster[CONF_CLUSTER_ID] == 0xFC00


def test_add_clusters_to_first_ep_normalizes_before_duplicate_check() -> None:
    numeric_cluster = {CONF_CLUSTER_ID: 0x0006, CLUSTER_ROLE: "SERVER"}

    with patch.object(CORE, "data", {}):
        add_clusters_to_first_ep([numeric_cluster])
        assert numeric_cluster[CONF_CLUSTER_ID] == "ON_OFF"
        with pytest.raises(cv.Invalid, match="Only one cluster"):
            add_clusters_to_first_ep(
                [{CONF_CLUSTER_ID: "ON_OFF", CLUSTER_ROLE: "SERVER"}]
            )


def test_unsupported_standard_numeric_cluster_id_is_rejected() -> None:
    with (
        patch.object(CORE, "data", {}),
        pytest.raises(cv.Invalid, match="Unsupported Zigbee cluster ID 0x000b"),
    ):
        add_ep(
            {CONF_CLUSTERS: [{CONF_CLUSTER_ID: 0x000B, CLUSTER_ROLE: "SERVER"}]},
            1,
            None,
        )


def test_endpoint_schema_rejects_duplicate_normalized_clusters() -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {CONF_CLUSTER_ID: "ON_OFF", CLUSTER_ROLE: "SERVER"},
            {CONF_CLUSTER_ID: 6, CLUSTER_ROLE: "SERVER"},
        ],
    }

    with (
        patch.object(CORE, "data", {}),
        pytest.raises(
            cv.Invalid, match="Clusters ON_OFF\\(SERVER\\) defined more than once"
        ),
    ):
        ESP32_ENDPOINT_SCHEMA(endpoint)


def test_endpoint_schema_rejects_duplicate_attribute_ids() -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ON_OFF",
                CONF_ATTRIBUTES: [
                    {CONF_ATTRIBUTE_ID: 1, CONF_TYPE: "UINT8"},
                    {CONF_ATTRIBUTE_ID: 1, CONF_TYPE: "UINT8"},
                ],
            }
        ],
    }

    with (
        patch.object(CORE, "data", {}),
        pytest.raises(cv.Invalid, match="Attributes 1 defined more than once"),
    ):
        ESP32_ENDPOINT_SCHEMA(endpoint)


@pytest.mark.parametrize(
    ("attr_type", "value"),
    [("UINT8", 256), ("INT8", -129)],
)
def test_endpoint_schema_rejects_out_of_range_attribute_values(
    attr_type: str, value: int
) -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ON_OFF",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 1,
                        CONF_TYPE: attr_type,
                        CONF_VALUE: value,
                    }
                ],
            }
        ],
    }

    with patch.object(CORE, "data", {}), pytest.raises(cv.Invalid):
        ESP32_ENDPOINT_SCHEMA(endpoint)


def test_endpoint_schema_accepts_minimum_int8_attribute_value() -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ON_OFF",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 1,
                        CONF_TYPE: "INT8",
                        CONF_VALUE: -128,
                    }
                ],
            }
        ],
    }

    with patch.object(CORE, "data", {}):
        validated = ESP32_ENDPOINT_SCHEMA(endpoint)

    assert validated[CONF_CLUSTERS][0][CONF_ATTRIBUTES][0][CONF_VALUE] == -128


def test_endpoint_schema_rejects_string_over_utf8_byte_limit() -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ON_OFF",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 1,
                        CONF_TYPE: "STRING",
                        CONF_VALUE: "é" * 128,
                    }
                ],
            }
        ],
    }

    with patch.object(CORE, "data", {}), pytest.raises(cv.Invalid):
        ESP32_ENDPOINT_SCHEMA(endpoint)


def test_endpoint_schema_requires_access_for_custom_cluster_attributes() -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: 0xFC00,
                CONF_ATTRIBUTES: [{CONF_ATTRIBUTE_ID: 1, CONF_TYPE: "UINT8"}],
            }
        ],
    }

    with (
        patch.object(CORE, "data", {}),
        pytest.raises(cv.Invalid, match="requires 'access'"),
    ):
        ESP32_ENDPOINT_SCHEMA(endpoint)


def test_endpoint_schema_adds_report_bit_to_access() -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ON_OFF",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 1,
                        CONF_TYPE: "UINT8",
                        CONF_ACCESS: "READ_WRITE",
                        CONF_REPORT: "enable",
                    }
                ],
            }
        ],
    }

    with patch.object(CORE, "data", {}):
        validated = ESP32_ENDPOINT_SCHEMA(endpoint)

    assert validated[CONF_CLUSTERS][0][CONF_ATTRIBUTES][0][CONF_ACCESS] == 7


def test_endpoint_schema_rejects_report_without_access() -> None:
    endpoint = {
        "number": 1,
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ON_OFF",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 1,
                        CONF_TYPE: "UINT8",
                        CONF_REPORT: "enable",
                    }
                ],
            }
        ],
    }

    with (
        patch.object(CORE, "data", {}),
        pytest.raises(cv.Invalid, match="can only be used together with access"),
    ):
        ESP32_ENDPOINT_SCHEMA(endpoint)


def test_endpoint_schema_accepts_numeric_device_type() -> None:
    endpoint = {"number": 1, CONF_DEVICE_TYPE: 0xFFF0}

    with patch.object(CORE, "data", {}):
        validated = ESP32_ENDPOINT_SCHEMA(endpoint)

    assert validated[CONF_DEVICE_TYPE] == 0xFFF0
