"""The original ESP32 packs the RMT symbols into the word-only heap; other variants keep the vector."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "word_buffer"),
    [("word_buffer_esp32.yaml", True), ("word_buffer_esp32_s3.yaml", False)],
)
def test_word_buffer_define(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    word_buffer: bool,
) -> None:
    generate_main(component_config_path(config))
    defines = {define.name for define in CORE.defines}
    assert ("USE_REMOTE_TRANSMITTER_WORD_BUFFER" in defines) == word_buffer
