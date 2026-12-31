"""Tests for the usb_uvc config validation."""

from collections.abc import Callable

import pytest

from esphome import config_validation as cv
from esphome.components import network, usb_host, usb_uvc
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
)
from esphome.components.esp32 import VARIANT_ESP32P4
from esphome.const import CONF_DISABLED, CONF_NAME, CONF_RESOLUTION
import esphome.final_validate as fv
from tests.component_tests.types import SetCoreConfigCallable
from tests.component_tests.usb_host import set_variant


def test_defaults(set_core_config: SetCoreConfigCallable) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    assert config[CONF_RESOLUTION] == [640, 480]
    assert config[CONF_FRAMERATE] == 15
    assert isinstance(config[CONF_FRAMERATE], int)
    assert config[CONF_IDLE_FRAMERATE] == pytest.approx(0.1)
    assert config[CONF_FRAME_BUFFER_COUNT] == 2
    assert config[usb_host.CONF_VID] == 0


def test_asks_usb_host_for_a_larger_control_transfer(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    assert usb_host.control_transfer_size() == usb_host.CONTROL_TRANSFER_SIZE_DEFAULT
    usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    assert usb_host.control_transfer_size() == usb_uvc.CONTROL_TRANSFER_SIZE


def _validate_usb_host() -> None:
    usb_host.CONFIG_SCHEMA({})


def _validate_camera() -> None:
    usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})


@pytest.mark.parametrize(
    "validators",
    [(_validate_usb_host, _validate_camera), (_validate_camera, _validate_usb_host)],
    ids=["usb_host_first", "camera_first"],
)
def test_asks_usb_host_for_periodic_fifo_space(
    set_core_config: SetCoreConfigCallable,
    validators: tuple[Callable[[], None], ...],
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    for validate in validators:
        validate()
    assert usb_host._get_data().periodic_fifo_in == usb_uvc.MAX_PACKET_SIZE


def test_requires_high_performance_networking(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    assert network.has_high_performance_networking()


@pytest.mark.parametrize(
    ("key", "value"),
    [
        (CONF_FRAMERATE, "12.5 fps"),
        (CONF_FRAMERATE, "0 fps"),
        (CONF_IDLE_FRAMERATE, "2 fps"),
        (CONF_FRAME_BUFFER_COUNT, 1),
        (CONF_RESOLUTION, "65536x480"),
        (CONF_RESOLUTION, "640x65536"),
        (CONF_RESOLUTION, "automatic"),
        (usb_uvc.CONF_MAX_FRAMERATE, "0.5 fps"),
        (usb_uvc.CONF_MAX_FRAMERATE, "61 fps"),
        (usb_uvc.CONF_MAX_FRAMERATE, "16 fps"),
    ],
)
def test_rejects(
    set_core_config: SetCoreConfigCallable, key: str, value: object
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    with pytest.raises(cv.Invalid):
        usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera", key: value})


def test_accepts_the_largest_resolution(set_core_config: SetCoreConfigCallable) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA(
        {CONF_NAME: "Camera", CONF_RESOLUTION: "65535x65535"}
    )
    assert config[CONF_RESOLUTION] == [65535, 65535]


def test_mistyped_resolution_gets_the_dimensions_error(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    with pytest.raises(cv.Invalid, match="WIDTHxHEIGHT"):
        usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera", CONF_RESOLUTION: "640x"})


@pytest.mark.parametrize("value", ["auto", "AUTO"])
def test_accepts_auto_resolution(
    set_core_config: SetCoreConfigCallable, value: str
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera", CONF_RESOLUTION: value})
    assert config[CONF_RESOLUTION] == usb_uvc.RESOLUTION_AUTO


@pytest.mark.parametrize("value", ["2.5 fps", "15 fps"])
def test_accepts_max_framerate(
    set_core_config: SetCoreConfigCallable, value: str
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA(
        {CONF_NAME: "Camera", usb_uvc.CONF_MAX_FRAMERATE: value}
    )
    assert config[usb_uvc.CONF_MAX_FRAMERATE] == cv.framerate(value)


def test_accepts_enabled_psram(set_core_config: SetCoreConfigCallable) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    fv.full_config.get()["psram"] = {CONF_DISABLED: False}
    usb_uvc.FINAL_VALIDATE_SCHEMA(config)


def test_rejects_the_jtag_port(set_core_config: SetCoreConfigCallable) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    usb_host.CONFIG_SCHEMA({usb_host.CONF_JTAG_PORT: True})
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    fv.full_config.get()["psram"] = {CONF_DISABLED: False}
    with pytest.raises(cv.Invalid, match="full-speed port"):
        usb_uvc.FINAL_VALIDATE_SCHEMA(config)


def test_rejects_disabled_psram(set_core_config: SetCoreConfigCallable) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    fv.full_config.get()["psram"] = {CONF_DISABLED: True}
    with pytest.raises(cv.Invalid, match="psram is disabled"):
        usb_uvc.FINAL_VALIDATE_SCHEMA(config)
