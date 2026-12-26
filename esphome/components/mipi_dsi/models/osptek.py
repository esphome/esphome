from esphome.components.mipi import CASET, PAGESEL, RASET, SLPOUT, WRCTRLD, delay
from esphome.const import CONF_MIRROR_X

from . import DsiDriverChip

# fmt: off

# 2.0" 460x460 AMOLED module with a CO5300 controller
# Source for parameters and initsequence, and product page:
#   https://github.com/osptek/display-amoled-2inch-460x460/tree/main/versions/AM200MT460460FLS2
DsiDriverChip(
    "OSPTEK-AM200MT460460FLS2",
    width=460,
    height=460,
    hsync_back_porch=72,
    hsync_pulse_width=4,
    hsync_front_porch=32,
    vsync_back_porch=4,
    vsync_pulse_width=2,
    vsync_front_porch=6,
    pclk_frequency="8MHz",
    lanes=1,
    lane_bit_rate="320Mbps",
    color_order="RGB",
    brightness=0xCC,
    # The CO5300 ignores the vertical axis flip bit
    transforms={CONF_MIRROR_X},
    # The controller takes 120 ms to leave sleep mode, so SLPOUT is in the init sequence with its own delay
    no_slpout=True,
    initsequence=[
        # The controller ignores commands sent too soon after the reset
        delay(120),
        (PAGESEL, 0x00),
        (WRCTRLD, 0x20),  # Brightness control on
        (CASET, 0x00, 0x0A, 0x01, 0xD5),  # Columns 10 to 469
        (RASET, 0x00, 0x00, 0x01, 0xCB),  # Rows 0 to 459
        (SLPOUT,),
        delay(120),
    ],
)
