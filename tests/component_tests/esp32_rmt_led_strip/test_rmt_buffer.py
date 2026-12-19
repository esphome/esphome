"""Where the RMT payload copy lives: word-only heap on the original ESP32, a static or PSRAM buffer elsewhere."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "buffer", "word_path"),
    [
        ("strip_esp32.yaml", "word_only_alloc<uint32_t>(4)", True),
        ("strip_esp32_psram.yaml", "psram_buffer<uint32_t>(4)", False),
        ("strip_esp32_s3.yaml", "_buffer_2__pstorage", False),
    ],
)
def test_rmt_buffer_placement(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    buffer: str,
    word_path: bool,
) -> None:
    # 5 LEDs * 3 bytes = 15 bytes, padded to 4 words
    main_cpp = generate_main(component_config_path(config))
    line = next(line for line in main_cpp.splitlines() if "set_buffers(" in line)
    assert buffer in line
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_RMT_LED_STRIP_WORD_BUFFER" in defines) == word_path
