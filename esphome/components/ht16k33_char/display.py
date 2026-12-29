import esphome.codegen as cg
from esphome.components import display, i2c
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_DEVICE, CONF_ID, CONF_INTENSITY
from esphome.types import ConfigType

from .boards import BOARDS, Board

DEPENDENCIES = ["i2c"]
AUTO_LOAD = ["unicode"]

CONF_MAX_BUFFER_LENGTH = "max_buffer_length"
CONF_SECONDARY_DISPLAYS = "secondary_displays"
CONF_ADD_CHARACTERS = "add_characters"

# Addresses 0x70 to 0x77: the primary plus seven
MAX_SECONDARY_DISPLAYS = 7

# Defines the maximum allowable message length.
#  This is also used to size the buffer for printf type functions in the .cpp.
#  FORMAT_BUFFER_SIZE in ht16k33_char.cpp is one more
MAX_BUFFER_LENGTH = 64

ht16k33_char_ns = cg.esphome_ns.namespace("ht16k33_char")
HT16K33CharDisplay = ht16k33_char_ns.class_(
    "HT16K33CharDisplay", cg.PollingComponent, i2c.I2CDevice
)
HT16K33CharDisplayRef = HT16K33CharDisplay.operator("ref")

Layout = ht16k33_char_ns.struct("Layout")

_request_secondary_slot = cg.slot_counter("HT16K33_CHAR_SECONDARY_COUNT")


def glyph_character(value: object) -> str:
    """One character the glyph table can hold; a plain function, as the schema builder needs for a key."""
    value = cv.string_strict(value)
    # 0 ends the table and can never be printed
    if len(value) != 1 or not 0 < ord(value) <= 0xFFFF:
        raise cv.Invalid("Expected one character from U+0001 to U+FFFF")
    return value


SECONDARY_DISPLAY_SCHEMA = cv.Schema({cv.Required(CONF_ADDRESS): cv.i2c_address})


def _validate(config: ConfigType) -> ConfigType:
    addresses = [config[CONF_ADDRESS]] + [
        conf[CONF_ADDRESS] for conf in config.get(CONF_SECONDARY_DISPLAYS, [])
    ]
    if len(set(addresses)) != len(addresses):
        raise cv.Invalid("Every display needs its own address")

    board = BOARDS[config[CONF_DEVICE]]
    marks = {mark.char for mark in board.all_marks()}
    limit = 0xFFFF if board.wide else 0xFF
    # Verify that the added characters are valid for this board.
    for char, segments in config.get(CONF_ADD_CHARACTERS, {}).items():
        if char in marks:
            # The added character conflicts with a mark (typically '.', ':', or ''')
            raise cv.Invalid(
                f'"{char}" lights a dot on this board and cannot be redefined',
                [CONF_ADD_CHARACTERS, char],
            )
        if segments > limit:
            # The added character is too long.
            raise cv.Invalid(
                f"This board takes segments up to size {limit:#x}",
                [CONF_ADD_CHARACTERS, char],
            )
    return config


CONFIG_SCHEMA = cv.All(
    display.BASIC_DISPLAY_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(HT16K33CharDisplay),
            cv.Required(CONF_DEVICE): cv.one_of(*BOARDS, upper=True),
            cv.Optional(CONF_MAX_BUFFER_LENGTH, default=8): cv.int_range(
                min=4, max=MAX_BUFFER_LENGTH
            ),  # TODO: set default max buffer length to 4*number of chips? 8 is only really good for one or two chips
            cv.Optional(CONF_INTENSITY, default=15): cv.int_range(min=0, max=15),
            cv.Optional(CONF_SECONDARY_DISPLAYS): cv.All(
                cv.ensure_list(SECONDARY_DISPLAY_SCHEMA),
                cv.Length(max=MAX_SECONDARY_DISPLAYS),
            ),
            cv.Optional(CONF_ADD_CHARACTERS): cv.Schema(
                {glyph_character: cv.hex_uint16_t}
            ),
        }
    )
    .extend(cv.polling_component_schema("10s"))
    .extend(i2c.i2c_device_schema(0x70)),
    _validate,
)

"""Emit the flash tables for one board; displays with the same board share them."""


def board_layout(board: Board) -> cg.MockObj:
    # Create the font table. If the board is wide, split the 16-bit font definition into two 8-bit words.
    font = []
    if board.wide:
        cg.add_define("USE_HT16K33_CHAR_WIDE_FONT")
        for glyph in board.font:
            font.extend(board.format_segments(glyph).to_bytes(2, "little"))
    else:
        font = [board.format_segments(glyph) for glyph in board.font]

    # Create the list of marks, 0 ends the list.
    marks = [
        ord(m.char) | m.position << 8 | m.ram << 16 | m.bits << 24
        for m in board.all_marks()
    ]
    return cg.shared_progmem_array(
        "ht16k33_char_layout",
        Layout,
        [
            cg.StructInitializer(
                Layout,
                ("font", cg.shared_progmem_array("ht16k33_char_font", cg.uint8, font)),
                (
                    "marks",
                    cg.shared_progmem_array(
                        "ht16k33_char_marks", cg.uint32, marks + [0]
                    ),
                ),
                ("digits", board.digits),
                ("wide", board.wide),
                ("wiring_type", board.wiring_type),
            )
        ],
    )


async def to_code(config: ConfigType) -> None:
    capacity = config[CONF_MAX_BUFFER_LENGTH]
    # Room for the terminator
    message = cg.static_buffer(config[CONF_ID], cg.char, capacity + 1)
    var = cg.new_Pvariable(
        config[CONF_ID],
        message,  # TODO: Put cg.RawExpression around this? what does that do?
        capacity,
        config[CONF_INTENSITY],
        board_layout(BOARDS[config[CONF_DEVICE]]),
    )
    await display.register_display(var, config)
    await i2c.register_i2c_device(var, config)

    for conf in config.get(CONF_SECONDARY_DISPLAYS, []):
        _request_secondary_slot(str(var))
        cg.add(var.add_secondary_display(conf[CONF_ADDRESS]))

    glyphs = {
        ord(char): segments
        for char, segments in config.get(CONF_ADD_CHARACTERS, {}).items()
    }
    if glyphs:
        # Generate a glyph table. each added character is a single word in the table. The lower 16 bits are the unicode codepoint,
        #  and the higher 16 bits define the segments to light. A zero ends the table.
        glyph_table = []
        for codepoint, segments in glyphs.items():
            if BOARDS[config[CONF_DEVICE]].is_flipped:
                # fmt: off
                glyph_table.append(
                    codepoint
                    | ((BOARDS[config[CONF_DEVICE]].flip_glyph(BOARDS[config[CONF_DEVICE]].format_segments(segments)))<< 16)
                )
                # fmt: on
            else:
                glyph_table.append(
                    codepoint
                    | ((BOARDS[config[CONF_DEVICE]].format_segments(segments)) << 16)
                )
            glyph_table.append(0)

        table = cg.shared_progmem_array(
            "ht16k33_char_glyphs",
            cg.uint32,
            glyph_table,
        )
        cg.add_define("USE_HT16K33_CHAR_GLYPH_OVERRIDES")
        cg.add(var.set_glyph_overrides(table))

    await display.add_writer(var, config, HT16K33CharDisplayRef)
