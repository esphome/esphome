"""Tests for the usb_host dual_port option."""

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
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import IDF_5_5, set_variant

# The USB Host Library in ESP-IDF 5.5 installs one controller only
IDF_6_0 = cv.Version(6, 0, 0)


@pytest.mark.parametrize(
    ("yaml", "enabled"),
    [("usb_host_dual_port.yaml", True), ("usb_host_jtag_port.yaml", False)],
)
def test_dual_port_emits_the_define(
    generate_main: Callable[[str], str], yaml: str, enabled: bool
) -> None:
    generate_main(f"tests/component_tests/usb_host/{yaml}")
    assert ("USE_USB_HOST_DUAL_PORT" in {d.name for d in CORE.defines}) is enabled


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32S2, VARIANT_ESP32S3, VARIANT_ESP32S31, VARIANT_ESP32H4]
)
def test_dual_port_is_refused_on_other_variants(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    set_variant(set_core_config, variant)
    with pytest.raises(cv.Invalid, match="dual_port is only available on"):
        usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})


def test_dual_port_needs_esp_idf_6_0(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_5_5)
    with pytest.raises(cv.Invalid, match="6.0.0"):
        usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})


def test_dual_port_allows_full_speed_only_with_jtag_port(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_6_0)
    config = usb_host.CONFIG_SCHEMA(
        {
            usb_host.CONF_DUAL_PORT: True,
            usb_host.CONF_JTAG_PORT: True,
            usb_host.CONF_FULL_SPEED_ONLY: True,
        }
    )
    assert config[usb_host.CONF_DUAL_PORT] is True


def test_dual_port_leaves_the_fifo_to_the_library(
    set_core_config: SetCoreConfigCallable,
) -> None:
    # espressif/usb ignores fifo_settings_custom with two root ports
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_6_0)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})
    usb_host.request_periodic_fifo(in_bytes=1024)
    assert usb_host.fifo_split() is None


def test_dual_port_warns_about_a_dropped_fifo_request(
    set_core_config: SetCoreConfigCallable, caplog: pytest.LogCaptureFixture
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_6_0)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})
    usb_host.request_periodic_fifo(in_bytes=1024)
    usb_host._reconcile_fifo()
    assert "not reserved" in caplog.text
    assert "USE_USB_HOST_FIFO_CONFIG" not in {d.name for d in CORE.defines}
