"""Tests for when the api loop turns off while idle."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

from ..helpers import get_define_value

IDLE_FLAG = "-DUSE_API_IDLE_LOOP_OFF"


@pytest.mark.parametrize(
    ("config_file", "enabled"),
    [
        ("idle_loop_off.yaml", True),
        ("idle_loop_off_no_suspend.yaml", False),
        # Without lwIP fast select no socket data wakes the loop
        ("idle_loop_off_lwip_tcp.yaml", False),
        # Camera frames and outgoing connections have no wake, the modem no connect state listener
        ("idle_loop_off_camera.yaml", False),
        ("idle_loop_off_outgoing.yaml", False),
        ("idle_loop_off_modem.yaml", False),
    ],
)
def test_idle_loop_off_flag(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    enabled: bool,
) -> None:
    """The flag is set only with suspend_loop and lwIP fast select, and without anything that has no wake."""
    generate_main(component_config_path(config_file))
    assert (IDLE_FLAG in CORE.build_flags) is enabled
    # The api takes the only Wi-Fi connect state slot, which wakes it when the network is lost
    assert get_define_value("ESPHOME_WIFI_CONNECT_STATE_LISTENERS") == (
        "1" if enabled else None
    )
