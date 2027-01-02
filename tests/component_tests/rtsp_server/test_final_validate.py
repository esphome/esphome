"""Tests for the rtsp_server checks of the camera settings."""

import pytest

from esphome.components import rtsp_server
from esphome.components.const import CONF_JPEG_QUALITY, CONF_PIXEL_FORMAT
from esphome.components.esp32_camera import CONF_JPEG_CHROMA_SUBSAMPLING
import esphome.config_validation as cv
from esphome.const import CONF_RESOLUTION
import esphome.final_validate as fv

CONVERTED_CAMERA = {
    CONF_PIXEL_FORMAT: "RGB565",
    CONF_JPEG_QUALITY: 20,
    CONF_RESOLUTION: "640X480",
}


def _set_camera(camera: dict) -> None:
    fv.full_config.get()[rtsp_server.ESP32_CAMERA_DOMAIN] = camera


@pytest.mark.parametrize("chroma", ["4:2:2", "4:2:0"])
def test_streams_422_and_420(chroma: str) -> None:
    _set_camera({**CONVERTED_CAMERA, CONF_JPEG_CHROMA_SUBSAMPLING: chroma})
    rtsp_server._final_validate({})


def test_rejects_444() -> None:
    """RTP/JPEG has no type for 4:4:4, so the server would drop every frame."""
    _set_camera({**CONVERTED_CAMERA, CONF_JPEG_CHROMA_SUBSAMPLING: "4:4:4"})
    with pytest.raises(cv.Invalid, match="cannot stream 'jpeg_chroma_subsampling"):
        rtsp_server._final_validate({})
