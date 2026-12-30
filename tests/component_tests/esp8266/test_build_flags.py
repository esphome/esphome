"""Tests for ESP8266 build flags."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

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


def test_esp8266_wraps_wifi_transmit_interrupt(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without these flags the fix in wifi_tx_order.cpp is not linked."""
    generate_main(component_config_path("minimal.yaml"))

    assert {
        "-Wl,--wrap=lmacProcessRtsStart",
        "-Wl,--wrap=lmacProcessTXStartData",
        "-Wl,--wrap=lmacProcessCtsTimeout",
        "-Wl,--wrap=lmacProcessTxRtsError",
        "-Wl,--wrap=lmacProcessTxSuccess",
        "-Wl,--wrap=lmacProcessAckTimeout",
    } <= CORE.build_flags
