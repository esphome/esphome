"""lwIP polls every configured SNTP server, or ESPHome warns that it cannot."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import rp2
from esphome.components.esp32 import RawSdkconfigValue
from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE

ESP8266_WARNING = "SNTP on ESP8266 uses only the first server"


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [
        ("three_servers_esp32.yaml", 3),
        ("one_server_esp32.yaml", None),
        # A value from sdkconfig_options is kept
        ("three_servers_esp32_user_limit.yaml", RawSdkconfigValue("2")),
    ],
)
def test_esp32_sets_the_sdkconfig_limit(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: int | RawSdkconfigValue | None,
) -> None:
    generate_main(component_config_path(config_file))
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options.get("CONFIG_LWIP_SNTP_MAX_SERVERS") == expected


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [("three_servers_rp2040.yaml", True), ("one_server_rp2040.yaml", False)],
)
def test_rp2_overrides_the_generated_lwipopts(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: bool,
) -> None:
    generate_main(component_config_path(config_file))
    rp2._generate_lwipopts_h()
    header = CORE.relative_build_path("lwip_override", "lwipopts.h").read_text()
    assert ("#define SNTP_MAX_SERVERS 3" in header) is expected


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [("three_servers_bk72xx.yaml", True), ("one_server_bk72xx.yaml", False)],
)
def test_libretiny_adds_to_the_lwip_options(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: bool,
) -> None:
    generate_main(component_config_path(config_file))
    lwip = CORE.platformio_options["custom_options.lwip"]
    assert ("SNTP_MAX_SERVERS=3" in lwip) is expected
    assert "TCP_MSL=250" in lwip


@pytest.mark.parametrize(
    ("config_file", "warns"),
    [("three_servers_esp8266.yaml", True), ("default_servers_esp8266.yaml", False)],
)
def test_esp8266_warns_only_for_listed_servers(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
    config_file: str,
    warns: bool,
) -> None:
    generate_main(component_config_path(config_file))
    assert (ESP8266_WARNING in caplog.text) is warns
    assert not any("LWIP2_LOW_MEMORY" in flag for flag in CORE.build_flags)
