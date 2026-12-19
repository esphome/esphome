"""Tests for ESP8266 build flags."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


def test_esp8266_keeps_switches_out_of_ram(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("minimal.yaml"))

    assert "-fno-tree-switch-conversion" in CORE.build_flags


@pytest.mark.parametrize(
    ("toolchain", "word_data"),
    [("arduino", True), ("platformio", False)],
)
def test_iram_word_data_needs_the_native_linker_scripts(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    toolchain: str,
    word_data: bool,
) -> None:
    """Only the native build's linker scripts place ESPHOME_IRAM_WORD_DATA."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp8266:\n  board: d1_mini\n  toolchain: {toolchain}\n"
    )
    generate_main(config)
    names = {define.name for define in CORE.defines}
    assert ("USE_ESP8266_IRAM_WORD_DATA" in names) == word_data
