"""Static colours collected from validated LVGL configurations and actions."""

from collections import Counter
from pathlib import Path

from esphome.components.lvgl.colors import DisplayColor, get_display_colors, has_display
from esphome.config import read_config
from esphome.core import CORE, ID


def test_display_colors() -> None:
    """Count validated occurrences, including both meter and animation endpoints."""
    CORE.config_path = Path(__file__).parent / "config" / "colors.yaml"
    CORE.config = read_config({})
    assert CORE.config is not None
    assert has_display(CORE.config, ID("mirror"))
    assert not has_display(CORE.config, ID("unused"))
    assert not has_display({}, ID("panel"))
    assert get_display_colors(ID("unused")) == []

    panel = get_display_colors(ID("panel"))
    assert panel == get_display_colors(ID("mirror"))
    assert Counter(panel) == {
        DisplayColor((255, 255, 255), True): 1,  # -1
        DisplayColor((17, 34, 51), False): 1,  # Low 24 bits of 0xFF112233
        DisplayColor((18, 52, 153), True): 1,  # Row added by the sensor
        DisplayColor((69, 103, 153), False): 1,  # Child of the added row
        DisplayColor((118, 84, 153), False): 1,  # Row style from controls
        DisplayColor((120, 144, 153), False): 1,  # Row added from controls
        DisplayColor((254, 220, 186), True): 1,  # Background by colour ID
        DisplayColor((254, 220, 186), False): 1,  # Gradient stop
        DisplayColor((255, 255, 255), False): 1,  # Gradient
        DisplayColor((0, 0, 16), False): 1,  # Meter end, also aliased as a width
        DisplayColor((128, 128, 128), False): 1,  # Default ticks
        DisplayColor((85, 102, 119), False): 1,  # Shared style update
        DisplayColor((18, 52, 86), False): 1,  # Meter start
        DisplayColor((255, 0, 0), True): 2,  # Pressed state and animation
        DisplayColor((0, 0, 255), True): 1,  # Animation end
        DisplayColor((161, 178, 195), False): 1,  # Sensor action
        DisplayColor((171, 205, 239), False): 1,  # Button on another display
        DisplayColor((68, 85, 102), False): 1,  # Multi-target action
        DisplayColor((34, 51, 68), False): 1,  # Theme update
        DisplayColor((17, 34, 255), False): 1,
        DisplayColor((17, 34, 170), False): 1,
        DisplayColor((1, 2, 3), False): 1,  # Shared theme
    }
    # The button updates the other display, so its action colour is absent.
    assert Counter(get_display_colors(ID("controls"))) == {
        DisplayColor((17, 34, 153), False): 1,  # Nested action targets controls
        DisplayColor((118, 84, 153), False): 1,  # Row style declared here
        DisplayColor((17, 34, 51), False): 1,  # Canvas
        DisplayColor((51, 68, 85), True): 1,  # Bottom layer
        DisplayColor((85, 102, 119), False): 1,  # Named style
        DisplayColor((68, 85, 102), False): 1,
        DisplayColor((34, 51, 68), False): 1,  # Theme update
        DisplayColor((17, 34, 255), False): 1,
        DisplayColor((17, 34, 170), False): 1,
        DisplayColor((1, 2, 3), False): 1,
    }
