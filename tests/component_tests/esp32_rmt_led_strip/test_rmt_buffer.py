"""Where the RMT payload copy lives: word-only heap on the original ESP32, a static or PSRAM buffer elsewhere."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "buffer", "static", "word_path"),
    [
        ("strip_esp32.yaml", r"esphome::word_only_alloc<uint32_t>\(4\)", False, True),
        ("strip_esp32_psram.yaml", r"psram_buffer<uint32_t>\(4\)", False, False),
        # A static uint32_t[4] array, whatever its generated name
        ("strip_esp32_s3.yaml", r"\w+__pstorage", True, False),
    ],
)
def test_rmt_buffer_placement(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    buffer: str,
    static: bool,
    word_path: bool,
) -> None:
    # 5 LEDs * 3 bytes = 15 bytes, padded to 4 words
    main_cpp = generate_main(component_config_path(config))
    line = next(line for line in main_cpp.splitlines() if "set_buffers(" in line)
    rmt_buf = line.rsplit(",", 1)[1].strip().removesuffix(");")
    assert re.fullmatch(buffer, rmt_buf)
    assert (f"static uint32_t {rmt_buf}[4];" in main_cpp) == static
    defines = {define.name for define in CORE.defines}
    assert ("USE_ESP32_RMT_LED_STRIP_WORD_BUFFER" in defines) == word_path
    # The word path copies the color buffer a whole word at a time, so it is aligned and rounded up to words
    assert (
        "alignas(4) static uint8_t" in main_cpp
        and "(((light::BufferColorAccessor::buffer_bytes(5, 3) + 3) / 4) * 4)"
        in main_cpp
    ) == word_path
