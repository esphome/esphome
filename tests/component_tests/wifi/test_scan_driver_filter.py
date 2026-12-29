"""The scan is filtered by SSID in the driver only when at most one network is configured."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("config_file", "filtered"),
    [
        ("listener_counts.yaml", True),
        ("esp32_idf.yaml", True),
        ("three_networks.yaml", False),
        ("bare_ln882x.yaml", False),
    ],
)
def test_scan_driver_filter_define(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    filtered: bool,
) -> None:
    generate_main(component_config_path(config_file))
    defines = {d.name for d in CORE.defines}
    assert ("USE_WIFI_SCAN_DRIVER_FILTER" in defines) is filtered
