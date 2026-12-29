"""ESP-IDF 6's WPA3 compatible mode is off by default: a station that uses it
is refused by an access point that only has an RSNE Override 2 element."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32 import RawSdkconfigValue
from tests.component_tests.network import sdkconfig_option


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [
        pytest.param("esp32_idf.yaml", False, id="default_off"),
        pytest.param(
            "wpa3_compatible_sdkconfig.yaml",
            RawSdkconfigValue("y"),
            id="user_sdkconfig_wins",
        ),
    ],
)
def test_wpa3_compatible_sdkconfig(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: bool | RawSdkconfigValue,
) -> None:
    generate_main(component_config_path(config_file))

    assert sdkconfig_option("CONFIG_ESP_WIFI_WPA3_COMPATIBLE_SUPPORT") == expected
