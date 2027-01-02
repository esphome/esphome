"""Static colours used by an LVGL display."""

from collections import defaultdict
from typing import NamedTuple

from esphome.const import CONF_ID
from esphome.core import CORE, ID
from esphome.types import ConfigType

from .defines import (
    CONF_DISP_BG_COLOR,
    CONF_DISPLAYS,
    CONF_LVGL_ID,
    CONF_THEME,
    CONF_TRANSPARENCY_KEY,
    DOMAIN,
)
from .lv_validation import ValidatedColor, get_component_colors
from .types import lv_gradient_t, lv_style_t


class DisplayColor(NamedTuple):
    """One occurrence of a static colour."""

    rgb: tuple[int, int, int]
    is_background: bool


def has_display(config: ConfigType, display_id: ID) -> bool:
    """Check whether LVGL uses this display during final validation."""
    return any(display_id in ui[CONF_DISPLAYS] for ui in config.get(DOMAIN, ()))


def get_display_colors(display_id: ID) -> list[DisplayColor]:
    """Return static colours, including repeats and defaults, during code generation."""
    config = CORE.config
    if not has_display(config, display_id):
        return []

    # Updates and animations follow the target, even inside another widget's
    # automation. Mirrored displays share the same LVGL instance.
    targets = {
        target
        for target, path in config.declare_ids
        if path[0] == DOMAIN and display_id in config[DOMAIN][path[1]][CONF_DISPLAYS]
    }
    colors = []
    references = defaultdict(set)

    def visit(node, owners=(), background=False):
        if isinstance(node, ValidatedColor):
            # LVGL uses only the low byte of each RGB channel.
            if isinstance(node, int):
                node &= 0xFFFFFF
            colors.append((owners, node, background))
        elif isinstance(node, ID):
            if node.type in (lv_style_t, lv_gradient_t):
                for owner in owners:
                    references[owner].add(node)
        elif isinstance(node, list):
            for item in node:
                visit(item, owners, background)
        elif isinstance(node, dict):
            target = node.get(CONF_LVGL_ID, node.get(CONF_ID))
            # Generated children of lvgl.list.add inherit the list target.
            # A nested action can still reference a different widget.
            if isinstance(target, ID) and (
                not owners or not target.is_declaration or target.is_manual
            ):
                owners = (target,)
            elif isinstance(target, list):
                # Widget update actions accept a list of target mappings.
                owners = tuple(
                    item[CONF_ID]
                    for item in target
                    if isinstance(item, dict) and isinstance(item.get(CONF_ID), ID)
                )
            for key, value in node.items():
                if key in (CONF_ID, CONF_LVGL_ID, CONF_TRANSPARENCY_KEY):
                    continue
                if key in (CONF_THEME, "lvgl.theme.update"):
                    visit(value, (None,))
                else:
                    visit(
                        value,
                        owners,
                        background or key in ("bg_color", CONF_DISP_BG_COLOR),
                    )

    visit(config)
    # Themes are global. Named styles and gradients can be shared across
    # instances, including gradients referenced by a shared style.
    targets.add(None)
    pending = list(targets)
    while pending:
        for ref in references.get(pending.pop(), ()):
            if ref not in targets:
                targets.add(ref)
                pending.append(ref)

    return [
        DisplayColor(get_component_colors(value), background)
        for owners, value, background in colors
        if not targets.isdisjoint(owners)
    ]
