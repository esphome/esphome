import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_COUNT,
    CONF_DEVICE,
    CONF_FILE,
    CONF_MODE,
    CONF_PATH,
    CONF_UPDATE_INTERVAL,
    CONF_VOLUME,
    SCHEDULER_DONT_RUN,
)
from esphome.types import ConfigType

CODEOWNERS = ["@hn"]
DEPENDENCIES = ["uart"]
DOMAIN = "dyplayer"
MULTI_CONF = True

CONF_EQ_PRESET = "eq_preset"
CONF_ON_FINISHED_PLAYBACK = "on_finished_playback"

# Longest path in the module's own notation; matches DYPlayer::MAX_PATH_LENGTH.
MAX_PATH_LENGTH = 48

dyplayer_ns = cg.esphome_ns.namespace("dyplayer")
DYPlayer = dyplayer_ns.class_("DYPlayer", cg.PollingComponent, uart.UARTDevice)

Device = dyplayer_ns.enum("Device")
DEVICE = Device.options("USB", "SD_CARD", "FLASH", prefix="DEVICE_")
EqPreset = dyplayer_ns.enum("EqPreset")
EQ_PRESET = EqPreset.options(
    "NORMAL", "POP", "ROCK", "JAZZ", "CLASSIC", prefix="EQ_PRESET_"
)
PlayMode = dyplayer_ns.enum("PlayMode")
PLAY_MODE = PlayMode.options(
    "REPEAT",
    "REPEAT_ONE",
    "ONE_OFF",
    "RANDOM",
    "REPEAT_FOLDER",
    "RANDOM_FOLDER",
    "SEQUENCE_FOLDER",
    "SEQUENCE",
    prefix="PLAY_MODE_",
)

_NAME_RE = re.compile(r"[A-Z0-9_-]{1,8}")
_EXTENSIONS = ("MP3", "WAV")


def _split_path(value: str) -> tuple[list[str], str, str]:
    """Split a validated path into its folders, file name and extension."""
    *folders, file = value[1:].split("/")
    name, _, extension = file.rpartition(".")
    return folders, name, extension


def _module_path(value: str) -> str:
    """Convert /FOLDER/NAME.MP3 to the module's notation /FOLDER*/NAME*MP3."""
    folders, name, extension = _split_path(value)
    name = "" if name == "*" else name
    return "/" + "".join(f"{folder}*/" for folder in folders) + f"{name}*{extension}"


def validate_path(value: str) -> str:
    # Upper-casing can change other characters ("ß" becomes "SS"), so only ASCII gets that far
    if not value.isascii():
        raise cv.Invalid("Path must consist of ASCII characters")
    value = value.upper()
    if not value.startswith("/"):
        raise cv.Invalid("Path must be absolute, e.g. /MUSIC/00001.MP3")
    folders, name, extension = _split_path(value)
    if extension not in _EXTENSIONS:
        raise cv.Invalid(f"File extension must be one of {', '.join(_EXTENSIONS)}")
    if name != "*" and not _NAME_RE.fullmatch(name):
        raise cv.Invalid(
            "File name must be '*' or 1 to 8 characters out of A-Z, 0-9, '_' and '-'"
        )
    for folder in folders:
        if not _NAME_RE.fullmatch(folder):
            raise cv.Invalid(
                f"Folder name '{folder}' must be 1 to 8 characters out of A-Z, 0-9, "
                "'_' and '-'"
            )
    if len(_module_path(value)) > MAX_PATH_LENGTH:
        raise cv.Invalid("Path is too long")
    return value


def _path_literal(config: ConfigType, value: str) -> str:
    return str(cg.safe_exp(_module_path(value)))


def _is_polling(config: ConfigType) -> bool:
    return config[CONF_UPDATE_INTERVAL].total_milliseconds != SCHEDULER_DONT_RUN


def _validate_finished_playback(config: ConfigType) -> ConfigType:
    if CONF_ON_FINISHED_PLAYBACK in config and not _is_polling(config):
        raise cv.Invalid(
            f"{CONF_ON_FINISHED_PLAYBACK} needs the play state, so "
            f"{CONF_UPDATE_INTERVAL} must not be 'never'"
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DYPlayer),
            cv.Optional(CONF_ON_FINISHED_PLAYBACK): automation.validate_automation({}),
        }
    )
    .extend(cv.polling_component_schema("1s"))
    .extend(uart.UART_DEVICE_SCHEMA),
    _validate_finished_playback,
)


def _final_validate(config: ConfigType) -> ConfigType:
    # The play state is read back over RX; without polling TX is enough
    uart.final_validate_device_schema(
        DOMAIN,
        baud_rate=9600,
        require_tx=True,
        require_rx=_is_polling(config),
        data_bits=8,
        parity="NONE",
        stop_bits=1,
    )(config)
    return config


FINAL_VALIDATE_SCHEMA = _final_validate

_AUTOMATION_LISTS = (
    automation.AutomationList(
        CONF_ON_FINISHED_PLAYBACK, "DYPLAYER_ON_FINISHED_PLAYBACK_COUNT", []
    ),
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)

    await automation.build_automation_lists(var, config, _AUTOMATION_LISTS)


DYPLAYER_ACTION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(DYPlayer),
    }
)

for _name, _call in (
    ("dyplayer.play_next", "next()"),
    ("dyplayer.play_previous", "previous()"),
    ("dyplayer.start", "start()"),
    ("dyplayer.pause", "pause()"),
    ("dyplayer.stop", "stop()"),
    ("dyplayer.stop_interlude", "stop_interlude()"),
    ("dyplayer.previous_folder_first", "previous_folder_first()"),
    ("dyplayer.previous_folder_last", "previous_folder_last()"),
    ("dyplayer.volume_up", "volume_up()"),
    ("dyplayer.volume_down", "volume_down()"),
):
    automation.register_apply_action(
        _name, DYPLAYER_ACTION_SCHEMA, automation.ApplyCall(_call)
    )

_FILE_SCHEMA = cv.templatable(cv.int_range(min=1, max=65535))

for _name, _method in (
    ("dyplayer.play", "play_file"),
    ("dyplayer.select", "select_file"),
):
    automation.register_apply_action(
        _name,
        cv.maybe_simple_value(
            {
                cv.GenerateID(): cv.use_id(DYPlayer),
                cv.Required(CONF_FILE): _FILE_SCHEMA,
            },
            key=CONF_FILE,
        ),
        automation.ApplyField(CONF_FILE, _method, cg.uint16),
    )

automation.register_apply_action(
    "dyplayer.interlude_file",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(DYPlayer),
            cv.Required(CONF_DEVICE): cv.enum(DEVICE, upper=True),
            cv.Required(CONF_FILE): _FILE_SCHEMA,
        }
    ),
    automation.ApplyCall(
        "interlude_file({}, {})", ((CONF_DEVICE, Device), (CONF_FILE, cg.uint16))
    ),
)

for _name, _method in (
    ("dyplayer.play_path", "play_path"),
    ("dyplayer.interlude_path", "interlude_path"),
):
    automation.register_apply_action(
        _name,
        cv.Schema(
            {
                cv.GenerateID(): cv.use_id(DYPlayer),
                cv.Required(CONF_DEVICE): cv.enum(DEVICE, upper=True),
                cv.Required(CONF_PATH): cv.All(cv.string_strict, validate_path),
            }
        ),
        automation.ApplyCall(
            f"{_method}({{}}, {{}})",
            (
                (CONF_DEVICE, Device),
                (CONF_PATH, cg.const_char_ptr, _path_literal),
            ),
        ),
    )

automation.register_apply_action(
    "dyplayer.set_device",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(DYPlayer),
            cv.Required(CONF_DEVICE): cv.enum(DEVICE, upper=True),
        },
        key=CONF_DEVICE,
    ),
    automation.ApplyField(CONF_DEVICE, "set_device", Device),
)

automation.register_apply_action(
    "dyplayer.set_volume",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(DYPlayer),
            cv.Required(CONF_VOLUME): cv.templatable(cv.int_range(min=0, max=30)),
        },
        key=CONF_VOLUME,
    ),
    # Signed, so that a lambda stepping below zero is limited to 0 and does not wrap to the maximum
    automation.ApplyField(CONF_VOLUME, "set_volume", cg.int32),
)

automation.register_apply_action(
    "dyplayer.set_eq",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(DYPlayer),
            cv.Required(CONF_EQ_PRESET): cv.templatable(cv.enum(EQ_PRESET, upper=True)),
        },
        key=CONF_EQ_PRESET,
    ),
    automation.ApplyField(CONF_EQ_PRESET, "set_eq", EqPreset),
)

automation.register_apply_action(
    "dyplayer.set_mode",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(DYPlayer),
            cv.Required(CONF_MODE): cv.templatable(cv.enum(PLAY_MODE, upper=True)),
        },
        key=CONF_MODE,
    ),
    automation.ApplyField(CONF_MODE, "set_mode", PlayMode),
)

automation.register_apply_action(
    "dyplayer.set_repeat_count",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(DYPlayer),
            cv.Required(CONF_COUNT): cv.templatable(cv.int_range(min=1, max=65535)),
        },
        key=CONF_COUNT,
    ),
    automation.ApplyField(CONF_COUNT, "set_repeat_count", cg.uint16),
)

automation.register_apply_condition(
    "dyplayer.is_playing",
    DYPLAYER_ACTION_SCHEMA,
    "is_playing()",
)
