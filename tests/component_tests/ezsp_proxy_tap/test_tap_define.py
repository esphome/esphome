"""Tests that tapping a serial proxy compiles the tap interface into it."""

from collections.abc import Callable
from pathlib import Path

from esphome.core import CORE

FIXTURES = Path(__file__).parent


def test_tap_interface_is_compiled_in(
    generate_main: Callable[[str | Path], str],
) -> None:
    generate_main(FIXTURES / "tap.yaml")
    assert "USE_SERIAL_PROXY_TAP" in {define.name for define in CORE.defines}
