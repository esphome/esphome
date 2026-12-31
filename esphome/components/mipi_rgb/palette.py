"""Build one stable RGB565 palette for all pages of a validated LVGL display."""

from collections import Counter
from itertools import product

from esphome.core import ID
from esphome.types import ConfigType


def _colours(node):
    from esphome.components.lvgl.lv_validation import CSS_COLORS, get_component_colors

    if isinstance(node, list):
        for item in node:
            yield from _colours(item)
    elif isinstance(node, dict):
        for name, value in node.items():
            if isinstance(value, (list, dict)):
                yield from _colours(value)
            elif str(name).endswith("color") and (
                isinstance(value, (int, ID))
                or isinstance(value, str)
                and value in CSS_COLORS
            ):
                yield name, get_component_colors(value)


def _rgb565(rgb):
    r, g, b = rgb
    return (r >> 3, g >> 2, b >> 3)


def _distance(a, b):
    return 4 * (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + 4 * (a[2] - b[2]) ** 2


def build_palette(config: ConfigType) -> list[int]:
    """Reserve explicit colours, then fill gaps in likely anti-aliasing ramps."""
    colours = Counter()
    backgrounds = Counter()
    for name, rgb in _colours(config):
        colours[_rgb565(rgb)] += 1
        if name == "bg_color":
            backgrounds[_rgb565(rgb)] += 1

    # Count after quantisation so indistinguishable colours share an entry.
    palette = dict.fromkeys(c for c, _ in colours.most_common(256))
    black, white = (0, 0, 0), (31, 63, 31)
    palette.update(dict.fromkeys([black, white]))
    # Give unconfigured colours (e.g. lambdas) coverage across the whole cube.
    palette.update(
        dict.fromkeys(_rgb565(c) for c in product(range(0, 256, 85), repeat=3))
    )
    palette = list(palette)[:256]

    # Bound the candidate set even on large dashboards. Include gradients and
    # foregrounds on the most common surfaces, with black and white fallbacks.
    surfaces = [c for c, _ in backgrounds.most_common(6)] + [black, white]
    inks = [c for c, _ in colours.most_common(32)] + [black, white]
    blends = {
        tuple(
            (a * (16 - step) + b * step + 8) // 16 for a, b in zip(bg, ink, strict=True)
        )
        for bg in surfaces
        for ink in inks
        for step in range(1, 16)
    }
    # Prefer the least well represented blend, breaking ties by RGB value.
    distances = dict.fromkeys(sorted(blends - set(palette)), 1 << 16)
    start = 0
    while distances and len(palette) < 256:
        for chosen in palette[start:]:
            for shade, distance in distances.items():
                distances[shade] = min(distance, _distance(shade, chosen))
        start = len(palette)
        chosen = max(distances, key=distances.get)
        palette.append(chosen)
        del distances[chosen]

    # A sparse configuration may have fewer than 256 distinct blends.
    for rgb in product(range(0, 256, 51), repeat=3):
        if len(palette) == 256:
            break
        shade = _rgb565(rgb)
        if shade not in palette:
            palette.append(shade)
    return [(r << 11) | (g << 5) | b for r, g, b in palette]
