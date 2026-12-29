"""Board layouts, written for the right-side-up board; the flipped variant is derived."""

from dataclasses import dataclass, replace

DIGITS_PER_CHIP = 4

WIRING_TYPE_ADAFRUIT = 0
WIRING_TYPE_SPARKFUN = 1

# Fonts cover printable ASCII, ' ' to '~', with segment bits from bit 0:
# 7 segment:  A B C D E F G
# 14 segment: A B C D E F G1 G2 H J K L M N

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

# Where each segment bit lands when the board is turned upside down
SEVEN_SEGMENT_FLIP = (3, 4, 5, 0, 1, 2, 6)
FOURTEEN_SEGMENT_FLIP = (3, 4, 5, 0, 1, 2, 7, 6, 13, 12, 11, 10, 9, 8)
# Upside down, a decimal point reads as an apostrophe and the reverse
FLIPPED_MARK = {".": "'", "'": ".", ":": ":"}


@dataclass(frozen=True)
class Mark:
    """A character that lights a separate LED instead of taking a digit.

    `position`: The digit it sits in front of, 0 to DIGITS_PER_CHIP
    `ram`: The ram byte that controls the LED
    `bits` The bit(s) that should be set to light the LED.
    """

    char: str
    position: int
    ram: int
    bits: int


@dataclass(frozen=True)
class Board:
    font: tuple[int, ...]
    flip: tuple[int, ...]

    # Display RAM byte of each digit, left to right
    digits: tuple[int, ...]
    marks: tuple[Mark, ...] = ()
    # A decimal point after every digit: the offset from the digit's byte and its bits
    decimal_point: tuple[int, int] | None = None
    wide: bool = False
    is_flipped: bool = False
    wiring_type: int = 0

    # converts the segments definition in the font and added character arrays to the correct format for the given board.
    def format_segments(self, input_code):
        if self.wiring_type is WIRING_TYPE_SPARKFUN:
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

    def all_marks(self) -> tuple[Mark, ...]:
        if self.decimal_point is None:
            return self.marks
        offset, bits = self.decimal_point
        points = tuple(
            Mark(".", digit + 1, ram + offset, bits)
            for digit, ram in enumerate(self.digits)
        )
        return points + self.marks

    def flip_glyph(self, glyph: int) -> int:
        return sum(1 << to for bit, to in enumerate(self.flip) if glyph >> bit & 1)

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


ADAFRUIT_7_SEG_056IN = Board(
    font=SEVEN_SEGMENT_FONT,
    flip=SEVEN_SEGMENT_FLIP,
    digits=(0, 2, 6, 8),
    marks=(Mark(":", 2, 4, 0x02),),
    decimal_point=(0, 0x80),
    wiring_type=WIRING_TYPE_ADAFRUIT,
)
# No decimal points; byte 4 holds the centre colon and three dots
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
    wiring_type=WIRING_TYPE_ADAFRUIT,
)
ADAFRUIT_14_SEG = Board(
    font=FOURTEEN_SEGMENT_FONT,
    flip=FOURTEEN_SEGMENT_FLIP,
    digits=(0, 2, 4, 6),
    decimal_point=(1, 0x40),
    wide=True,
    wiring_type=WIRING_TYPE_ADAFRUIT,
)

SPARKFUN_14_SEG = Board(
    font=FOURTEEN_SEGMENT_FONT,
    flip=FOURTEEN_SEGMENT_FLIP,
    digits=(0, 1, 2, 3),
    marks=(
        Mark(":", 2, 1, 0x01),
        Mark(".", 3, 3, 0x01),
    ),
    wide=True,
    wiring_type=WIRING_TYPE_SPARKFUN,
)

# TODO: Move the name of the board to the class?
BOARDS: dict[str, Board] = {}
for _name, _board in {
    "ADAFRUIT_7_SEG_.56IN": ADAFRUIT_7_SEG_056IN,
    "ADAFRUIT_7_SEG_1.2IN": ADAFRUIT_7_SEG_12IN,
    "ADAFRUIT_14_SEG": ADAFRUIT_14_SEG,
    "SPARKFUN_14_SEG": SPARKFUN_14_SEG,
}.items():
    BOARDS[_name] = _board
    BOARDS[f"{_name}_FLIPPED"] = _board.flipped()
