"""E-paper displays using the UC8179 controller.

Supported models:
- waveshare-7.5in-v2: 7.5" mono display, 800x480 pixels (EPD_7in5_V2)
- waveshare-7.5in-v2-gray4: the same panel in four-level grayscale, using the
  panel's built-in grayscale waveform. Not every panel has it, including at
  least one bought in 2024; those show only black and white.
- goodisplay-gdew075t7-7.5: Good Display GDEW075T7, the same 7.5" 800x480
  panel, also sold by Seeed as 075BN-T7-D2
- seeed-reterminal-e1001: Seeed reTerminal E1001, which uses the same
  7.5" 800x480 panel on an integrated ESP32-S3 board
- goodisplay-gdey0583t81-5.83: Good Display GDEY0583T81 5.83" mono display,
  648x480 pixels, also sold by Seeed as 0583BN-T81-D2

Panel configuration and power-on (0x04) are both sent during the INITIALISE
state; the state machine's built-in busy wait then covers the power-on delay
before the waveform/mode registers and image data are transferred.

The monochrome models support fast full and partial refresh: set
``full_update_every`` greater than 1 to enable it. Every
``full_update_every``-th update is a fast full refresh, with partial refreshes
in between. The gray4 model has no partial waveform and always does a full
refresh.
"""

from typing import Any

from esphome.const import CONF_DATA_RATE

from . import EpaperModel, ultrachip_resolution


class UC8179(EpaperModel):
    """EpaperModel class for monochrome displays using the UC8179 controller."""

    class_name = "EPaperUC8179"
    source_files = (
        "epaper_spi_ultrachip.cpp",
        "epaper_spi_uc8179.cpp",
    )

    def __init__(
        self,
        name: str,
        class_name: str | None = None,
        data_rate: str = "10MHz",
        **defaults: Any,
    ) -> None:
        defaults.setdefault(CONF_DATA_RATE, data_rate)
        defaults.setdefault("partial_update", True)
        super().__init__(name, class_name=class_name, **defaults)

    def get_init_sequence(self, config: dict) -> tuple:
        """Generate the initialization sequence for UC8179 mono displays.

        Panel configuration only — the driver appends power-on (0x04) at the
        end of the INITIALISE state, and the state machine busy-waits for it
        to complete before the data transfer starts.
        """
        width, height = self.get_dimensions(config)
        return (
            # POWER SETTING
            (0x01, 0x07, 0x07, 0x3F, 0x3F),
            # BOOSTER SOFT START
            (0x06, 0x17, 0x17, 0x28, 0x17),
            # PANEL SETTING (black/white mode, LUT from OTP)
            (0x00, 0x1F),
            # RESOLUTION SETTING (width x height)
            ultrachip_resolution(width, height),
            # DUAL SPI MODE (disabled)
            (0x15, 0x00),
            # VCOM AND DATA INTERVAL SETTING
            (0x50, 0x10, 0x07),
            # TCON SETTING
            (0x60, 0x22),
        )


uc8179 = UC8179("uc8179")

# Waveshare 7.5" V2 mono (EPD_7in5_V2) — 800x480, UC8179 controller
waveshare_7_5_v2 = uc8179.extend(
    "waveshare-7.5in-v2",
    width=800,
    height=480,
)

# Four-level grayscale using the panel's OTP waveform (EPD_7IN5_V2_Init_4Gray). Also fits the
# GDEY075T7 panel used by the TRMNL 7.5" kits. The waveform has no partial form.
waveshare_7_5_v2.extend(
    "waveshare-7.5in-v2-gray4",
    class_name="EPaperUC8179Gray4",
    source_files=(
        "epaper_spi_ultrachip.cpp",
        "epaper_spi_uc8179.cpp",
        "epaper_spi_uc8179_gray4.cpp",
    ),
    partial_update=False,
    # each plane byte is built from two whole buffer bytes
    width_multiple=8,
)
# Good Display GDEW075T7, 7.5" mono 800x480, UC8179; the panel used in the Waveshare 7.5" V2.
# Replaces the waveshare_epaper models 7.50inv2 and 7.50inv2p (use full_update_every for partial updates).
goodisplay_gdew075t7 = waveshare_7_5_v2.extend("goodisplay-gdew075t7-7.5")

# Name printed on the panel's label as sold by Seeed
goodisplay_gdew075t7.extend("075bn-t7-d2")

# Good Display GDEY0583T81, 5.83" mono 648x480, UC8179; also sold by Seeed as 0583BN-T81-D2.
# Replaces the waveshare_epaper model gdey0583t81. Busy is low while busy, so set inverted: true.
goodisplay_gdey0583t81 = uc8179.extend(
    "goodisplay-gdey0583t81-5.83",
    width=648,
    height=480,
)

# Name printed on the panel's label as sold by Seeed
goodisplay_gdey0583t81.extend("0583bn-t81-d2")

# Seeed reTerminal E1001 — 7.5" mono e-paper (800x480), same panel as the
# Waveshare 7.5" V2, driven by an integrated ESP32-S3 board
waveshare_7_5_v2.extend(
    "seeed-reterminal-e1001",
    cs_pin=10,
    dc_pin=11,
    reset_pin=12,
    busy_pin={
        "number": 13,
        "inverted": True,
        "mode": {
            "input": True,
            "pullup": True,
        },
    },
)
