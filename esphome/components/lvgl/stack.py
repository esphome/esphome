"""Estimate of the loop task stack LVGL needs to draw the configured widget tree."""

import re

from esphome.const import CONF_PAGES, CONF_PATH, CONF_REF

from . import defines as df
from .widgets import widget_depth
from .widgets.msgbox import msgbox_depth
from .widgets.obj import obj_spec
from .widgets.page import page_spec

LVGL_IDF_COMPONENT = "lvgl/lvgl"

# Loop task stack used while drawing, measured on ESP32-S3 with LVGL 9.6.1 and with the backport:
# at most STACK_BASE_BYTES plus the size per level times the depth
STACK_BASE_BYTES = 3584
STACK_PER_LEVEL_OLD = 608
# LVGL with lvgl/lvgl#11283, assumed to be in 10.0 and later
STACK_PER_LEVEL_NEW = 168
STACK_FIX_MAJOR_VERSION = 10

# Branches that backport lvgl/lvgl#11283 to an older LVGL release
LVGL_STACK_FIX_REFS = frozenset({"refr-stack-per-level-v9.6"})

# A version, or a constraint that sets its lowest version, such as "^9.6.1" or ">=10.0"
_VERSION_RE = re.compile(r"^\s*(?:==|\^|~=|~|>=|>)?\s*v?(\d+)\.")


def _major_version(ref: str) -> int | None:
    """Return the lowest major version a ref allows, or None if it does not set one."""
    if match := _VERSION_RE.match(ref):
        return int(match.group(1))
    return None


def stack_per_level(default_version: str, component: dict | None) -> tuple[int, bool]:
    """Return the stack bytes per level of nesting, and whether the LVGL source was recognized.

    :param default_version: The LVGL version ESPHome uses when it is not replaced
    :param component: The user's ``esp32: framework: components:`` entry for LVGL, if any
    """
    ref = default_version
    if component is not None:
        ref = component.get(CONF_REF)
        if ref is None or CONF_PATH in component:
            return STACK_PER_LEVEL_OLD, False
        if ref in LVGL_STACK_FIX_REFS:
            return STACK_PER_LEVEL_NEW, True
    if (major := _major_version(ref)) is None:
        return STACK_PER_LEVEL_OLD, False
    if major >= STACK_FIX_MAJOR_VERSION:
        return STACK_PER_LEVEL_NEW, True
    return STACK_PER_LEVEL_OLD, True


def lvgl_depth(config: dict) -> int:
    """Return the deepest widget nesting of one LVGL instance, counting the screen or layer as 1."""
    depths = [widget_depth(obj_spec, config)]
    depths.extend(widget_depth(page_spec, page) for page in config.get(CONF_PAGES, ()))
    depths.extend(
        widget_depth(obj_spec, layer)
        for key in (df.CONF_TOP_LAYER, df.CONF_BOTTOM_LAYER)
        if (layer := config.get(key)) is not None
    )
    depths.extend(msgbox_depth(msgbox) for msgbox in config.get(df.CONF_MSGBOXES, ()))
    return max(depths)


def check_stack_size(
    config_list: list[dict],
    default_version: str,
    component: dict | None,
    stack_size: int,
    max_stack_size: int,
) -> None:
    """Warn when the widget nesting may need more loop task stack than is configured."""
    depth = max(lvgl_depth(config) for config in config_list)
    per_level, known = stack_per_level(default_version, component)
    needed = STACK_BASE_BYTES + depth * per_level
    if needed <= stack_size:
        return
    message = (
        f"LVGL widgets are nested {depth} levels deep, which may need about {needed} bytes "
        f"of loop task stack while drawing, but the loop task stack is {stack_size} bytes. "
    )
    if needed > max_stack_size:
        message += (
            f"This is more than the largest loop task stack ({max_stack_size} bytes), "
            "so reduce the widget nesting."
        )
    else:
        suggested = -(-needed // 1024) * 1024
        message += (
            f"Set 'loop_task_stack_size: {suggested}' under 'esp32: framework: advanced:', "
            "or reduce the widget nesting."
        )
    if not known:
        message += (
            f" The LVGL version of '{LVGL_IDF_COMPONENT}' in 'esp32: framework: components:' "
            f"is not known, so the estimate assumes an LVGL before {STACK_FIX_MAJOR_VERSION}.0."
        )
    df.LOGGER.warning(message)
