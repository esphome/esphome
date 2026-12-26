"""Pixel conversion and nearest-neighbour sampling for a model's image input.

Library-only component: a header the TFLite and ESP-DL image components share.
"""

import esphome.config_validation as cv
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "image_fill"

# Options every component that fills an image input takes
CONF_FRAME_HEIGHT = "frame_height"
CONF_FRAME_WIDTH = "frame_width"
CONF_INPUT_ORDER = "input_order"
CONF_MEAN = "mean"
CONF_STD = "std"

# Header only: the components that fill an image input load it.
CONFIG_SCHEMA = cv.Schema({})


async def to_code(config: ConfigType) -> None:
    """Nothing to generate: the component is a header."""
