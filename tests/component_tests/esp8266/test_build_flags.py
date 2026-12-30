"""Tests for ESP8266 build flags."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

from esphome.components import esp8266
from esphome.core import CORE


def test_esp8266_keeps_switches_out_of_ram(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("minimal.yaml"))

    assert "-fno-tree-switch-conversion" in CORE.build_flags


def test_esp8266_skips_libc_tz_reload(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """strftime() must not link newlib's TZ parser and its scanf engine."""
    generate_main(component_config_path("minimal.yaml"))

    assert "-Wl,--wrap=_tzset_unlocked" in CORE.build_flags


def test_esp8266_wraps_wifi_send_interrupt(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Every wrap in lmac_overlap_stubs.cpp needs its linker flag, or the fix is not linked."""
    generate_main(component_config_path("minimal.yaml"))

    source = Path(esp8266.__file__).with_name("lmac_overlap_stubs.cpp")
    wraps = re.findall(
        r"^void IRAM_ATTR __wrap_(\w+)", source.read_text("utf-8"), re.MULTILINE
    )
    assert len(wraps) == 4
    assert {f"-Wl,--wrap={name}" for name in wraps} <= CORE.build_flags
