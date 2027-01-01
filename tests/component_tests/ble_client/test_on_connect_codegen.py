"""Codegen test for the ble_client on_connect wiring."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import get_define_value


def test_on_connect_is_a_callback_not_a_node(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Nodes handle an event in registration order, so as a node on_connect ran before the ble_write inside it."""
    main_cpp = generate_main(component_config_path("on_connect.yaml"))

    assert main_cpp.count("test_blec->add_on_connect_callback(") == 1
    assert get_define_value("USE_BLE_CLIENT_ON_CONNECT") is not None
