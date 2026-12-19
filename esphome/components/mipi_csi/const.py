"""Configuration keys used by the `mipi_csi` component."""

from esphome.components.const import (  # noqa: F401 (kept importable from here)
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
)

CONF_EXTERNAL_CLOCK = "external_clock"
CONF_HORIZONTAL_FLIP = "horizontal_flip"
CONF_ON_IMAGE = "on_image"
CONF_ON_STREAM_START = "on_stream_start"
CONF_ON_STREAM_STOP = "on_stream_stop"
CONF_POWER_PIN = "power_pin"
CONF_SCCB_FREQUENCY = "sccb_frequency"
CONF_VERTICAL_FLIP = "vertical_flip"
