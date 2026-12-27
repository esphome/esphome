"""Tests for the esp32_camera switch, number and select platforms."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.esp32_camera.select import ENTITIES, RESOLUTION_OPTIONS
from esphome.config import read_config
from esphome.core import CORE

BASE = """
esphome:
  name: test
esp32:
  board: esp32cam
logger:
psram:
i2c:
  id: camera_bus
  sda: 26
  scl: 27
esp32_camera:
  id: cam
  name: Camera
  data_pins: [5, 18, 19, 21, 36, 39, 34, 35]
  vsync_pin: 25
  href_pin: 23
  pixel_clock_pin: 22
  external_clock:
    pin: 0
    frequency: 20MHz
  i2c_id: camera_bus
  power_down_pin: 32
"""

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
    for line in (
        "if (!::flip->has_state()) ::flip->restore(false); else ::flip->get_initial_state();",
        "if (!::mirror->has_state()) ::mirror->restore(false); else ::mirror->get_initial_state();",
        "if (!::contrast->has_state()) ::contrast->publish_state(1);",
        "if (!::quality->has_state()) ::quality->publish_state(10);",
        "if (!::wb->has_state()) ::wb->publish_state(size_t{2});",
        "if (!::ceiling->has_state()) ::ceiling->publish_state(size_t{2});",
        "void esp32_camera::publish_initial_states() {",
        "::cam->apply_setting(&esp32_camera::ESP32Camera::set_vertical_flip, state);",
        "::cam->apply_setting(&esp32_camera::ESP32Camera::set_contrast, static_cast<int>(value = std::round(value)));",
        (
            "::cam->apply_setting(&esp32_camera::ESP32Camera::set_jpeg_quality, "
            "static_cast<int>(value = std::round(value)));"
        ),
        (
            "::cam->apply_setting(&esp32_camera::ESP32Camera::set_wb_mode, "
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
