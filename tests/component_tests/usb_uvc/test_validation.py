"""Tests for the usb_uvc config validation."""

import pytest

from esphome import config_validation as cv
from esphome.components import esp32, usb_host, usb_uvc
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
)
from esphome.components.esp32 import VARIANT_ESP32P4, VARIANT_ESP32S3
from esphome.const import CONF_DISABLED, CONF_NAME, CONF_RESOLUTION
import esphome.final_validate as fv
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


def _largest_in_packet() -> int:
    """The largest IN packet that fits the split usb_host picks."""
    if (split := usb_host.fifo_split()) is None:
        geometry = (
            usb_host.FIFO_GEOMETRY_FULL_SPEED
            if usb_host._get_data().jtag_port
            else usb_host.FIFO_GEOMETRY[esp32.get_esp32_variant()]
        )
        split = geometry.bias_split(None)
    return (split[0] - usb_host.FIFO_RX_STATUS_LINES) * usb_host.FIFO_LINE_BYTES


@pytest.mark.parametrize(
    ("variant", "jtag_port"),
    [(VARIANT_ESP32S3, False), (VARIANT_ESP32P4, True)],
)
@pytest.mark.parametrize("camera_first", [False, True])
def test_full_speed_port_has_room_for_the_packets(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    jtag_port: bool,
    camera_first: bool,
) -> None:
    set_variant(set_core_config, variant)
    schemas = [
        lambda: usb_host.CONFIG_SCHEMA({usb_host.CONF_JTAG_PORT: jtag_port}),
        lambda: usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"}),
    ]
    for validate in reversed(schemas) if camera_first else schemas:
        validate()
    assert _largest_in_packet() >= usb_uvc.MAX_PACKET_SIZE


# 1024 bytes is the largest packet of USB 2.0, so also of a speaker next to the camera
@pytest.mark.parametrize("speaker_bytes", [0, 512, 516, 1024])
def test_high_speed_port_has_room_for_a_high_speed_packet(
    set_core_config: SetCoreConfigCallable, speaker_bytes: int
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    usb_host.request_periodic_fifo(out_bytes=speaker_bytes)
    assert _largest_in_packet() >= 1024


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


@pytest.mark.parametrize(
    ("psram_config", "accepted"),
    [({CONF_DISABLED: False}, True), ({CONF_DISABLED: True}, False)],
)
def test_needs_psram_that_is_enabled(
    set_core_config: SetCoreConfigCallable,
    psram_config: dict[str, bool],
    accepted: bool,
) -> None:
    set_variant(set_core_config, VARIANT_ESP32P4)
    config = usb_uvc.CONFIG_SCHEMA({CONF_NAME: "Camera"})
    token = fv.full_config.set({"psram": psram_config})
    try:
        if accepted:
            usb_uvc.FINAL_VALIDATE_SCHEMA(config)
        else:
            with pytest.raises(cv.Invalid, match="psram is disabled"):
                usb_uvc.FINAL_VALIDATE_SCHEMA(config)
    finally:
        fv.full_config.reset(token)
