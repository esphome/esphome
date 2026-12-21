"""Estimate of the loop task stack LVGL needs to draw the configured widget tree."""

import re

from esphome.components.const import CONF_BUTTONS
from esphome.const import CONF_PAGES, CONF_PATH, CONF_REF

from . import defines as df
from .schemas import WIDGET_TYPES
from .widgets import WidgetType
from .widgets.msgbox import footer_button_spec, header_button_spec
from .widgets.obj import obj_spec
from .widgets.page import page_spec

LVGL_IDF_COMPONENT = "lvgl/lvgl"

# Stack used outside the widget tree while drawing, measured on ESP32-S3 with LVGL 9.6
STACK_BASE_BYTES = 4608
# Stack used per level of widget nesting while drawing
STACK_PER_LEVEL_OLD = 650
# LVGL with lvgl/lvgl#11283, assumed to be in 10.0 and later
STACK_PER_LEVEL_NEW = 160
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


def _widget_type(w_type: WidgetType | str) -> WidgetType:
    return w_type if isinstance(w_type, WidgetType) else WIDGET_TYPES[w_type]


def _widgets_depth(container: dict) -> int:
    deepest = 0
    for entry in container.get(df.CONF_WIDGETS, ()):
        w_type, w_config = next(iter(entry.items()))
        deepest = max(deepest, widget_depth(_widget_type(w_type), w_config))
    return deepest


def widget_depth(spec: WidgetType, config: dict) -> int:
    """Return the number of LVGL objects on the longest path down from this widget, itself included."""
    return 1 + max(
        spec.internal_depth(config),
        *(
            extra + _widgets_depth(container)
            for extra, container in spec.child_containers(config)
        ),
    )


def _msgbox_depth(config: dict) -> int:
    # The message box holds a header with the title label and a content object with the body label
    depth = max(widget_depth(obj_spec, config), 3)
    if config[df.CONF_CLOSE_BUTTON]:
        # The close button in the header holds an image
        depth = max(depth, 4)
    for key, spec in (
        (CONF_BUTTONS, footer_button_spec),
        (df.CONF_HEADER_BUTTONS, header_button_spec),
    ):
        for button in config.get(key, ()):
            # Buttons are in the message box's footer or header object
            depth = max(depth, 2 + widget_depth(spec, button))
    return 2 + depth


def lvgl_depth(config: dict) -> int:
    """Return the deepest widget nesting of one LVGL instance, counting the screen or layer as 1."""
    depths = [widget_depth(obj_spec, config)]
    depths.extend(widget_depth(page_spec, page) for page in config.get(CONF_PAGES, ()))
    depths.extend(
        widget_depth(obj_spec, layer)
        for key in (df.CONF_TOP_LAYER, df.CONF_BOTTOM_LAYER)
        if (layer := config.get(key)) is not None
    )
    depths.extend(_msgbox_depth(msgbox) for msgbox in config.get(df.CONF_MSGBOXES, ()))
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
