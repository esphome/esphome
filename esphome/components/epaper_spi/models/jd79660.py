import esphome.codegen as cg
from esphome.components.mipi import flatten_sequence
import esphome.config_validation as cv
from esphome.const import CONF_BUSY_PIN, CONF_RESET_PIN
from esphome.core import ID

from ..display import CONF_INIT_SEQUENCE_ID
from . import EpaperModel


class JD79660(EpaperModel):
    class_name = "EPaperJD79660"
    source_files = ("epaper_spi_jd79660.cpp",)

    def __init__(self, name, class_name=None, fast_update=None, **kwargs):
        # Only a fast_update sequence lets the driver do anything but a full refresh
        kwargs.setdefault("partial_update", fast_update is not None)
        super().__init__(name, class_name=class_name, **kwargs)
        self.fast_update = fast_update

    def option(self, name, fallback=cv.UNDEFINED) -> cv.Optional | cv.Required:
        # Validate required pins, as C++ code will assume existence
        if name in (CONF_RESET_PIN, CONF_BUSY_PIN):
            return cv.Required(name)

        # Delegate to parent
        return super().option(name, fallback)

    def get_constructor_args(self, config) -> tuple:
        # Resembles init_sequence handling for fast_update config
        if self.fast_update is None:
            fast_update = cg.nullptr, 0
        else:
            flat_fast_update = flatten_sequence(self.fast_update)
            fast_update = (
                cg.static_const_array(
                    ID(
                        config[CONF_INIT_SEQUENCE_ID].id + "_fast_update", type=cg.uint8
                    ),
                    flat_fast_update,
                ),
                len(flat_fast_update),
            )
        return (*fast_update,)


jd79660 = JD79660(
    "jd79660",
    # Specified refresh times are ~20s (full) or ~15s (fast) due to BWRY.
    # So disallow low update intervals (with safety margin), to avoid e.g. FSM update loops.
    # Even less frequent intervals (min/h) highly recommended to optimize lifetime!
    minimum_update_interval="30s",
    # SPI rate: From spec comparisons, IC should allow SCL write cycles up to 10MHz rate.
    # Existing code samples also prefer 10MHz. So justifies as default.
    # Decrease value further in user config if needed (e.g. poor cabling).
    data_rate="10MHz",
    # No need to set optional reset_duration:
    # Code requires multistep reset sequence with precise timings
    # according to data sheet or samples.
)

# Waveshare 1.54-G
#
# Device may have specific factory provisioned MTP content to facilitate vendor register features like fast init.
# Vendor specific init derived from vendor sample code
# <https://github.com/waveshareteam/e-Paper/blob/master/E-paper_Separate_Program/1in54_e-Paper_G/ESP32/EPD_1in54g.cpp>
# Compatible MIT license, see esphome/LICENSE file.
#
# fmt: off
jd79660.extend(
    "Waveshare-1.54in-G",
    width=200,
    height=200,

    initsequence=(
        (0x4D, 0x78,),
        (0x00, 0x0F, 0x29,),
        (0x06, 0x0d, 0x12, 0x30, 0x20, 0x19, 0x2a, 0x22,),
        (0x50, 0x37,),
        (0x61, 200 // 256, 200 % 256, 200 // 256, 200 % 256,),  # RES: 200x200 fixed
        (0xE9, 0x01,),
        (0x30, 0x08,),
        # Power On (0x04): Must be early part of init seq = Disabled later!
        (0x04,),
    ),
    fast_update=(
        (0xE0, 0x02,),
        (0xE6, 0x5D,),
        (0xA5, 0x00,),
    ),
)

# Waveshare 2.13-G (V2 hardware/init revision, PCB marked "rev 2.1" or later)
#
# Vendor init derived from vendor sample code
# <https://github.com/waveshareteam/e-Paper/blob/master/E-paper_Separate_Program/2in13_e-Paper_G/ESP32/EPD_2in13g_V2.cpp>
# Compatible MIT license, see esphome/LICENSE file.
#
# Note: busy pin uses LOW=busy, HIGH=idle. Configure with inverted: true in YAML.
# Note: panel is 122px wide, but vendor code declares the TRES register as a fixed
# 124 on this revision. width=124 is declared here (rather than 122) purely so the
# transferred bytes-per-row matches what the vendor init tells the IC to expect; the
# extra 2 columns fall outside the visible glass. The model width must equal the
# TRES value in initsequence, so overriding dimensions: in YAML brings the shear back.
#
# fmt: off
jd79660.extend(
    "Waveshare-2.13in-G",
    width=124,
    height=250,

    initsequence=(
        (0x61, 0x00, 0x7C, 0x00, 0xFA,),  # TRES: 124x250 fixed (124 = TRES stride value)
        (0xE9, 0x01,),
        # Power On (0x04): Must be early part of init seq = Disabled later!
        (0x04,),
    ),
    fast_update=(
        (0xE0, 0x02,),
        (0xE6, 0x5A,),
        (0xA5,),
    ),
)

# Waveshare 7.5-H
#
# Vendor init derived from vendor sample code
# <https://github.com/waveshareteam/e-Paper/blob/master/E-paper_Separate_Program/7in5_e-Paper_H/ESP32/EPD_7in5h.cpp>
# Compatible MIT license, see esphome/LICENSE file.
#
# Note: busy pin uses LOW=busy, HIGH=idle. Configure with inverted: true in YAML.
#
# fmt: off
jd79660.extend(
    "Waveshare-7.5in-H",
    width=800,
    height=480,

    initsequence=(
        (0x00, 0x0F, 0x29,),
        (0x06, 0x0F, 0x8B, 0x93, 0xA1,),
        (0x41, 0x00,),
        (0x50, 0x37,),
        (0x60, 0x02, 0x02,),
        (0x61, 800 // 256, 800 % 256, 480 // 256, 480 % 256,),  # RES: 800x480
        (0x62, 0x98, 0x98, 0x98, 0x75, 0xCA, 0xB2, 0x98, 0x7E,),
        (0x65, 0x00, 0x00, 0x00, 0x00,),
        (0xE7, 0x1C,),
        (0xE3, 0x00,),
        (0xE9, 0x01,),
        (0x30, 0x08,),
        # Power On (0x04): Must be early part of init seq = Disabled later!
        (0x04,),
    ),
)

# Good Display GDEY0213F51
#
# Panel: 2.13" BWYR (4-color) e-paper, 122x250, controller JD79661
# Init derived from Good Display sample
# <https://www.good-display.com/companyfile/1047.html>
# Cross-checked against GxEPD2_213c_GDEY0213F51
# <https://github.com/ZinggJM/GxEPD2/blob/master/src/epd4c/GxEPD2_213c_GDEY0213F51.cpp>
#
# Note: busy pin uses LOW=busy, HIGH=idle.
#
# fmt: off
gdey0213f51 = jd79660.extend(
    "goodisplay-gdey0213f51-2.13",
    width=128,
    height=250,

    initsequence=(
        (0x4D, 0x78,),
        (0x00, 0x0F, 0x29,),  # PSR
        (0x01, 0x07, 0x00,),  # PWRR
        (0x03, 0x10, 0x54, 0x44,),  # POFS
        (0x06, 0x05, 0x00, 0x3F, 0x0A, 0x25, 0x12, 0x1A,),  # BTST_P
        (0x50, 0x37,),  # CDI
        (0x60, 0x02, 0x02,),  # TCON
        (0x61, 128 // 256, 128 % 256, 250 // 256, 250 % 256,),  # TRES: 128x250 fixed
        (0xE7, 0x1C,),
        (0xE3, 0x22,),
        (0xB4, 0xD0,),
        (0xB5, 0x03,),
        (0xE9, 0x01,),
        (0x30, 0x08,),
        # Power On (0x04): Must be early part of init seq = Disabled later!
        (0x04,),
    ),
)

# Waveshare 2.13-G (V1 hardware/init revision, older stock): the same panel and init as the Good
# Display entry above, byte for byte, so it only adds the name. Vendor sample:
# <https://github.com/waveshareteam/e-Paper/blob/master/E-paper_Separate_Program/2in13_e-Paper_G/ESP32/EPD_2in13g.cpp>
# Compatible MIT license, see esphome/LICENSE file.
#
# Note: busy pin uses LOW=busy, HIGH=idle. Configure with inverted: true in YAML.
# Note: width=128 is the TRES value the init sequence programs, not the 122 visible columns; overriding
# dimensions: in YAML shears the image. Not tested on V1 hardware.
gdey0213f51.extend("Waveshare-2.13in-G-V1")

# Waveshare 4.2-G
#
# Vendor init derived from vendor sample code
# <https://github.com/waveshareteam/e-Paper/blob/master/E-paper_Separate_Program/4in2_e-Paper_G/ESP32/EPD_4in2g.cpp>
# Compatible MIT license, see esphome/LICENSE file.
#
# Note: busy pin uses LOW=busy, HIGH=idle. Configure with inverted: true in YAML.
# Note: no fast_update sequence is known for this panel, so only full refreshes are done.
#
# fmt: off
jd79660.extend(
    "Waveshare-4.2in-G",
    width=400,
    height=300,

    initsequence=(
        (0x4D, 0x78,),
        (0x00, 0x0F, 0x29,),  # PSR
        (0x06, 0x0D, 0x12, 0x24, 0x25, 0x12, 0x29, 0x10,),  # BTST
        (0x30, 0x08,),  # PLL
        (0x50, 0x37,),  # CDI
        (0x61, 400 // 256, 400 % 256, 300 // 256, 300 % 256,),  # TRES: 400x300
        (0xAE, 0xCF,),
        (0xB0, 0x13,),
        (0xBD, 0x07,),
        (0xBE, 0xFE,),
        (0xE9, 0x01,),
        # Power On (0x04): Must be early part of init seq = Disabled later!
        (0x04,),
    ),
)
