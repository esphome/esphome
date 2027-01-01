"""Tests for the ESP32 Zigbee code generation helpers."""

from typing import Any
from unittest.mock import AsyncMock, Mock, patch

import pytest

from esphome.components.const import CONF_DEVICE_TYPE, CONF_ROLE as CLUSTER_ROLE
from esphome.components.light import LightType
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
    _initial_value,
    add_light,
    add_zigbee_defines,
    register_report,
)
import esphome.config_validation as cv
from esphome.const import CONF_NUMBER, CONF_TYPE, CONF_VALUE
from esphome.core import CORE
from esphome.cpp_generator import safe_exp
from esphome.cpp_helpers import get_slot_count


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


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("type_", "expected"),
    [
        (LightType.BINARY, set()),
        (LightType.BRIGHTNESS_ONLY, {"USE_ZB_CLUSTER_LEVEL"}),
        (LightType.RGB, {"USE_ZB_CLUSTER_LEVEL", "USE_ZB_CLUSTER_COLOR_CONTROL"}),
        (
            LightType.ADDRESSABLE,
            {"USE_ZB_CLUSTER_LEVEL", "USE_ZB_CLUSTER_COLOR_CONTROL"},
        ),
        (None, {"USE_ZB_CLUSTER_LEVEL", "USE_ZB_CLUSTER_COLOR_CONTROL"}),
    ],
)
async def test_add_light_clusters_follow_the_light_type(
    type_: LightType | None, expected: set[str]
) -> None:
    module = "esphome.components.zigbee.zigbee_esp32"
    with (
        patch(f"{module}._add_attribute_entity", AsyncMock()),
        patch(f"{module}.enable_caller_id"),
        patch(f"{module}.enable_publish_reason"),
        patch(f"{module}.light_type", return_value=type_),
        patch(f"{module}.cg.add_define") as add_define,
    ):
        await add_light(Mock(), {})

    assert {call.args[0] for call in add_define.call_args_list} == expected


def test_register_report_counts_reporting_entities() -> None:
    with (
        patch.object(CORE, "data", {}),
        patch("esphome.components.zigbee.zigbee_esp32.cg.add") as add,
    ):
        for report in ("enable", "force", "default", "coordinator", "enable"):
            register_report({CONF_REPORT: report}, Mock())
        register_report({}, Mock())

        assert get_slot_count("ZIGBEE_MAX_REPORTS") == 3
    assert add.call_count == 3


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


def _endpoint(cluster_id: str | int, *attributes: dict[str, Any]) -> dict[str, Any]:
    return {
        CONF_NUMBER: 1,
        CONF_CLUSTERS: [
            {CONF_CLUSTER_ID: cluster_id, CONF_ATTRIBUTES: list(attributes)}
        ],
    }


def _attr(attr_type: str = "UINT8", **extra: Any) -> dict[str, Any]:
    return {CONF_ATTRIBUTE_ID: 1, CONF_TYPE: attr_type, **extra}


@pytest.mark.parametrize(
    ("endpoint", "match"),
    [
        pytest.param(
            {
                CONF_NUMBER: 1,
                CONF_CLUSTERS: [
                    {CONF_CLUSTER_ID: "ON_OFF", CLUSTER_ROLE: "SERVER"},
                    {CONF_CLUSTER_ID: 6, CLUSTER_ROLE: "SERVER"},
                ],
            },
            r"Clusters ON_OFF\(SERVER\) defined more than once",
            id="duplicate_normalized_clusters",
        ),
        pytest.param(
            _endpoint("ON_OFF", _attr(), _attr()),
            "Attributes 1 defined more than once",
            id="duplicate_attribute_ids",
        ),
        pytest.param(
            _endpoint("ON_OFF", _attr("UINT8", **{CONF_VALUE: 256})),
            "must be at most 255",
            id="uint8_over_range",
        ),
        pytest.param(
            _endpoint("ON_OFF", _attr("INT8", **{CONF_VALUE: -129})),
            "must be at least -128",
            id="int8_under_range",
        ),
        pytest.param(
            _endpoint("ON_OFF", _attr("STRING", **{CONF_VALUE: "é" * 128})),
            "must not exceed 254 UTF-8 bytes",
            id="string_over_utf8_byte_limit",
        ),
        pytest.param(
            _endpoint(0xFC00, _attr()),
            "requires 'access'",
            id="custom_cluster_attribute_without_access",
        ),
        pytest.param(
            _endpoint("ON_OFF", _attr(**{CONF_REPORT: "enable"})),
            "can only be used together with access",
            id="report_without_access",
        ),
    ],
)
def test_endpoint_schema_rejects(endpoint: dict[str, Any], match: str) -> None:
    with patch.object(CORE, "data", {}), pytest.raises(cv.Invalid, match=match):
        ESP32_ENDPOINT_SCHEMA(endpoint)


@pytest.mark.parametrize(
    ("attr", "key", "expected"),
    [
        pytest.param(
            _attr("INT8", **{CONF_VALUE: -128}), CONF_VALUE, -128, id="int8_minimum"
        ),
        pytest.param(
            _attr(**{CONF_ACCESS: "READ_WRITE", CONF_REPORT: "enable"}),
            CONF_ACCESS,
            7,
            id="report_bit_added_to_access",
        ),
    ],
)
def test_endpoint_schema_accepts_attribute(
    attr: dict[str, Any], key: str, expected: int
) -> None:
    with patch.object(CORE, "data", {}):
        validated = ESP32_ENDPOINT_SCHEMA(_endpoint("ON_OFF", attr))

    assert validated[CONF_CLUSTERS][0][CONF_ATTRIBUTES][0][key] == expected


def test_endpoint_schema_accepts_numeric_device_type() -> None:
    endpoint = {CONF_NUMBER: 1, CONF_DEVICE_TYPE: 0xFFF0}

    with patch.object(CORE, "data", {}):
        validated = ESP32_ENDPOINT_SCHEMA(endpoint)

    assert validated[CONF_DEVICE_TYPE] == 0xFFF0


@pytest.mark.parametrize(
    ("attr_type", "value", "expected"),
    [
        ("DOUBLE", 0.1, "0.1"),
        ("DOUBLE", 16777217.0, "16777217.0"),
        ("DOUBLE", float("nan"), "NAN"),
        ("SINGLE", 0.5, "0.5f"),
    ],
)
def test_initial_value_literal(attr_type: str, value: float, expected: str) -> None:
    attr = {CONF_TYPE: attr_type, CONF_VALUE: value}
    assert str(safe_exp(_initial_value(attr))) == expected
