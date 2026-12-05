"""ESP32 Zigbee attributes are written from each entity's listener block."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from tests.component_tests.helpers import (
    listener_blocks,
    listener_record,
    static_function_body,
)

ATTRIBUTE = re.compile(
    r"reinterpret_cast<zigbee::ZigbeeAttribute \*>\((\w+)__pstorage\)"
)
# The attribute generated code connects to each entity
CONNECT = re.compile(r"(\w+)->connect<\w+>\((\w+)\);")
NEW_ATTRIBUTE = re.compile(
    r"new\((\w+)\) zigbee::ZigbeeAttribute\(\w+, \d+, ::EZB_ZCL_CLUSTER_ID_(\w+),"
)


@pytest.mark.parametrize(
    ("fixture", "entities", "member", "method"),
    [
        (
            "esp32_switches.yaml",
            ("relay_a", "relay_b"),
            "state_callback_",
            "set_binary_state<bool>), bool>",
        ),
        (
            "esp32_binary_sensors.yaml",
            ("door", "window"),
            "state_callbacks_",
            "set_binary_state<bool>), bool>",
        ),
        (
            "esp32_sensors.yaml",
            ("temp",),
            "callback_",
            "set_sensor_state<int16_t>), float>",
        ),
    ],
    ids=["switch", "binary_sensor", "sensor"],
)
def test_esp32_listener_sets_its_own_attribute(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
    fixture: str,
    entities: tuple[str, ...],
    member: str,
    method: str,
) -> None:
    """One method thunk per type, each entity's entry pointing at its own attribute."""
    cpp = generate_main(component_fixture_path(fixture))
    connected = {entity: attr for attr, entity in CONNECT.findall(cpp)}
    blocks = listener_blocks(cpp)
    for entity in entities:
        record = listener_record(blocks, entity, member)
        assert f"(&zigbee::ZigbeeAttribute::{method}" in record
        # Switches connect their attribute; sensors are matched by cluster below
        if member == "state_callback_":
            assert ATTRIBUTE.findall(record) == [f"zigbee__{connected[entity]}"]
    # Binary sensors have one attribute each, never another's
    if member == "state_callbacks_":
        attributes = [
            ATTRIBUTE.findall(listener_record(blocks, entity, member))
            for entity in entities
        ]
        assert all(len(found) == 1 for found in attributes)
        assert len({found[0] for found in attributes}) == len(entities)


def test_esp32_sensor_attributes_by_cluster(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """Temperature goes to the temperature attribute; illuminance converts lux through its lambda."""
    cpp = generate_main(component_fixture_path("esp32_sensors.yaml"))
    attribute = {cluster: var for var, cluster in NEW_ATTRIBUTE.findall(cpp)}
    blocks = listener_blocks(cpp)
    assert ATTRIBUTE.findall(listener_record(blocks, "temp", "callback_")) == [
        f"zigbee__{attribute['TEMPERATURE_MEASUREMENT']}"
    ]
    assert "(&esphome__light__listener)" in listener_record(
        blocks, "light", "callback_"
    )
    light = " ".join(static_function_body(cpp, "esphome__light__listener").split())
    assert light.startswith(
        f"::{attribute['ILLUMINANCE_MEASUREMENT']}->set_attr<uint16_t>([](float x) -> uint16_t {{"
    )
    assert light.endswith("}(esphome__arg_state));")
