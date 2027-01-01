"""Pixel conversion and nearest-neighbour sampling for a model's image input.

Library-only component: a header for the components that fill a model's image input.
"""

import esphome.config_validation as cv
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "image_fill"

# Header only: the components that fill an image input load it.
CONFIG_SCHEMA = cv.Schema({})


async def to_code(config: ConfigType) -> None:
    """Nothing to generate: the component is a header."""
