"""Tests for it8951 configuration validation."""

from collections.abc import Callable
from pathlib import Path
import re
import textwrap
from typing import Any

import pytest

from esphome.components.const import CONF_HOLD_STATE
from esphome.components.display import get_display_metadata
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32S3
from esphome.components.it8951.display import CONFIG_SCHEMA
from esphome.config import read_config
from esphome.const import CONF_ENABLE_PIN, CONF_ID, CONF_NUMBER, PlatformFramework
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable

_HEADER = """\
esphome:
  name: it8951-test

esp32:
  board: esp32-s3-devkitc-1
  framework:
    type: esp-idf

psram:
  mode: octal

spi:
  clk_pin: 7
  mosi_pin: 9
  miso_pin: 8

display:
  - platform: it8951
    id: epaper
"""

_DIRECT = """\
model: seeed-reterminal-e1003
direct_draw: true
"""

_LVGL = """
lvgl:
  displays: [epaper]
  update_when_display_idle: true
"""


def _config(tmp_path: Path, display: str, extra: str = "") -> Path:
    """Write a config with the given it8951 display options and anything after the display list."""
    path = tmp_path / "test.yaml"
    path.write_text(
        _HEADER + textwrap.indent(display, "    ") + extra, encoding="utf-8"
    )
    return path


def test_reterminal_e1003_enable_pins_hold_state(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
) -> None:
    """The reTerminal E1003 enable pins must hold their state during deep sleep."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-s3-devkitc-1", KEY_VARIANT: VARIANT_ESP32S3},
    )
    set_component_config("spi", {"id": "spi_bus", "clk_pin": 7, "mosi_pin": 9})

    config = CONFIG_SCHEMA({"id": "test_display", "model": "seeed-reterminal-e1003"})

    enable_pins = config[CONF_ENABLE_PIN]
    assert [pin[CONF_NUMBER] for pin in enable_pins] == [21, 11]
    assert all(pin[CONF_HOLD_STATE] for pin in enable_pins)


@pytest.mark.parametrize(
    ("direct_draw", "grayscale", "rounding"),
    [
        pytest.param(True, True, 4, id="direct_grayscale"),
        pytest.param(True, False, 16, id="direct_monochrome"),
        pytest.param(False, False, 4, id="buffered"),
    ],
)
def test_draw_rounding(
    set_core_config: SetCoreConfigCallable,
    set_component_config: Callable[[str, Any], None],
    direct_draw: bool,
    grayscale: bool,
    rounding: int,
) -> None:
    """LVGL rounds its areas to the load alignment of direct draw; the framebuffer needs none."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-s3-devkitc-1", KEY_VARIANT: VARIANT_ESP32S3},
    )
    set_component_config("spi", {"id": "spi_bus", "clk_pin": 7, "mosi_pin": 9})

    config = CONFIG_SCHEMA(
        {
            "id": "test_display",
            "model": "seeed-reterminal-e1003",
            "direct_draw": direct_draw,
            "grayscale": grayscale,
        }
    )

    assert get_display_metadata(config[CONF_ID]).draw_rounding == rounding


def test_direct_draw_codegen(
    tmp_path: Path, generate_main: Callable[[str | Path], str]
) -> None:
    """Direct draw gets a row buffer to pack into, and the actions pass their mode and clean flag on."""
    main_cpp = generate_main(
        _config(
            tmp_path,
            _DIRECT,
            _LVGL
            + """
interval:
  - interval: 60s
    then:
      - it8951.pause: epaper
      - it8951.resume:
          id: epaper
          mode: DU
      - it8951.refresh:
          id: epaper
          mode: DU
          clean: true
      - it8951.refresh: epaper
""",
        )
    )

    match = re.search(
        r'new\(epaper\) it8951::IT8951DirectDisplay\("SEEED-RETERMINAL-E1003", 1872, 1404, (\w+)\)',
        main_cpp,
    )
    assert match is not None
    # 1872 pixels of 4bpp grayscale
    assert f"static uint8_t {match.group(1)}[936];" in main_cpp
    assert "set_refresh_paused(true)" in main_cpp
    assert "set_refresh_paused(false, it8951::UPDATE_MODE_DU)" in main_cpp
    assert "refresh_now(it8951::UPDATE_MODE_DU, true)" in main_cpp
    assert "refresh_now(it8951::UPDATE_MODE_NONE, false)" in main_cpp


_OTHER_DISPLAY = """\
  - platform: it8951
    id: other
    model: it8951
    dimensions:
      width: 960
      height: 540
    cs_pin: 4
    reset_pin: 5
    busy_pin: 6

lvgl:
  displays: [other]
  update_when_display_idle: true
"""

_VNC = """
wifi:
  ssid: MySSID
  password: password1

vnc:
  - host: vnc.local
    display_id: epaper
"""


@pytest.mark.parametrize(
    ("display", "extra", "error"),
    [
        pytest.param(
            _DIRECT + "lambda: it.fill(Color::WHITE);\n",
            _LVGL,
            "'direct_draw' cannot be used with 'lambda', 'pages' or 'show_test_card'",
            id="lambda",
        ),
        pytest.param(
            _DIRECT,
            "",
            "'direct_draw' requires an LVGL instance that draws on this display",
            id="no_lvgl",
        ),
        pytest.param(
            _DIRECT,
            _OTHER_DISPLAY,
            "'direct_draw' requires an LVGL instance that draws on this display",
            id="lvgl_on_another_display",
        ),
        pytest.param(
            _DIRECT,
            _LVGL + _VNC,
            "'direct_draw' cannot be used with vnc",
            id="vnc",
        ),
    ],
)
def test_direct_draw_rejected(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    display: str,
    extra: str,
    error: str,
) -> None:
    """Direct draw is only accepted when LVGL alone draws on the display."""
    CORE.config_path = _config(tmp_path, display, extra)
    assert read_config({}) is None
    assert error in re.sub(r"\x1b\[[0-9;]*m", "", capsys.readouterr().out)


def test_direct_draw_rejects_swap_xy(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """LVGL lays out the native panel size, so direct draw cannot swap the axes."""
    display = (
        _DIRECT + "transform:\n  mirror_x: false\n  mirror_y: false\n  swap_xy: true\n"
    )
    CORE.config_path = _config(tmp_path, display, _LVGL)
    assert read_config({}) is None
    assert "'swap_xy' cannot be used with 'direct_draw'" in re.sub(
        r"\x1b\[[0-9;]*m", "", capsys.readouterr().out
    )


@pytest.mark.parametrize(
    ("grayscale", "width", "align", "direct_draw"),
    [
        pytest.param(False, 1880, 16, True, id="monochrome_direct"),
        pytest.param(False, 1880, 16, False, id="monochrome_buffered"),
        pytest.param(True, 1874, 4, False, id="grayscale_buffered"),
    ],
)
def test_unaligned_width_rejected(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    grayscale: bool,
    width: int,
    align: int,
    direct_draw: bool,
) -> None:
    """A width that is not a whole number of load blocks is rejected, with or without a framebuffer."""
    display = f"""\
model: it8951
dimensions:
  width: {width}
  height: 1404
cs_pin: 10
reset_pin: 12
busy_pin: 13
grayscale: {str(grayscale).lower()}
direct_draw: {str(direct_draw).lower()}
"""
    CORE.config_path = _config(tmp_path, display, _LVGL if direct_draw else "")
    assert read_config({}) is None
    assert f"Width {width} must be a multiple of {align}" in re.sub(
        r"\x1b\[[0-9;]*m", "", capsys.readouterr().out
    )


@pytest.mark.parametrize(
    "extra",
    [
        pytest.param("lambda: it.fill(Color::WHITE);\n", id="lambda"),
        pytest.param("", id="test_card"),
    ],
)
def test_drawn_display_gets_an_update_interval(
    tmp_path: Path, generate_main: Callable[[str | Path], str], extra: str
) -> None:
    """A lambda or test card display without an update_interval is drawn every minute, as with epaper_spi."""
    main_cpp = generate_main(
        _config(tmp_path, f"model: seeed-reterminal-e1003\n{extra}")
    )

    assert "epaper->set_update_interval(60000);" in main_cpp


def test_reterminal_e1003_enable_pin_used_elsewhere(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """A default enable pin used by a switch is left out, and the other is still applied."""
    main_cpp = generate_main(component_fixture_path("enable_pins.yaml"))

    match = re.search(r"epaper_display->set_enable_pins\(\{(.*)\}\);", main_cpp)
    assert match is not None
    pin_ids = match.group(1).split(", ")
    assert len(pin_ids) == 1
    assert f"{pin_ids[0]}->set_pin(::GPIO_NUM_11);" in main_cpp
    assert "logic_supply->set_pin(" in main_cpp
