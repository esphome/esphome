"""Tests for the usb_uvc config validation."""

import pytest

from esphome import config_validation as cv
from esphome.components import usb_host, usb_uvc
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
)
from esphome.components.esp32 import VARIANT_ESP32P4, VARIANT_ESP32S3
from esphome.const import CONF_NAME, CONF_RESOLUTION
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import set_variant


def test_defaults(set_core_config: SetCoreConfigCallable) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    assert config[CONF_RESOLUTION] == [640, 480]
    assert config[CONF_FRAMERATE] == 15
    assert config[CONF_IDLE_FRAMERATE] == pytest.approx(0.1)
    assert config[CONF_FRAME_BUFFER_COUNT] == 3
    assert config[usb_host.CONF_VID] == 0


def test_asks_usb_host_for_a_larger_control_transfer(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    assert usb_host.control_transfer_size() == usb_host.CONTROL_TRANSFER_SIZE_DEFAULT
    usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    assert usb_host.control_transfer_size() == usb_uvc.CONTROL_TRANSFER_SIZE


def test_asks_usb_host_for_room_for_the_packets_on_the_s3(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32S3)
    # The default split has room for a packet of 408 bytes
    assert usb_host.fifo_split() is None
    usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    rx, _, _ = usb_host.fifo_split()
    assert (rx - usb_host.FIFO_RX_STATUS_LINES) * usb_host.FIFO_LINE_BYTES >= 596


@pytest.mark.parametrize(
    ("key", "value"),
    [
        (CONF_FRAMERATE, "12.5 fps"),
        (CONF_FRAMERATE, "0 fps"),
        (CONF_IDLE_FRAMERATE, "2 fps"),
        (CONF_FRAME_BUFFER_COUNT, 1),
    ],
)
def test_rejects(
    set_core_config: SetCoreConfigCallable, key: str, value: object
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    with pytest.raises(cv.Invalid):
        usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera", key: value})
