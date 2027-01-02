"""Tests for the mipi_csi rotation option."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.const import CONF_PIXEL_FORMAT
from esphome.components.mipi_csi import _validate_rotation
import esphome.config_validation as cv
from esphome.const import CONF_RESOLUTION, CONF_ROTATION
from esphome.core import CORE


@pytest.mark.parametrize(
    ("rotation", "pixel_format", "resolution"),
    [
        pytest.param(0, "YUV422", [1920, 1080], id="off_any_format"),
        pytest.param(180, "RGB565", [1024, 600], id="half_turn_any_size"),
        pytest.param(90, "RGB565", [1280, 720], id="quarter_turn_rgb565"),
        pytest.param(270, "RGB888", [1920, 1080], id="quarter_turn_rgb888"),
        pytest.param(90, "RGB565", None, id="unknown_size_checked_at_setup"),
    ],
)
def test_accepted(
    rotation: int, pixel_format: str, resolution: list[int] | None
) -> None:
    config = {
        CONF_ROTATION: rotation,
        CONF_PIXEL_FORMAT: pixel_format,
        CONF_RESOLUTION: resolution,
    }
    assert _validate_rotation(config) is config


@pytest.mark.parametrize(
    ("rotation", "pixel_format", "resolution", "match"),
    [
        pytest.param(180, "YUV422", [1280, 720], "RGB565 or RGB888", id="yuv422"),
        pytest.param(90, "GRAYSCALE", None, "RGB565 or RGB888", id="grayscale"),
        pytest.param(90, "RGB565", [1920, 1080], "multiple of 16", id="rgb565_1080p"),
        pytest.param(270, "RGB565", [1024, 600], "multiple of 16", id="rgb565_600"),
        pytest.param(90, "RGB888", [810, 1080], "multiple of 8", id="width_810"),
    ],
)
def test_rejected(
    rotation: int, pixel_format: str, resolution: list[int] | None, match: str
) -> None:
    with pytest.raises(cv.Invalid, match=match):
        _validate_rotation(
            {
                CONF_ROTATION: rotation,
                CONF_PIXEL_FORMAT: pixel_format,
                CONF_RESOLUTION: resolution,
            }
        )


@pytest.mark.parametrize(
    ("fixture", "rotated"),
    [
        pytest.param("rotation.yaml", True, id="rotation"),
        pytest.param("dsi_display.yaml", False, id="no_rotation"),
    ],
)
def test_generated_code(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
    fixture: str,
    rotated: bool,
) -> None:
    """The rotation code is compiled in only when it is configured."""
    main_cpp = generate_main(component_fixture_path(fixture))
    assert ("->set_rotation(PPA_SRM_ROTATION_ANGLE_270);" in main_cpp) is rotated
    assert ("USE_MIPI_CSI_ROTATION" in {d.name for d in CORE.defines}) is rotated
