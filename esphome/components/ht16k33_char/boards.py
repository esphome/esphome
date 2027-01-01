"""Board layouts, written for the right-side-up board; the flipped variant is derived."""

from dataclasses import dataclass, replace
from enum import Enum

DIGITS_PER_CHIP = 4


class WIRING_TYPE(Enum):
    ADAFRUIT = 0
    SPARKFUN = 1


# Defines which segments to light for ASCII characters from ' ' to '~'.
#  Some characters that do not display correctly are omitted. These are
#  defined using the Adafruit wiring definition, and are the same for
#  all devices. Different wiring types are handles by modifying the font
#  before writing it to the ESP.

# fmt: off
SEVEN_SEGMENT_FONT = (
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  # space ! " # $ % & '
    0x39, 0x0F, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00,  # ( ) * + , - . /
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07,  # 0 1 2 3 4 5 6 7
    0x7F, 0x6F, 0x00, 0x00, 0x00, 0x48, 0x00, 0x00,  # 8 9 : ; < = > ?
    0x00, 0x77, 0x00, 0x39, 0x00, 0x79, 0x71, 0x3D,  # @ A B C D E F G
    0x76, 0x30, 0x0E, 0x00, 0x38, 0x00, 0x37, 0x3F,  # H I J K L M N O
    0x73, 0x00, 0x00, 0x6D, 0x00, 0x3E, 0x00, 0x00,  # P Q R S T U V W
    0x00, 0x6E, 0x00, 0x39, 0x00, 0x0F, 0x00, 0x08,  # X Y Z [ \ ] ^ _
    0x00, 0x00, 0x7C, 0x58, 0x5E, 0x00, 0x00, 0x00,  # ` a b c d e f g
    0x74, 0x10, 0x0C, 0x00, 0x18, 0x00, 0x54, 0x5C,  # h i j k l m n o
    0x00, 0x00, 0x50, 0x00, 0x78, 0x1C, 0x00, 0x00,  # p q r s t u v w
    0x00, 0x00, 0x00, 0x39, 0x30, 0x0F, 0x00,        # x y z { | } ~
)

FOURTEEN_SEGMENT_FONT = (
    0x0000, 0x0006, 0x0220, 0x12CE, 0x12ED, 0x0C24, 0x235D, 0x0400,  # space ! " # $ % & '
    0x2400, 0x0900, 0x3FC0, 0x12C0, 0x0800, 0x00C0, 0x0000, 0x0C00,  # ( ) * + , - . /
    0x0C3F, 0x0006, 0x00DB, 0x008F, 0x00E6, 0x2069, 0x00FD, 0x1401,  # 0 1 2 3 4 5 6 7
    0x00FF, 0x00EF, 0x1200, 0x0A00, 0x2400, 0x00C8, 0x0900, 0x1083,  # 8 9 : ; < = > ?
    0x02BB, 0x00F7, 0x128F, 0x0039, 0x120F, 0x00F9, 0x0071, 0x00BD,  # @ A B C D E F G
    0x00F6, 0x1200, 0x001E, 0x2470, 0x0038, 0x0536, 0x2136, 0x003F,  # H I J K L M N O
    0x00F3, 0x203F, 0x20F3, 0x00ED, 0x1201, 0x003E, 0x0C30, 0x2836,  # P Q R S T U V W
    0x2D00, 0x1500, 0x0C09, 0x0039, 0x2100, 0x000F, 0x0023, 0x0008,  # X Y Z [ \ ] ^ _
    0x0100, 0x1058, 0x2078, 0x00D8, 0x088E, 0x0858, 0x0071, 0x018F,  # ` a b c d e f g
    0x1070, 0x1000, 0x000E, 0x3600, 0x0030, 0x10D4, 0x1050, 0x00DC,  # h i j k l m n o
    0x0471, 0x20E3, 0x0050, 0x2088, 0x0078, 0x001C, 0x2004, 0x2814,  # p q r s t u v w
    0x28C0, 0x028E, 0x0848, 0x0949, 0x1200, 0x2489, 0x00C0,          # x y z { | } ~
)
# fmt: on

# Defines where each bit is mapped to when the board is flipped. The
#  element index is the bit number in the right-side-up state, and the element value
#  is what bit it is mapped to in the upside-down state.
SEVEN_SEGMENT_FLIP = (3, 4, 5, 0, 1, 2, 6)
FOURTEEN_SEGMENT_FLIP = (3, 4, 5, 0, 1, 2, 7, 6, 13, 12, 11, 10, 9, 8)

# Defines how to convert marks when generating the flipped device.
#  Ex: a decimal point reads as an apostrophe and the reverse
FLIPPED_MARK = {".": "'", "'": ".", ":": ":"}


@dataclass(frozen=True)
class Mark:
    """Mark is a character that lights a separate LED instead of the normal segments.
       This is typically a period or colon.

    `char`: the character to represent the mark
    `position`: The digit it sits in front of, 0 to DIGITS_PER_CHIP. Note that this is
                allowed to be one higher than the number of actual digits on the display.
                This is to allow for the case where there is a mark after the last digit.
    `ram`: The ram byte that controls the LED
    `bits` The bit(s) that should be set to light the LED.
    """

    char: str
    position: int
    ram: int
    bits: int


@dataclass(frozen=True)
class Board:
    # The font table for the device in the right-side-up state. This should be one of
    #  the two font tables defined above. If the device is wired differently than the
    #  default, it will be handled later.
    font: tuple[int, ...]

    # An array that defines where each bit is mapped to when the board is flipped. The
    #  element index is the bit number in the right-side-up state, and the element value
    #  is what bit it is mapped to in the upside-down state.
    #    Ex: flip[0]=3 maps the first bit of the right-side-up font to the fourth bit when
    #        upside-down
    flip: tuple[int, ...]

    # Defines the display buffer location of each digit on the display. Index 0 is the
    #  leftmost digit when the device is right-side-up.
    #   - For devices that use a common drain for each digit (the Adafruit devices), this
    #     defines the display buffer location of the lower byte of the common drain.
    #   - For the Sparfun devices, The same display buffer bytes are used for all digits.
    #     In this case, this variable defines the bit offset of each display buffer address
    #     for that digit.
    digits: tuple[int, ...]

    # A list of all valid marks on the device
    marks: tuple[Mark, ...] = ()

    # A shortcut to define a decimal mark in front of each digit.
    #  - The first value of the tuple is the offset from the display buffer byte address
    #    defined by `digits` above.
    #  - The second value of the tuple is the byte of display buffer ram to set.
    # Note: this is a shortcut only, the decimal points can also be defined directly in
    # the list of marks.
    decimal_point: tuple[int, int] | None = None

    # Defines if the device uses wide (16-bit) font definitions. True for 14 segment
    #  devices, false for 7 segment devices.
    wide: bool = False

    # Defines if the device is flipped. This should always be set to false when defining
    #  a new device. It is set automatically and used by the python code to correctly flip
    #  the font table and added characters.
    is_flipped: bool = False

    # Defines the wiring type. Used to make a distinction between the different types
    #  of devices.
    wiring_type: int = WIRING_TYPE.ADAFRUIT

    # Converts the segments definition in the font and added character arrays to the correct format for the given board.
    def format_segments(self, input_code):
        if self.wiring_type is WIRING_TYPE.SPARKFUN:
            # Sparkfun boards switch segments L and N vs the Adafruit wiring. Since we are using the Adafruit wiring
            #  arrangement as standard, we need to switch the segments for the Sparkfun font table.
            tempval = input_code
            if ((tempval & 0x0800) != 0x0000) and ((tempval & 0x2000) == 0x0000):
                # Segment L is lit, need to switch to segment N
                tempval = (tempval | 0x2000) & ~(0x0800)
            elif ((tempval & 0x2000) != 0x0000) and ((tempval & 0x0800) == 0x0000):
                # Segment N is lit, need to switch to segment L
                tempval = (tempval | 0x0800) & ~(0x2000)
            return tempval
        return input_code

    # Returns a list of all marks defined for this device.
    def all_marks(self) -> tuple[Mark, ...]:
        if self.decimal_point is None:
            return self.marks
        offset, bits = self.decimal_point
        points = tuple(
            Mark(".", digit + 1, ram + offset, bits)
            for digit, ram in enumerate(self.digits)
        )
        return points + self.marks

    # Flips the bits of a character defined in the font or added character list. Used to convert
    #  the font for upside-down devices.
    def flip_glyph(self, glyph: int) -> int:
        return sum(1 << to for bit, to in enumerate(self.flip) if glyph >> bit & 1)

    # Converts the `font`, `digits`, and `marks` variables for the upside-down device.
    def flipped(self) -> "Board":
        return replace(
            self,
            font=tuple(self.flip_glyph(glyph) for glyph in self.font),
            digits=self.digits[::-1],
            marks=tuple(
                Mark(FLIPPED_MARK[m.char], DIGITS_PER_CHIP - m.position, m.ram, m.bits)
                for m in self.all_marks()
            ),
            decimal_point=None,
            is_flipped=True,
        )


# Adafruit 7 segment .56" displays
#  Decimal point after each digit, colon between digit 2 and 3.
#   - Product Link: https://www.adafruit.com/product/878
#   - Schematic: https://learn.adafruit.com/assets/108790
#   - Display Datasheet: https://cdn-shop.adafruit.com/datasheets/865datasheet.pdf
ADAFRUIT_7_SEG_056IN = Board(
    font=SEVEN_SEGMENT_FONT,
    flip=SEVEN_SEGMENT_FLIP,
    digits=(0, 2, 6, 8),
    marks=(Mark(":", 2, 4, 0x02),),
    decimal_point=(0, 0x80),
    wiring_type=WIRING_TYPE.ADAFRUIT,
)

# Adafruit 7 segment 1.2" displays
#  Colon before the first digit and between digit 2 and 3. Dot at the top before digit 4.
#  The two dots of the colon before digit 1 can be lit independently.
#   - Product Link: https://www.adafruit.com/product/1270
#   - Schematic: https://learn.adafruit.com/assets/122068
#   - Display Datasheet: https://cdn-shop.adafruit.com/datasheets/1264datasheet.pdf
ADAFRUIT_7_SEG_12IN = Board(
    font=SEVEN_SEGMENT_FONT,
    flip=SEVEN_SEGMENT_FLIP,
    digits=(0, 2, 6, 8),
    marks=(
        Mark(":", 0, 4, 0x0C),
        Mark(":", 2, 4, 0x02),
        Mark("'", 0, 4, 0x04),
        Mark(".", 0, 4, 0x08),
        Mark("'", 3, 4, 0x10),
    ),
    wiring_type=WIRING_TYPE.ADAFRUIT,
)

# Adafruit 14 segment .56" displays
#  Period after each digit, no colons.
#   - Product Link: https://www.adafruit.com/product/1911
#   - Schematic: https://learn.adafruit.com/assets/114463
#   - Display Datasheet: https://cdn-shop.adafruit.com/datasheets/CID2379.pdf
ADAFRUIT_14_SEG = Board(
    font=FOURTEEN_SEGMENT_FONT,
    flip=FOURTEEN_SEGMENT_FLIP,
    digits=(0, 2, 4, 6),
    decimal_point=(1, 0x40),
    wide=True,
    wiring_type=WIRING_TYPE.ADAFRUIT,
)

# Sparkfun 14 segment QWIIC displays
#  Colon between digits 2 and 3, period after digit 3.
#   - Product Link: https://www.sparkfun.com/sparkfun-qwiic-alphanumeric-display-red.html
#   - Schematic: https://cdn.sparkfun.com/assets/c/7/2/8/a/Qwiic_Alphanumeric_Display.pdf
#   - Display Datasheet: https://cdn.sparkfun.com/assets/c/8/7/2/5/VK16K33Datasheet.pdf
SPARKFUN_14_SEG = Board(
    font=FOURTEEN_SEGMENT_FONT,
    flip=FOURTEEN_SEGMENT_FLIP,
    digits=(0, 1, 2, 3),
    marks=(
        Mark(":", 2, 1, 0x01),
        Mark(".", 3, 3, 0x01),
    ),
    wide=True,
    wiring_type=WIRING_TYPE.SPARKFUN,
)

# Note: if another board is added, it will need to be added to the list below. The string
#  in the dictionary below is the name of the board that the user will use in the YAML
#  config. A flipped version with '_FLIPPED' appended to the name is automatically added
#  to the board list also.
BOARDS: dict[str, Board] = {}
for _name, _board in {
    "ADAFRUIT_7_SEG_.56IN": ADAFRUIT_7_SEG_056IN,
    "ADAFRUIT_7_SEG_1.2IN": ADAFRUIT_7_SEG_12IN,
    "ADAFRUIT_14_SEG": ADAFRUIT_14_SEG,
    "SPARKFUN_14_SEG": SPARKFUN_14_SEG,
}.items():
    BOARDS[_name] = _board
    BOARDS[f"{_name}_FLIPPED"] = _board.flipped()
