"""ESP32 Zigbee sensor attributes are written from each sensor's listener block."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import (
    listener_blocks,
    listener_record,
    static_function_body,
)

ATTRIBUTE = re.compile(
    r"new\((\w+)\) zigbee::ZigbeeAttribute\(\w+, \d+, ::EZB_ZCL_CLUSTER_ID_(\w+),"
)


def test_esp32_sensor_listener_sets_its_own_attribute(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    cpp = generate_main(component_fixture_path("esp32_sensors.yaml"))
    attribute = {cluster: var for var, cluster in ATTRIBUTE.findall(cpp)}
    blocks = listener_blocks(cpp)
    for sensor in ("temp", "light"):
        assert f"(&esphome__{sensor}__listener)" in listener_record(
            blocks, sensor, "callback_"
        )
    temp = static_function_body(cpp, "esphome__temp__listener")
    assert (
        f"::{attribute['TEMPERATURE_MEASUREMENT']}->set_sensor_state<int16_t>(esphome__arg_state);"
        in temp
    )
    # Illuminance converts lux through its lambda
    light = " ".join(static_function_body(cpp, "esphome__light__listener").split())
    assert light.startswith(
        f"::{attribute['ILLUMINANCE_MEASUREMENT']}->set_attr<uint16_t>([](float x) -> uint16_t {{"
    )
    assert light.endswith("}(esphome__arg_state));")
