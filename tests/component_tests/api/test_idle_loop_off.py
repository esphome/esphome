"""Tests for when the api loop turns off while idle."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

IDLE_FLAG = "-DUSE_API_IDLE_LOOP_OFF"


@pytest.mark.parametrize(
    ("config_file", "enabled"),
    [
        ("idle_loop_off.yaml", True),
        ("idle_loop_off_no_suspend.yaml", False),
        # Without lwIP fast select no socket data wakes the loop
        ("idle_loop_off_lwip_tcp.yaml", False),
    ],
)
def test_idle_loop_off_flag(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    enabled: bool,
) -> None:
    """The flag is set only with suspend_loop and lwIP fast select."""
    generate_main(component_config_path(config_file))
    assert (IDLE_FLAG in CORE.build_flags) is enabled
