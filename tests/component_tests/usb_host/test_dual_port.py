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


def test_dual_port_leaves_fifo_settings_custom_alone(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_6_0)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})
    # espressif/usb ignores fifo_settings_custom with two root ports
    usb_host.request_periodic_fifo(in_bytes=1024)
    assert usb_host.fifo_split() is None


@pytest.mark.parametrize(
    ("in_bytes", "out_bytes", "expected"),
    [
        # Fits the default split of both ports
        (0, 64, (None, None)),
        # A 48 kHz stereo headset: 192 bytes OUT every 1 ms fits the high-speed default, not the full-speed one
        (0, 192, (None, (34, 16, 150))),
        # 512 bytes IN is more than the full-speed default leaves for RX
        (512, 0, (None, (152, 16, 32))),
    ],
)
def test_dual_port_sizes_each_port(
    set_core_config: SetCoreConfigCallable,
    in_bytes: int,
    out_bytes: int,
    expected: tuple,
) -> None:
    # espressif/usb ignores fifo_settings_custom with two root ports. 1024 bytes is more than the
    # high-speed controller's default 512 bytes of periodic TX, so one port alone would get a custom split.
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_6_0)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})
    usb_host.request_periodic_fifo(in_bytes=in_bytes, out_bytes=out_bytes)
    assert usb_host.port_fifo_splits() == expected


def test_dual_port_emits_a_port_fifo_define(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_6_0)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})
    usb_host.request_periodic_fifo(out_bytes=192)
    usb_host._reconcile_fifo()
    defines = {d.name: d.value for d in CORE.defines}
    assert "USE_USB_HOST_FIFO_PORT0_CONFIG" not in defines
    assert "USE_USB_HOST_FIFO_CONFIG" not in defines
    assert str(defines["USB_HOST_FIFO_PORT1_PTX_LINES"]) == "150"


def test_dual_port_refuses_a_request_too_large_for_the_full_speed_port(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4, IDF_6_0)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_DUAL_PORT: True})
    usb_host.request_periodic_fifo(in_bytes=1023, out_bytes=600)
    with pytest.raises(cv.Invalid, match="full-speed controller.*remove 'dual_port'"):
        usb_host.port_fifo_splits()
