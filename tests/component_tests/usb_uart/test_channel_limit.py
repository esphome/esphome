"""Tests for the per-type channel count and line setting limits."""

from pathlib import Path
import subprocess
import sys

import pytest

from esphome.components import usb_host
from esphome.components.const import CONF_DATA_BITS, CONF_PARITY, CONF_STOP_BITS
from esphome.components.esp32.const import KEY_VARIANT, VARIANT_ESP32, VARIANT_ESP32P4
from esphome.components.usb_host import CONF_INTERFACE_DESCRIPTION
from esphome.components.usb_uart import (
    CONFIG_SCHEMA,
    FINAL_VALIDATE_SCHEMA,
    channel_schema,
    uart_types,
)
import esphome.config_validation as cv
from esphome.const import CONF_BAUD_RATE, CONF_CHANNELS, CONF_TYPE, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable

CH34X = next(t for t in uart_types if t.name == "CH34X")


def test_import_needs_no_core_config() -> None:
    """The C++ unit test runner imports every component before any config is loaded."""
    subprocess.run(
        [sys.executable, "-c", "from esphome.components import usb_uart"],
        cwd=Path(__file__).parents[3],
        check=True,
    )


@pytest.mark.parametrize(
    ("variant", "limit"), [(VARIANT_ESP32, 3), (VARIANT_ESP32P4, 4)]
)
def test_channel_limit_follows_the_target(
    set_core_config: SetCoreConfigCallable, variant: str, limit: int
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: variant})
    schema = channel_schema(CH34X)
    channel = {CONF_BAUD_RATE: 9600}
    assert len(schema({CONF_CHANNELS: [channel] * limit})[CONF_CHANNELS]) == limit
    with pytest.raises(cv.Invalid, match=f"maximum of {limit} channels"):
        schema({CONF_CHANNELS: [channel] * (limit + 1)})


@pytest.mark.parametrize(
    "config",
    [
        pytest.param(
            [
                {
                    CONF_TYPE: "cp210x",
                    CONF_CHANNELS: [{CONF_BAUD_RATE: 9600}, {CONF_BAUD_RATE: 9600}],
                }
            ],
            id="unfiltered_two_channels",
        ),
        pytest.param(
            [
                {
                    CONF_TYPE: "cp210x",
                    CONF_INTERFACE_DESCRIPTION: "HubZ ZigBee Com Port",
                    CONF_CHANNELS: [{CONF_BAUD_RATE: 9600}],
                }
            ],
            id="filtered_one_channel",
        ),
    ],
)
def test_supported_channel_counts_are_accepted(
    set_core_config: SetCoreConfigCallable, config: list[dict]
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )
    validated = CONFIG_SCHEMA(config)
    assert len(validated[0][CONF_CHANNELS]) == len(config[0][CONF_CHANNELS])


def test_filtered_entry_with_two_channels_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )
    config = [
        {
            CONF_TYPE: "cp210x",
            CONF_INTERFACE_DESCRIPTION: "HubZ ZigBee Com Port",
            CONF_CHANNELS: [{CONF_BAUD_RATE: 9600}, {CONF_BAUD_RATE: 9600}],
        }
    ]
    with pytest.raises(cv.Invalid, match="Only one channel") as exc_info:
        CONFIG_SCHEMA(config)
    assert exc_info.value.path[-1] == CONF_CHANNELS


@pytest.mark.parametrize(("type_name", "ports"), [("ch348", 8), ("ch9344", 4)])
def test_shared_endpoints_allow_every_port(
    set_core_config: SetCoreConfigCallable, type_name: str, ports: int
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )
    channel = {CONF_BAUD_RATE: 9600}
    config = {CONF_TYPE: type_name, CONF_CHANNELS: [channel] * ports}
    assert len(CONFIG_SCHEMA([config])[0][CONF_CHANNELS]) == ports
    with pytest.raises(cv.Invalid, match=f"maximum of {ports} channels"):
        CONFIG_SCHEMA([{**config, CONF_CHANNELS: [channel] * (ports + 1)}])


@pytest.mark.parametrize(
    ("type_name", "settings", "valid"),
    [
        ("ch348", {CONF_BAUD_RATE: 1200}, True),
        ("ch348", {CONF_BAUD_RATE: 6_000_000}, True),
        ("ch348", {CONF_PARITY: "ODD", CONF_STOP_BITS: "2"}, True),
        ("ch348", {CONF_BAUD_RATE: 300}, False),
        ("ch348", {CONF_BAUD_RATE: 12_000_000}, False),
        ("ch348", {CONF_DATA_BITS: 7}, False),
        ("ch348", {CONF_PARITY: "MARK"}, False),
        ("ch348", {CONF_STOP_BITS: "1.5"}, False),
        ("ch9344", {CONF_BAUD_RATE: 12_000_000}, True),
        ("ch9344", {CONF_DATA_BITS: 5, CONF_PARITY: "SPACE"}, True),
        ("ch9344", {CONF_STOP_BITS: "1.5"}, False),
    ],
)
def test_line_settings_follow_the_chip(
    set_core_config: SetCoreConfigCallable,
    type_name: str,
    settings: dict[str, int | str],
    valid: bool,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32}
    )
    config = [
        {CONF_TYPE: type_name, CONF_CHANNELS: [{CONF_BAUD_RATE: 9600, **settings}]}
    ]
    if valid:
        CONFIG_SCHEMA(config)
    else:
        with pytest.raises(cv.Invalid):
            CONFIG_SCHEMA(config)


@pytest.mark.parametrize(
    ("type_name", "channels", "needed"),
    [("ch348", 8, 11), ("ch348", 1, 4), ("ch9344", 4, 7)],
)
def test_multiplexed_device_needs_slots_for_its_readers(
    set_core_config: SetCoreConfigCallable,
    type_name: str,
    channels: int,
    needed: int,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32P4}
    )
    config = CONFIG_SCHEMA(
        [{CONF_TYPE: type_name, CONF_CHANNELS: [{CONF_BAUD_RATE: 9600}] * channels}]
    )
    usb_host.CONFIG_SCHEMA({usb_host.CONF_MAX_TRANSFER_REQUESTS: needed})
    FINAL_VALIDATE_SCHEMA(config)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_MAX_TRANSFER_REQUESTS: needed - 1})
    with pytest.raises(cv.Invalid, match=f"at least {needed}"):
        FINAL_VALIDATE_SCHEMA(config)


def test_other_devices_need_no_slots_for_readers(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32P4}
    )
    config = CONFIG_SCHEMA(
        [{CONF_TYPE: "ch340", CONF_CHANNELS: [{CONF_BAUD_RATE: 9600}]}]
    )
    usb_host.CONFIG_SCHEMA({usb_host.CONF_MAX_TRANSFER_REQUESTS: 2})
    FINAL_VALIDATE_SCHEMA(config)
