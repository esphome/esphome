"""Tests for the usb_uvc config validation."""

import pytest

from esphome import config_validation as cv
from esphome.components import usb_host, usb_uvc
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
)
from esphome.const import CONF_NAME, CONF_RESOLUTION, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


def test_defaults(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    assert config[CONF_RESOLUTION] == [640, 480]
    assert config[CONF_FRAMERATE] == 15
    assert config[CONF_IDLE_FRAMERATE] == pytest.approx(0.1)
    assert config[CONF_FRAME_BUFFER_COUNT] == 3
    assert config[usb_host.CONF_VID] == 0


def test_asks_usb_host_for_a_larger_control_transfer(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    assert usb_host.control_transfer_size() == usb_host.CONTROL_TRANSFER_SIZE_DEFAULT
    usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    assert usb_host.control_transfer_size() == usb_uvc.CONTROL_TRANSFER_SIZE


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
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid):
        usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera", key: value})
