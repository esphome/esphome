"""Tests for the usb_host jtag_port option."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components import usb_host
from esphome.components.esp32 import (
    VARIANT_ESP32H4,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.config import Config
from esphome.const import (
    CONF_FRAMEWORK,
    KEY_IDF_VERSION,
    KEY_VARIANT,
    PlatformFramework,
)
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import IDF_5_5, set_variant

DEFINE = "USE_USB_HOST_JTAG_PORT"


@pytest.mark.parametrize(
    ("yaml", "enabled"),
    [("usb_host_jtag_port.yaml", True), ("usb_host.yaml", False)],
)
def test_jtag_port_emits_the_define(
    generate_main: Callable[[str], str], yaml: str, enabled: bool
) -> None:
    generate_main(f"tests/component_tests/usb_host/{yaml}")
    assert (DEFINE in {define.name for define in CORE.defines}) is enabled


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32S2, VARIANT_ESP32S3, VARIANT_ESP32S31, VARIANT_ESP32H4]
)
def test_jtag_port_is_refused_on_other_variants(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    set_variant(set_core_config, variant)
    with pytest.raises(cv.Invalid, match="jtag_port is only available on"):
        usb_host.CONFIG_SCHEMA({usb_host.CONF_JTAG_PORT: True})


@pytest.mark.parametrize(
    ("idf", "accepted"),
    [(cv.Version(5, 5, 0), False), (cv.Version(5, 5, 1), True)],
)
def test_jtag_port_needs_esp_idf_5_5_1(
    set_core_config: SetCoreConfigCallable, idf: cv.Version, accepted: bool
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, idf)
    config = {usb_host.CONF_JTAG_PORT: True}
    if accepted:
        assert usb_host.CONFIG_SCHEMA(config)[usb_host.CONF_JTAG_PORT] is True
    else:
        with pytest.raises(cv.Invalid, match="5.5.1"):
            usb_host.CONFIG_SCHEMA(config)


def test_jtag_port_is_refused_with_full_speed_only(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    with pytest.raises(cv.Invalid, match="high-speed port"):
        usb_host.CONFIG_SCHEMA(
            {usb_host.CONF_JTAG_PORT: True, usb_host.CONF_FULL_SPEED_ONLY: True}
        )


def test_jtag_port_keeps_the_default_fifo_split(
    set_core_config: SetCoreConfigCallable,
) -> None:
    full = Config()
    full["esp32"] = {CONF_FRAMEWORK: {"sdkconfig_options": {}}}
    full[usb_host.DOMAIN] = {usb_host.CONF_JTAG_PORT: True}
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: VARIANT_ESP32P4, KEY_IDF_VERSION: IDF_5_5},
        full_config=full,
    )
    usb_host.request_periodic_fifo(in_bytes=1024)
    assert usb_host.fifo_split() is None
