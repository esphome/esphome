"""ESP32 Zigbee switch attributes are written from each switch's listener block."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import (
    listener_blocks,
    listener_record,
    static_function_body,
)

CONNECT = re.compile(r"(\w+)->connect<bool>\((\w+)\);")


def test_esp32_switch_listener_sets_its_own_attribute(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    cpp = generate_main(component_fixture_path("esp32_switches.yaml"))
    attribute = {switch: attr for attr, switch in CONNECT.findall(cpp)}
    blocks = listener_blocks(cpp)
    for switch in ("relay_a", "relay_b"):
        assert f"(&esphome__{switch}__listener)" in listener_record(
            blocks, switch, "state_callback_"
        )
        assert static_function_body(cpp, f"esphome__{switch}__listener") == (
            f"  ::{attribute[switch]}->set_switch_state<bool>(esphome__arg_state);"
        )
