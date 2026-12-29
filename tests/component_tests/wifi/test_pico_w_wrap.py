"""Tests for the Pico W driver wraps emitted by the wifi codegen."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

WRAP_FLAGS = {
    "-Wl,--wrap=cyw43_cb_process_async_event",
    "-Wl,--wrap=cyw43_ll_wifi_join",
}


@pytest.mark.parametrize(
    ("config_file", "wrapped"),
    [
        # Without the wrap a station would never count as joined, so it does not depend on the AP
        ("bare_rp2040.yaml", True),
        ("ap_rp2040.yaml", True),
        ("bare.yaml", False),
    ],
)
def test_driver_wrap_flags(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    wrapped: bool,
) -> None:
    """Every Pico W build wraps the driver's event callback and join; other platforms do not."""
    generate_main(component_config_path(config_file))
    assert WRAP_FLAGS & CORE.build_flags == (WRAP_FLAGS if wrapped else set())
