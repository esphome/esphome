"""Tests for the flash partition overlay the zephyr_mcumgr OTA writes."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.zephyr import zephyr_data
from esphome.components.zephyr.const import KEY_OVERLAY


@pytest.mark.parametrize(
    ("fixture", "deletes_reserved"),
    [
        # Adafruit's board files label the SoftDevice partition reserved_partition_0
        ("uart_only.yaml", True),
        # xiao_ble names it sd_partition; deleting an undefined label fails the build
        ("uart_xiao_ble.yaml", False),
    ],
)
def test_partition_overlay_deletes_only_defined_labels(
    fixture: str,
    deletes_reserved: bool,
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path(fixture))
    overlays = zephyr_data()[KEY_OVERLAY]
    for image in ("", "mcuboot"):
        overlay = overlays[image]
        assert "/delete-node/ &code_partition;" in overlay
        assert "slot0_partition: partition@" in overlay
        assert ("&reserved_partition_0" in overlay) is deletes_reserved
