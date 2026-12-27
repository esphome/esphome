"""Tests for the LVGL widget nesting depth and loop task stack estimate."""

from __future__ import annotations

from collections.abc import Callable
import logging
from pathlib import Path

import pytest

from esphome.components.lvgl import LVGL_VERSION
from esphome.components.lvgl.stack import (
    LVGL_STACK_FIX_REFS,
    STACK_FIX_MAJOR_VERSION,
    STACK_PER_LEVEL_NEW,
    STACK_PER_LEVEL_OLD,
    _major_version,
    lvgl_depth,
    stack_per_level,
)
from esphome.config import read_config
from esphome.core import CORE

BASE_CONFIG = """
esphome:
  name: test-stack-depth

esp32:
  board: lolin_c3_mini
{esp32_extra}
spi:
  mosi_pin:
    number: GPIO2
    ignore_strapping_warning: true
  clk_pin: GPIO1

display:
  - platform: mipi_spi
    data_rate: 20MHz
    model: st7735
    cs_pin:
      number: GPIO8
      ignore_strapping_warning: true
    dc_pin:
      number: GPIO3

lvgl:
{lvgl}
"""

WARNING_TEXT = "of loop task stack while drawing"


def _chain(levels: int) -> str:
    """An lvgl ``widgets:`` block with a chain of nested obj widgets."""
    lines = []
    for level in range(levels):
        pad = " " * (2 + 6 * level)
        lines.append(f"{pad}widgets:")
        lines.append(f"{pad}  - obj:")
    return "\n".join(lines)


@pytest.fixture
def load_config(tmp_path: Path) -> Callable[..., dict]:
    def loader(lvgl: str, esp32_extra: str = "") -> dict:
        path = tmp_path / "test.yaml"
        path.write_text(BASE_CONFIG.format(lvgl=lvgl, esp32_extra=esp32_extra))
        CORE.config_path = path
        CORE.config = read_config({})
        assert CORE.config is not None
        return CORE.config["lvgl"][0]

    return loader


def test_backport_refs_removed_for_fixed_lvgl() -> None:
    """Backport branch refs are dropped once ESPHome uses an LVGL with the fix."""
    if _major_version(LVGL_VERSION) >= STACK_FIX_MAJOR_VERSION:
        assert not LVGL_STACK_FIX_REFS, (
            f"LVGL {LVGL_VERSION} has the stack fix, remove LVGL_STACK_FIX_REFS"
        )


@pytest.mark.parametrize(
    ("default_version", "component", "expected"),
    [
        ("9.6.1", None, (STACK_PER_LEVEL_OLD, True)),
        ("10.0.0", None, (STACK_PER_LEVEL_NEW, True)),
        (
            "9.6.1",
            {"name": "lvgl/lvgl", "ref": "refr-stack-per-level-v9.6"},
            (STACK_PER_LEVEL_NEW, True),
        ),
        ("9.6.1", {"name": "lvgl/lvgl", "ref": "^10.1.0"}, (STACK_PER_LEVEL_NEW, True)),
        ("9.6.1", {"name": "lvgl/lvgl", "ref": "v9.6.2"}, (STACK_PER_LEVEL_OLD, True)),
        ("9.6.1", {"name": "lvgl/lvgl", "ref": ">=10.0"}, (STACK_PER_LEVEL_NEW, True)),
        (
            "9.6.1",
            {"name": "lvgl/lvgl", "ref": "<10.0.0"},
            (STACK_PER_LEVEL_OLD, False),
        ),
        ("9.6.1", {"name": "lvgl/lvgl", "ref": "master"}, (STACK_PER_LEVEL_OLD, False)),
        (
            "9.6.1",
            {"name": "lvgl/lvgl", "source": "https://example.com/lvgl.git"},
            (STACK_PER_LEVEL_OLD, False),
        ),
        ("9.6.1", {"name": "lvgl/lvgl", "path": "lvgl"}, (STACK_PER_LEVEL_OLD, False)),
    ],
)
def test_stack_per_level(
    default_version: str, component: dict | None, expected: tuple[int, bool]
) -> None:
    assert stack_per_level(default_version, component) == expected


@pytest.mark.parametrize(
    ("lvgl", "expected"),
    [
        pytest.param("  widgets:\n    - label:", 2, id="flat"),
        pytest.param(_chain(3), 4, id="chain"),
        pytest.param(
            """
  widgets:
    - tabview:
        tabs:
          - name: One
            widgets:
              - label:
""",
            5,
            id="tabview",
        ),
        pytest.param(
            """
  widgets:
    - obj:
        widgets:
          - tabview:
              tabs:
                - name: Empty
""",
            6,
            id="tabview_tab_bar",
        ),
        pytest.param(
            "  widgets:\n    - button:\n        text: Hi", 3, id="button_text"
        ),
        pytest.param("  widgets:\n    - textarea:", 3, id="textarea"),
        pytest.param(
            "  widgets:\n    - roller:\n        options: [A, B]", 3, id="roller"
        ),
        pytest.param(
            "  msgboxes:\n    - title: Title",
            6,
            id="msgbox_close_button",
        ),
        pytest.param(
            "  msgboxes:\n    - title: Title\n      close_button: false",
            5,
            id="msgbox_no_close_button",
        ),
        pytest.param(
            """
  widgets:
    - list:
        id: my_list
    - button:
        on_click:
          - lvgl.list.add:
              id: my_list
              obj:
                widgets:
                  - label:
""",
            4,
            id="list_add",
        ),
        pytest.param(
            """
  widgets:
    - list:
        id: my_list
    - button:
        on_click:
          - lvgl.list.add_text:
              id: my_list
              text: Row
""",
            3,
            id="list_add_text",
        ),
        pytest.param("  widgets:\n    - color_picker:", 8, id="color_picker_rgb"),
        pytest.param(
            "  widgets:\n    - color_picker:\n        sliders: hsv",
            6,
            id="color_picker_hsv",
        ),
        pytest.param(
            """
  widgets:
    - meter:
        scales:
          - range_from: 0
            range_to: 60
            indicators:
              - line:
                  id: hand
""",
            4,
            id="meter_line",
        ),
        pytest.param(
            """
  widgets:
    - tileview:
        tiles:
          - row: 0
            column: 0
            widgets:
              - label:
""",
            4,
            id="tileview",
        ),
        pytest.param(
            """
  widgets:
    - menu:
        root_page: root
        pages:
          - id: root
            sections:
              - widgets:
                  - label:
""",
            6,
            id="menu",
        ),
        pytest.param(
            """
  msgboxes:
    - title: Title
      buttons:
        - widgets:
            - label:
""",
            6,
            id="msgbox_button",
        ),
        pytest.param(
            """
  pages:
    - widgets:
        - label:
    - widgets:
        - obj:
            widgets:
              - label:
""",
            3,
            id="pages",
        ),
    ],
)
def test_lvgl_depth(load_config: Callable[..., dict], lvgl: str, expected: int) -> None:
    assert lvgl_depth(load_config(lvgl)) == expected


@pytest.mark.parametrize(
    ("levels", "esp32_extra", "expected"),
    [
        pytest.param(4, "", None, id="shallow"),
        pytest.param(20, "", "Set 'loop_task_stack_size: 16384'", id="deep"),
        pytest.param(
            20,
            "  framework:\n    advanced:\n      loop_task_stack_size: 20480\n",
            None,
            id="deep_large_stack",
        ),
        pytest.param(
            20,
            "  framework:\n    components:\n      - name: lvgl/lvgl\n"
            "        source: https://github.com/clydebarrow/lvgl.git\n"
            "        ref: refr-stack-per-level-v9.6\n",
            None,
            id="deep_backport",
        ),
        pytest.param(
            20,
            "  framework:\n    components:\n      - lvgl/lvgl^10.0.0\n",
            None,
            id="deep_shorthand_10",
        ),
        pytest.param(
            20,
            "  framework:\n    components:\n      - name: lvgl/lvgl\n"
            "        source: https://github.com/clydebarrow/lvgl.git\n"
            "        ref: some-branch\n",
            "is not known",
            id="deep_unknown_ref",
        ),
        pytest.param(
            20,
            "  framework:\n    components:\n      - name: lvgl/lvgl\n"
            "        source: https://github.com/clydebarrow/lvgl.git\n"
            "        ref: refr-stack-per-level-v9.6\n"
            "      - lvgl/lvgl^9.6.1\n",
            "Set 'loop_task_stack_size: 16384'",
            id="deep_last_entry_wins",
        ),
        pytest.param(50, "", "more than the largest loop task stack", id="too_deep"),
    ],
)
def test_stack_warning(
    load_config: Callable[..., dict],
    caplog: pytest.LogCaptureFixture,
    levels: int,
    esp32_extra: str,
    expected: str | None,
) -> None:
    with caplog.at_level(logging.WARNING):
        load_config(_chain(levels), esp32_extra)
    warnings = [
        r.getMessage() for r in caplog.records if WARNING_TEXT in r.getMessage()
    ]
    if expected is None:
        assert not warnings
    else:
        assert len(warnings) == 1
        assert expected in warnings[0]
