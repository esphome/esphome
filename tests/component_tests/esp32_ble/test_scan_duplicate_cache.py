"""Tests for the controller's scan duplicate filter cache size."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import esp32_ble
from esphome.components.esp32 import RawSdkconfigValue
from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE
from esphome.types import ConfigType

FRAMEWORK = "{type: esp-idf, version: 6.1.1}"


@pytest.mark.parametrize(
    ("variant", "framework", "requests", "option", "expected"),
    [
        pytest.param(
            "esp32c3", FRAMEWORK, (), "CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE", 10, id="c3"
        ),
        pytest.param(
            "esp32s3", FRAMEWORK, (), "CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE", 10, id="s3"
        ),
        pytest.param(
            "esp32", FRAMEWORK, (), "CONFIG_BTDM_SCAN_DUPL_CACHE_SIZE", 10, id="esp32"
        ),
        pytest.param(
            "esp32c6",
            FRAMEWORK,
            (),
            "CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE",
            None,
            id="c6",
        ),
        pytest.param(
            "esp32c3",
            FRAMEWORK,
            (50, 30),
            "CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE",
            50,
            id="largest_request",
        ),
        pytest.param(
            "esp32c3",
            "{type: esp-idf, version: 6.1.1,"
            ' sdkconfig_options: {CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE: "200"}}',
            (50,),
            "CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE",
            RawSdkconfigValue("200"),
            id="user_override",
        ),
    ],
)
def test_scan_duplicate_cache_size(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    variant: str,
    framework: str,
    requests: tuple[int, ...],
    option: str,
    expected: int | RawSdkconfigValue | None,
) -> None:
    """The smallest cache unless a component asks for more or the user sets it."""
    original_to_code = esp32_ble.to_code

    async def to_code_with_requests(config: ConfigType) -> None:
        for count in requests:
            esp32_ble.request_scan_duplicate_cache_size(count)
        await original_to_code(config)

    monkeypatch.setattr(esp32_ble, "to_code", to_code_with_requests)
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: {variant}\n"
        f"  framework: {framework}\n\nesp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS].get(option) == expected


def test_request_after_write_raises(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """A request after the FINAL job wrote the size would be dropped, so it raises."""
    config = tmp_path / "test.yaml"
    config.write_text(
        f"esphome:\n  name: test\n\nesp32:\n  variant: esp32c3\n"
        f"  framework: {FRAMEWORK}\n\nesp32_ble_tracker: {{}}\n"
    )
    generate_main(config)
    with pytest.raises(ValueError, match="call it from to_code"):
        esp32_ble.request_scan_duplicate_cache_size(50)


def test_request_above_kconfig_range_raises() -> None:
    """The Kconfig would replace a size above 1000 with its default, so it raises."""
    with pytest.raises(ValueError, match="at most 1000"):
        esp32_ble.request_scan_duplicate_cache_size(1001)
    esp32_ble.request_scan_duplicate_cache_size(1000)
    assert esp32_ble._get_scan_duplicate_cache().size == 1000
