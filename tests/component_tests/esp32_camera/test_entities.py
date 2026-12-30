"""Tests for the esp32_camera switch, number and select platforms."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32_camera.select import ENTITIES, RESOLUTION_OPTIONS
from esphome.config import read_config
from esphome.core import CORE
from tests.component_tests.helpers import function_body

from .test_capture_delay import BASE

NUMBER = """
number:
  - platform: esp32_camera
    jpeg_quality:
      id: quality
      name: Quality
"""


@pytest.mark.parametrize(
    ("camera", "valid"),
    [
        ("", True),
        ("  pixel_format: RGB565\n  jpeg_quality: 20\n", True),
        ("  pixel_format: RGB565\n", False),
    ],
)
def test_jpeg_quality_number_needs_jpeg(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], camera: str, valid: bool
) -> None:
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(BASE + camera + NUMBER)

    assert (read_config({}) is not None) == valid
    assert ("has no effect" in capsys.readouterr().out) != valid


def test_option_labels() -> None:
    labels = {
        key: [label(option) for option in table]
        for key, (_, table, label, _) in ENTITIES.items()
    }
    assert labels == {
        "special_effect": [
            "None",
            "Negative",
            "Grayscale",
            "Red Tint",
            "Green Tint",
            "Blue Tint",
            "Sepia",
        ],
        "wb_mode": ["Auto", "Sunny", "Cloudy", "Office", "Home"],
        "aec_mode": ["Manual", "Auto"],
        "agc_mode": ["Manual", "Auto"],
        "agc_gain_ceiling": ["2x", "4x", "8x", "16x", "32x", "64x", "128x"],
    }
    # The option index is the driver's framesize_t, FRAMESIZE_96X96 = 0 to FRAMESIZE_5MP = 24
    assert RESOLUTION_OPTIONS == [
        "96x96",
        "160x120",
        "128x128",
        "176x144",
        "240x176",
        "240x240",
        "320x240",
        "320x320",
        "400x296",
        "480x320",
        "640x480",
        "800x600",
        "1024x768",
        "1280x720",
        "1280x1024",
        "1600x1200",
        "1920x1080",
        "720x1280",
        "864x1536",
        "2048x1536",
        "2560x1440",
        "2560x1600",
        "1080x1920",
        "2560x1920",
        "2592x1944",
    ]


ENTITIES_YAML = """
  contrast: 1
  vertical_flip: false
  wb_mode: CLOUDY
  agc_gain_ceiling: 8X
switch:
  - platform: esp32_camera
    vertical_flip:
      id: flip
      name: Flip
    horizontal_mirror:
      id: mirror
      name: Mirror
      inverted: true
number:
  - platform: esp32_camera
    contrast:
      id: contrast
      name: Contrast
    jpeg_quality:
      id: quality
      name: Quality
select:
  - platform: esp32_camera
    wb_mode:
      id: wb
      name: WB
    agc_gain_ceiling:
      id: ceiling
      name: Ceiling
"""


@pytest.mark.parametrize(
    ("resolution", "define"),
    [("", False), ("    resolution:\n      name: Res\n", True)],
)
def test_entities_codegen(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    resolution: str,
    define: bool,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(BASE + ENTITIES_YAML + resolution)
    main_cpp = generate_main(path)

    # The start states come from the camera configuration, inverted switches included; a state an
    # earlier on_boot action set is kept, also for a switch
    initial_states = function_body(main_cpp, "esp32_camera::publish_initial_states")
    for line in (
        "esp32_camera::restore_initial_state(::flip, false);",
        "esp32_camera::restore_initial_state(::mirror, false);",
        "esp32_camera::publish_initial_state(::contrast, 1);",
        "esp32_camera::publish_initial_state(::quality, 10);",
        "esp32_camera::publish_initial_state(::wb, static_cast<size_t>(2));",
        "esp32_camera::publish_initial_state(::ceiling, static_cast<size_t>(2));",
    ):
        assert line in initial_states, line
    # A plain publish or restore would overwrite a state an on_boot action at the same priority set first
    assert "->publish_state(" not in initial_states
    assert "->restore(" not in initial_states
    for line in (
        "::cam->apply_setting((&esp32_camera::ESP32Camera::set_vertical_flip), state);",
        (
            "::cam->apply_setting((&esp32_camera::ESP32Camera::set_contrast), "
            "static_cast<int>((value = std::round(value))));"
        ),
        (
            "::cam->apply_setting((&esp32_camera::ESP32Camera::set_jpeg_quality), "
            "static_cast<int>((value = std::round(value))));"
        ),
        (
            "::cam->apply_setting((&esp32_camera::ESP32Camera::set_wb_mode), "
            "static_cast<esp32_camera::ESP32WhiteBalanceMode>(index));"
        ),
    ):
        assert line in main_cpp, line
    assert ("cam->set_resolution_select(" in main_cpp) == define
    defines = {d.name for d in CORE.defines}
    assert "USE_ESP32_CAMERA_INITIAL_STATE" in defines
    assert ("USE_ESP32_CAMERA_RESOLUTION_SELECT" in defines) == define


def test_no_entities_no_defines(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(BASE)
    main_cpp = generate_main(path)

    assert "publish_initial_states" not in main_cpp
    defines = {d.name for d in CORE.defines}
    assert "USE_ESP32_CAMERA_INITIAL_STATE" not in defines
    assert "USE_ESP32_CAMERA_RESOLUTION_SELECT" not in defines


@pytest.mark.parametrize(
    ("domain", "first", "second"),
    [
        ("switch", "vertical_flip", "horizontal_mirror"),
        ("number", "contrast", "brightness"),
        ("select", "wb_mode", "resolution"),
    ],
)
@pytest.mark.parametrize("camera_id", ["", "    esp32_camera_id: cam\n"])
def test_one_platform_block_per_camera(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    domain: str,
    first: str,
    second: str,
    camera_id: str,
) -> None:
    blocks = "".join(
        f"  - platform: esp32_camera\n{camera_id}    {key}:\n      name: {key}\n"
        for key in (first, second)
    )
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(f"{BASE}{domain}:\n{blocks}")

    assert read_config({}) is None
    assert f"Only one esp32_camera {domain} platform is allowed per camera" in (
        capsys.readouterr().out
    )


@pytest.mark.parametrize(
    ("camera", "configured"),
    [("", False), ("  agc_gain_ceiling: 2X\n", True)],
)
def test_gain_ceiling_left_to_sensor_unless_set(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    camera: str,
    configured: bool,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        BASE
        + camera
        + "select:\n  - platform: esp32_camera\n"
        + "    agc_gain_ceiling:\n      id: ceiling\n      name: Ceiling\n"
    )
    main_cpp = generate_main(path)

    assert ("->set_agc_gain_ceiling(" in main_cpp) == configured
    assert ("publish_initial_state(::ceiling," in main_cpp) == configured
