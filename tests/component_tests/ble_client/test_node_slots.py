"""Codegen tests for the ble_client node storage size."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import get_define_value


def test_node_slots_are_counted_per_client(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Two writes on one client and one on another need 2 slots, not 3."""
    generate_main(component_config_path("node_slots.yaml"))
    assert get_define_value("ESPHOME_BLE_CLIENT_MAX_NODES") == "2"
