from collections.abc import Iterable
from dataclasses import dataclass, field
import logging
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import (
    audio,
    esp32,
    mdns,
    microphone,
    network,
    psram,
    socket,
    wifi,
)
from esphome.components.const import CONF_ENABLED, CONF_MANUFACTURER
from esphome.components.mdns import DOMAIN as MDNS_DOMAIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_BUFFER_SIZE,
    CONF_CHANNELS,
    CONF_ESPHOME,
    CONF_FORMAT,
    CONF_HEIGHT,
    CONF_ID,
    CONF_MICROPHONE,
    CONF_MODEL,
    CONF_NAME,
    CONF_PROJECT,
    CONF_SAMPLE_RATE,
    CONF_SOURCE,
    CONF_TASK_STACK_IN_PSRAM,
    CONF_VERSION,
    CONF_WIDTH,
)
from esphome.core import CORE, core_data_accessor
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

# mdns for autodiscovery; noise declares the noise-c and libsodium that sendspin-cpp uses
AUTO_LOAD = ["mdns", "noise"]
CODEOWNERS = ["@kahrendt"]
DEPENDENCIES = ["network"]
DOMAIN = "sendspin"

CONF_DISPLAY_OFFSET = "display_offset"
CONF_SENDSPIN_ID = "sendspin_id"

CONF_FIRMWARE_VERSION = "firmware_version"

# An empty device information string would be sent to the server as an empty value rather than
# falling back, so reject it instead of silently substituting the fallback. The 127 byte cap keeps
# the length prefix of a protobuf string field to a single byte, matching `esphome: project:`.
DEVICE_INFO_STRING = cv.All(cv.string_strict, cv.Length(min=1), cv.ByteLength(max=127))

CONF_INITIAL_STATIC_DELAY = "initial_static_delay"
CONF_FIXED_DELAY = "fixed_delay"
CONF_DECODE_MEMORY = "decode_memory"
CONF_CODEC = "codec"
CONF_CODECS = "codecs"

CONF_STATIC_PAIRING_CODE = "static_pairing_code"
CONF_UNPAIRED_ACCESS = "unpaired_access"
CONF_ON_OPEN_PAIRING_WINDOW = "on_open_pairing_window"
CONF_ON_CLOSE_PAIRING_WINDOW = "on_close_pairing_window"
CONF_ON_DISPLAY_PAIRING_CODE = "on_display_pairing_code"
CONF_ON_CLEAR_PAIRING_CODE = "on_clear_pairing_code"
CONF_ON_PAIRING_SUCCEEDED = "on_pairing_succeeded"
CONF_ON_PAIRING_FAILED = "on_pairing_failed"

CONF_ON_STREAMING_STARTED = "on_streaming_started"
CONF_ON_STREAMING_STOPPED = "on_streaming_stopped"
CONF_PRESENT = "present"

# A static pairing code is exactly 8 decimal digits.
STATIC_PAIRING_CODE_DIGITS = 8

CONF_FORMATS = "formats"
# The player config's media_source.AdvertisedFormats, which holds the channel counts to advertise
KEY_ADVERTISED_FORMATS = "advertised_formats"


def _validate_static_pairing_code(value: Any) -> str:
    # string_strict so leading zeros survive and `!secret` works.
    value = cv.string_strict(value)
    if len(value) != STATIC_PAIRING_CODE_DIGITS or not (
        value.isascii() and value.isdigit()
    ):
        raise cv.Invalid(
            f"{CONF_STATIC_PAIRING_CODE} must be exactly "
            f"{STATIC_PAIRING_CODE_DIGITS} decimal digits "
            '(quote the value so leading zeros are preserved, e.g. "01234567")'
        )
    return value


# Matches ARTWORK_MAX_SLOTS in sendspin-cpp.
MAX_ARTWORK_SLOTS = 4

# sendspin-cpp library lives in the global `sendspin` namespace.
sendspin_library_ns = cg.global_ns.namespace("sendspin")

# Library Enums
SendspinCodecFormat = sendspin_library_ns.enum("SendspinCodecFormat", is_class=True)
CODEC_FORMAT_FLAC = SendspinCodecFormat.enum("FLAC")
CODEC_FORMAT_OPUS = SendspinCodecFormat.enum("OPUS")
CODEC_FORMAT_PCM = SendspinCodecFormat.enum("PCM")
CODEC_FORMAT_UNSUPPORTED = SendspinCodecFormat.enum("UNSUPPORTED")

CODEC_FLAC = "flac"
CODEC_OPUS = "opus"
CODEC_PCM = "pcm"

CODECS = {
    CODEC_FLAC: CODEC_FORMAT_FLAC,
    CODEC_OPUS: CODEC_FORMAT_OPUS,
    CODEC_PCM: CODEC_FORMAT_PCM,
}

# Opus only supports 48 kHz audio, so it is left out of the default list at other rates.
DEFAULT_CODECS = [CODEC_FLAC, CODEC_OPUS, CODEC_PCM]
# A speaker_source media player removes the counts its speaker cannot play from this default
DEFAULT_CHANNELS = [2, 1]
OPUS_SAMPLE_RATE = 48000
# The audio sendspin-cpp asks the server to keep buffered ahead (PlayerRoleConfig::DEFAULT_MIN_BUFFER_MS)
MIN_BUFFER_MS = 500

# The source role's limits, matching SourceRoleConfig in sendspin-cpp.
SOURCE_BITS_PER_SAMPLE = (16, 24, 32)
SOURCE_CODECS = {
    CODEC_FLAC: CODEC_FORMAT_FLAC,
    CODEC_PCM: CODEC_FORMAT_PCM,
}

SendspinImageFormat = sendspin_library_ns.enum("SendspinImageFormat", is_class=True)
IMAGE_FORMAT_JPEG = SendspinImageFormat.enum("JPEG")
IMAGE_FORMAT_PNG = SendspinImageFormat.enum("PNG")

SendspinImageSource = sendspin_library_ns.enum("SendspinImageSource", is_class=True)
IMAGE_SOURCE_ALBUM = SendspinImageSource.enum("ALBUM")
IMAGE_SOURCE_ARTIST = SendspinImageSource.enum("ARTIST")

# Library Structs
AudioSupportedFormatObject = sendspin_library_ns.struct("AudioSupportedFormatObject")
PlayerRoleConfig = sendspin_library_ns.struct("PlayerRoleConfig")
ArtworkRoleConfig = sendspin_library_ns.struct("ArtworkRoleConfig")
MetadataRoleConfig = sendspin_library_ns.struct("MetadataRoleConfig")
# MetadataRoleConfig's text fields, in declaration order.
METADATA_TEXT_FIELDS = ("title", "artist", "album_artist", "album", "artwork_url")
ImageSlotPreference = sendspin_library_ns.struct("ImageSlotPreference")
SourceRoleConfig = sendspin_library_ns.struct("SourceRoleConfig")

# MemoryLocation enum (from sendspin/types.h) controls SPIRAM-vs-internal-RAM placement
# preference for the player role's transfer buffers.
SendspinMemoryLocation = sendspin_library_ns.enum("MemoryLocation", is_class=True)

MEMORY_PSRAM = "psram"
MEMORY_INTERNAL = "internal"
MEMORY_LOCATIONS = [MEMORY_PSRAM, MEMORY_INTERNAL]
MEMORY_LOCATION_ENUM = {
    MEMORY_PSRAM: SendspinMemoryLocation.PREFER_EXTERNAL,
    MEMORY_INTERNAL: SendspinMemoryLocation.PREFER_INTERNAL,
}

# Trailing underscore avoids clashing with sendspin-cpp's global `sendspin` namespace.
# Analysis tools strip the trailing underscore (same pattern as `template_`).
sendspin_ns = cg.esphome_ns.namespace("sendspin_")
SendspinHub = sendspin_ns.class_(
    "SendspinHub",
    cg.Component,
)


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_OPEN_PAIRING_WINDOW, "add_on_open_pairing_window_callback"
    ),
    automation.CallbackAutomation(
        CONF_ON_CLOSE_PAIRING_WINDOW, "add_on_close_pairing_window_callback"
    ),
    automation.CallbackAutomation(
        CONF_ON_DISPLAY_PAIRING_CODE,
        "add_on_display_pairing_code_callback",
        [(cg.std_string, "code")],
    ),
    automation.CallbackAutomation(
        CONF_ON_CLEAR_PAIRING_CODE, "add_on_clear_pairing_code_callback"
    ),
    automation.CallbackAutomation(
        CONF_ON_PAIRING_SUCCEEDED,
        "add_on_pairing_succeeded_callback",
        [(cg.std_string, "server_id")],
    ),
    automation.CallbackAutomation(
        CONF_ON_PAIRING_FAILED,
        "add_on_pairing_failed_callback",
        [(cg.std_string, "server_id"), (cg.StringRef, "reason")],
    ),
)


@dataclass
class SendspinConfiguration:
    artwork_support: bool = False
    color_support: bool = False
    controller_support: bool = False
    metadata_support: bool = False
    # The TrackMetadata text fields a text sensor shows; the metadata role drops the others.
    metadata_text_fields: set[str] = field(default_factory=set)
    player_support: bool = False
    visualizer_support: bool = False
    pairing_code_display_support: bool = False
    switch_types: set[str] = field(default_factory=set)
    # The unpaired access switch sets no restore option, so it takes the hub's default.
    unpaired_access_switch_uses_default: bool = False
    # Set by the sendspin.source actions and conditions, which need a source block.
    source_referenced: bool = False
    # The microphone's sample rate, read during final validation.
    source_sample_rate: int | None = None

    artwork_preferences: list[ConfigType] = field(default_factory=list)
    player_config: ConfigType | None = None


_get_data = core_data_accessor(DOMAIN, SendspinConfiguration)


def request_artwork_support() -> None:
    """Request artwork role support for Sendspin."""
    _get_data().artwork_support = True


def request_color_support() -> None:
    """Request color role support for Sendspin."""
    _get_data().color_support = True


def request_controller_support() -> None:
    """Request controller role support for Sendspin."""
    _get_data().controller_support = True


def request_metadata_support(text_field: str | None = None) -> None:
    """Request metadata role support for Sendspin, keeping the named TrackMetadata text field."""
    data = _get_data()
    data.metadata_support = True
    if text_field is not None:
        data.metadata_text_fields.add(text_field)


def request_player_support() -> None:
    """Request player role support for Sendspin."""
    _get_data().player_support = True


def request_visualizer_support() -> None:
    """Request visualizer role support for Sendspin.

    The visualizer role has a single consumer, so only one component may request it.
    """
    data = _get_data()
    if data.visualizer_support:
        raise cv.Invalid("Only one component can consume the sendspin visualizer role")
    data.visualizer_support = True


def request_pairing_code_display_support() -> None:
    """Mark that the device can emit a dynamic pairing code (e.g. a pairing_code text sensor)."""
    _get_data().pairing_code_display_support = True


def request_switch(switch_type: str) -> None:
    """Mark that a sendspin switch of this type drives the matching hub setting."""
    _get_data().switch_types.add(switch_type)


def register_artwork_preference(config: ConfigType) -> int:
    """Register an artwork slot preference and return the slot it was given.

    A slot is a preference's position in the list, which is also the order the roles are
    advertised to the server in.
    """
    request_artwork_support()
    preferences = _get_data().artwork_preferences
    if len(preferences) >= MAX_ARTWORK_SLOTS:
        raise cv.Invalid(
            f"Too many Sendspin image slots. Maximum is {MAX_ARTWORK_SLOTS}."
        )
    preferences.append(config)
    return len(preferences) - 1


# How sendspin-cpp 0.10.0 sizes its inbound ring from the player's buffer_size (derive_inbound_ring_bytes()). The
# visualizer and artwork roles only enlarge the ring, so without them this is the smallest it gets.
_RING_ITEM_HEADER_BYTES = 8  # SharedRingLayout::ITEM_HEADER_BYTES
_INBOUND_ITEM_HEADER_BYTES = 32  # sizeof(InboundItemHeader)
_AEAD_TAG_BYTES = 16
_MAX_MESSAGE_BYTES = 65520 + _AEAD_TAG_BYTES  # one Noise frame
_JSON_MESSAGE_BYTES = 16384 + _AEAD_TAG_BYTES
# 20 ms Opus frames of 160 bytes, each with its 13-byte chunk header and 59 bytes of ring overhead
_AUDIO_STORED_BYTES_PER_SECOND = (160 + 13 + 59) * 50
_STATE_BYTES_PER_SECOND = 1024
_TIME_BURST_SIZE = 8
_TIME_BURST_INTERVAL_MS = 9000
_TIME_REPLY_STORED_BYTES = 312


def _ring_align(n: int) -> int:
    return (n + 3) & ~3


def _ring_item_stored_bytes(message_bytes: int) -> int:
    return _RING_ITEM_HEADER_BYTES + _ring_align(
        _INBOUND_ITEM_HEADER_BYTES + message_bytes
    )


def advertised_buffer_capacity(buffer_size: int) -> int:
    """The buffer_capacity sendspin-cpp advertises to the server for this buffer_size.

    Two thirds of buffer_size, the rest covering what each chunk costs beyond its audio, capped at the largest message
    one item of the inbound ring holds: half the ring, which is buffer_size plus the traffic budgeted to arrive while
    audio is held (PlayerRole::Impl::advertised_buffer_capacity()).
    """
    share = buffer_size * 2 // 3
    largest_message = max(
        _JSON_MESSAGE_BYTES, min(share + _AEAD_TAG_BYTES, _MAX_MESSAGE_BYTES)
    )
    hold_seconds = -(-buffer_size // _AUDIO_STORED_BYTES_PER_SECOND)
    bursts = hold_seconds * 1000 // _TIME_BURST_INTERVAL_MS + 2 if hold_seconds else 0
    ring = _ring_align(
        buffer_size
        + hold_seconds * _STATE_BYTES_PER_SECOND
        + bursts * _TIME_BURST_SIZE * _TIME_REPLY_STORED_BYTES
        + 2 * _ring_item_stored_bytes(largest_message)
    )
    largest_item = (
        _ring_align(ring // 2) - _RING_ITEM_HEADER_BYTES - _INBOUND_ITEM_HEADER_BYTES
    )
    return min(share, largest_item)


def _smallest_buffer_size(needed: int) -> int:
    """The smallest buffer_size whose advertised capacity holds `needed` bytes."""
    low, high = needed, 2 * needed
    while advertised_buffer_capacity(high) < needed:
        high *= 2
    while low < high:
        middle = (low + high) // 2
        if advertised_buffer_capacity(middle) >= needed:
            high = middle
        else:
            low = middle + 1
    return low


def buffer_size_warnings(
    buffer_size: int, audio_formats: Iterable[tuple[str, int, int, int]]
) -> list[str]:
    """Warn for each advertised (codec, channels, sample_rate, bit_depth) whose MIN_BUFFER_MS of audio does not fit.

    Checked against advertised_buffer_capacity(). Raw PCM size, so it is exact for PCM and the worst case for FLAC;
    Opus is far smaller and skipped.
    """
    advertised = advertised_buffer_capacity(buffer_size)
    warnings: dict[tuple[int, int, int], str] = {}
    for codec, channels, sample_rate, bit_depth in audio_formats:
        if codec == CODEC_OPUS:
            continue
        needed = MIN_BUFFER_MS * ((bit_depth + 7) // 8) * channels * sample_rate // 1000
        if needed > advertised:
            warnings[(sample_rate, bit_depth, channels)] = (
                f"{CONF_BUFFER_SIZE} {buffer_size} too small for {sample_rate} Hz/{bit_depth}-bit/{channels} ch, "
                f"needs at least {_smallest_buffer_size(needed)}; playback may stutter"
            )
    return list(warnings.values())


def register_player_config(config: ConfigType) -> None:
    """Register the player role config from the media source subcomponent."""
    data = _get_data()
    request_player_support()
    if data.player_config is not None:
        raise cv.Invalid(
            "Only one sendspin media_source player configuration is supported"
        )
    data.player_config = config


def _request_high_performance_networking(config: ConfigType) -> ConfigType:
    """Request high performance networking for Sendspin streaming.

    Also enables wake_loop_threadsafe support for fast defer() callbacks
    from background threads (WebSocket handler, image decoder).
    """
    network.require_high_performance_networking()
    # Socket consumption varies by mode:
    # - Server mode: 1 listening socket + 4 client connections (established connection, unproven connections, and a spare)
    # - Client mode: 1 outbound connection
    socket.consume_sockets(
        1, "sendspin_websocket_server", socket.SocketType.TCP_LISTEN
    )(config)
    socket.consume_sockets(4, "sendspin_websocket_server")(config)
    socket.consume_sockets(1, "sendspin_websocket_client")(config)

    wifi.enable_runtime_power_save_control()
    wifi.enable_runtime_roaming_suppression()
    return config


_SOURCE_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_STREAMING_STARTED, "add_on_source_streaming_started_callback"
    ),
    automation.CallbackAutomation(
        CONF_ON_STREAMING_STOPPED, "add_on_source_streaming_stopped_callback"
    ),
)


def _validate_source_format(config: ConfigType) -> ConfigType:
    if config[CONF_MICROPHONE][CONF_BITS_PER_SAMPLE] not in SOURCE_BITS_PER_SAMPLE:
        raise cv.Invalid(
            f"{CONF_BITS_PER_SAMPLE} must be one of "
            f"{', '.join(str(bits) for bits in SOURCE_BITS_PER_SAMPLE)}",
            path=[CONF_MICROPHONE, CONF_BITS_PER_SAMPLE],
        )
    return config


SOURCE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_MICROPHONE): microphone.microphone_source_schema(
                min_bits_per_sample=16,
                max_bits_per_sample=32,
                min_channels=1,
                max_channels=2,
            ),
            cv.Optional(CONF_CODEC): cv.enum(SOURCE_CODECS, lower=True),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            cv.Optional(CONF_ON_STREAMING_STARTED): automation.validate_automation({}),
            cv.Optional(CONF_ON_STREAMING_STOPPED): automation.validate_automation({}),
        }
    ),
    _validate_source_format,
)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SendspinHub),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            cv.Optional(CONF_MANUFACTURER): DEVICE_INFO_STRING,
            cv.Optional(CONF_MODEL): DEVICE_INFO_STRING,
            cv.Optional(CONF_FIRMWARE_VERSION): DEVICE_INFO_STRING,
            cv.Optional(CONF_STATIC_PAIRING_CODE): cv.sensitive(
                _validate_static_pairing_code
            ),
            # No default: the unpaired access switch rejects this key when it is set.
            cv.Optional(CONF_UNPAIRED_ACCESS): cv.boolean,
            cv.Optional(CONF_ON_OPEN_PAIRING_WINDOW): automation.validate_automation(
                {}
            ),
            cv.Optional(CONF_ON_CLOSE_PAIRING_WINDOW): automation.validate_automation(
                {}
            ),
            cv.Optional(CONF_ON_DISPLAY_PAIRING_CODE): automation.validate_automation(
                {}
            ),
            cv.Optional(CONF_ON_CLEAR_PAIRING_CODE): automation.validate_automation({}),
            cv.Optional(CONF_ON_PAIRING_SUCCEEDED): automation.validate_automation({}),
            cv.Optional(CONF_ON_PAIRING_FAILED): automation.validate_automation({}),
            cv.Optional(CONF_SOURCE): SOURCE_SCHEMA,
        }
    ),
    cv.only_on_esp32,
    # Arduino fails: where arduino-esp32's own libsodium cannot be replaced it sits next to the one
    # noise-c brings in, and from ESP-IDF 6.0 sendspin-cpp's enumerators collide with Arduino.h macros (DISPLAY).
    cv.only_with_framework("esp-idf"),
    _request_high_performance_networking,
)


def _offers_dynamic_pairing_code(config: ConfigType) -> bool:
    """Whether the device can show a dynamic pairing code, so dynamic_pairing_code is advertised."""
    return bool(
        config.get(CONF_ON_DISPLAY_PAIRING_CODE)
        or _get_data().pairing_code_display_support
    )


def default_unpaired_access(config: ConfigType) -> bool:
    """Unpaired access defaults to on, except with a source: an unpaired server could start it."""
    return CONF_SOURCE not in config


def _has_pairing_method(config: ConfigType) -> bool:
    """Whether the config gives a server any way to pair with the device."""
    return CONF_STATIC_PAIRING_CODE in config or _offers_dynamic_pairing_code(config)


def _final_validate(config: ConfigType) -> None:
    dynamic_code = _offers_dynamic_pairing_code(config)
    # The protocol allows only one pairing code method.
    if dynamic_code and CONF_STATIC_PAIRING_CODE in config:
        raise cv.Invalid(
            f"'{CONF_STATIC_PAIRING_CODE}' cannot be used with a dynamic pairing code "
            f"({CONF_ON_DISPLAY_PAIRING_CODE} or a pairing_code text sensor), since only "
            "one pairing code method can be offered",
            path=[CONF_STATIC_PAIRING_CODE],
        )
    # An unpaired access switch drives the setting and warns on its own
    explicit = CONF_UNPAIRED_ACCESS in config
    unpaired_access = config.get(CONF_UNPAIRED_ACCESS, default_unpaired_access(config))
    if (
        not unpaired_access
        and CONF_UNPAIRED_ACCESS not in _get_data().switch_types
        and not _has_pairing_method(config)
    ):
        _LOGGER.warning(
            "'%s' is off and there is no pairing code (%s or a dynamic pairing code), so a "
            "new server can only pair through the native API when it uses an encryption "
            "key%s",
            CONF_UNPAIRED_ACCESS,
            CONF_STATIC_PAIRING_CODE,
            ""
            if explicit
            else (
                f". It is off by default with a '{CONF_SOURCE}'; add a pairing code, or set "
                f"'{CONF_UNPAIRED_ACCESS}: true' to let any server on the network use the "
                "device without pairing"
            ),
        )
    _final_validate_source(config)


def _final_validate_source(config: ConfigType) -> None:
    data = _get_data()
    if (source := config.get(CONF_SOURCE)) is None:
        if data.source_referenced:
            raise cv.Invalid(
                f"The sendspin.source actions and conditions require a '{CONF_SOURCE}' "
                "block on the sendspin component"
            )
        return

    mic_source = source[CONF_MICROPHONE]
    try:
        microphone.final_validate_microphone_source_schema(DOMAIN)(mic_source)
    except cv.Invalid as err:
        err.prepend([CONF_SOURCE, CONF_MICROPHONE])
        raise

    # MicrophoneSource cannot resample, so the stream takes the microphone's own rate.
    mic_config = fv.get_declaring_config(mic_source[CONF_MICROPHONE])
    sample_rate = mic_config.get(audio.CONF_MAX_SAMPLE_RATE)
    if sample_rate is None or mic_config.get(audio.CONF_MIN_SAMPLE_RATE) != sample_rate:
        raise cv.Invalid(
            "The microphone used by the sendspin source must have a fixed sample rate",
            path=[CONF_SOURCE, CONF_MICROPHONE],
        )
    data.source_sample_rate = sample_rate


FINAL_VALIDATE_SCHEMA = _final_validate


def _request_controller_role(config: ConfigType) -> ConfigType:
    """Request the controller role for the sendspin.switch action."""
    request_controller_support()
    return config


# Selects the hub. sendspin.switch adds the controller role it needs; the pairing window actions need no role.
# sendspin.source.is_streaming also uses it.
SENDSPIN_HUB_ACTION_SCHEMA = automation.maybe_simple_id(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(SendspinHub),
        }
    )
)

SENDSPIN_SIMPLE_ACTION_SCHEMA = cv.All(
    SENDSPIN_HUB_ACTION_SCHEMA, _request_controller_role
)


automation.register_apply_action(
    "sendspin.switch",
    SENDSPIN_SIMPLE_ACTION_SCHEMA,
    automation.ApplyCall("switch_client()"),
)


automation.register_apply_action(
    "sendspin.confirm_pairing_window",
    SENDSPIN_HUB_ACTION_SCHEMA,
    automation.ApplyCall("confirm_pairing_window()"),
)

automation.register_apply_action(
    "sendspin.cancel_pairing_window",
    SENDSPIN_HUB_ACTION_SCHEMA,
    automation.ApplyCall("cancel_pairing_window()"),
)


def _request_source(config: ConfigType) -> ConfigType:
    """Mark that a source action or condition is used, so a missing source block is reported."""
    _get_data().source_referenced = True
    return config


automation.register_apply_condition(
    "sendspin.source.is_streaming",
    cv.All(SENDSPIN_HUB_ACTION_SCHEMA, _request_source),
    "is_source_streaming()",
)


automation.register_apply_action(
    "sendspin.source.set_signal",
    cv.All(
        cv.Schema(
            {
                cv.GenerateID(): cv.use_id(SendspinHub),
                cv.Required(CONF_PRESENT): cv.templatable(cv.boolean),
            }
        ),
        _request_source,
    ),
    automation.ApplyField(CONF_PRESENT, "set_source_signal", cg.bool_),
)


async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)

    if config.get(CONF_TASK_STACK_IN_PSRAM):
        cg.add(var.set_task_stack_in_psram(True))
        psram.request_external_task_stack()

    # Device information for the server's client/hello message. Falls back to the project
    # information, which is written as `manufacturer.model`. Anything still unset keeps the
    # default the hub itself applies: the ESPHome name and version.
    project = CORE.config[CONF_ESPHOME].get(CONF_PROJECT, {})
    project_manufacturer, _, project_model = project.get(CONF_NAME, "").partition(".")
    for value, setter in (
        (config.get(CONF_MANUFACTURER) or project_manufacturer, var.set_manufacturer),
        (config.get(CONF_MODEL) or project_model, var.set_model),
        (
            config.get(CONF_FIRMWARE_VERSION) or project.get(CONF_VERSION),
            var.set_firmware_version,
        ),
    ):
        if value:
            cg.add(setter(value))

    if (code := config.get(CONF_STATIC_PAIRING_CODE)) is not None:
        cg.add(var.set_static_pairing_code(code))

    # The client starts once both are set: here, or by the switch that drives the setting.
    switch_types = _get_data().switch_types
    if CONF_ENABLED not in switch_types:
        cg.add(var.set_enabled(True))
    if CONF_UNPAIRED_ACCESS not in switch_types:
        cg.add(
            var.set_unpaired_access_enabled(
                config.get(CONF_UNPAIRED_ACCESS, default_unpaired_access(config))
            )
        )

    if _offers_dynamic_pairing_code(config):
        cg.add(var.set_pairing_code_display_supported(True))

    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)

    # sendspin-cpp library
    esp32.add_idf_component(name="sendspin/sendspin-cpp", ref="0.10.0")
    # esp_websocket_client links esp_tls even for ws:// connections.
    esp32.request_tls()

    cg.add_define("USE_SENDSPIN", True)  # for MDNS and the native API

    # Service starts disabled and the hub enables it; always advertised where unsupported
    if mdns.request_service_enable_disable():
        await cg.add_variable(var.set_mdns, CORE.config[MDNS_DOMAIN][CONF_ID])

    data = _get_data()

    # Configure Sendspin roles based on requested features (ESPHome internally via USE_SENDSPIN_*)
    # and disable building unused code paths in the sendspin-cpp library (IDF SDKConfig via CONFIG_SENDSPIN_ENABLE_*).
    if data.artwork_support:
        cg.add_define("USE_SENDSPIN_ARTWORK", True)

        # require_frame_done is always on: SendspinImageSlot always acks a delivery, either
        # immediately or from the transition_finished action.
        preference_structs = [
            cg.StructInitializer(
                ImageSlotPreference,
                ("source", pref[CONF_SOURCE]),
                ("format", pref[CONF_FORMAT]),
                ("width", pref[CONF_WIDTH]),
                ("height", pref[CONF_HEIGHT]),
                ("require_frame_done", True),
                ("display_offset_ms", pref[CONF_DISPLAY_OFFSET]),
            )
            for pref in data.artwork_preferences
        ]

        artwork_psram_stack = bool(config.get(CONF_TASK_STACK_IN_PSRAM))
        artwork_config = cg.StructInitializer(
            ArtworkRoleConfig,
            ("preferred_formats", preference_structs),
            ("psram_stack", artwork_psram_stack),
        )
        cg.add(var.set_artwork_config(artwork_config))
    else:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_ARTWORK", False)

    if data.color_support:
        cg.add_define("USE_SENDSPIN_COLOR", True)
    else:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_COLOR", False)

    if data.controller_support:
        cg.add_define("USE_SENDSPIN_CONTROLLER", True)
    else:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_CONTROLLER", False)

    if data.metadata_support:
        cg.add_define("USE_SENDSPIN_METADATA", True)
        # Every text field is on by default; a field no text sensor shows costs storage for nothing.
        cg.add(
            var.set_metadata_config(
                cg.StructInitializer(
                    MetadataRoleConfig,
                    *(
                        (text_field, text_field in data.metadata_text_fields)
                        for text_field in METADATA_TEXT_FIELDS
                    ),
                )
            )
        )
    else:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_METADATA", False)

    if data.player_support:
        cg.add_define("USE_SENDSPIN_PLAYER", True)

        # One entry per combination (format, codec, channel), in preference order. Opus is skipped for
        # formats other than 48 kHz and only decoded to 16 bits per sample, so its entries can repeat
        # across formats and are dropped.
        player_cfg = data.player_config
        # A speaker_source media player may have narrowed the default channel counts there
        player_channels = player_cfg[KEY_ADVERTISED_FORMATS].channels
        audio_formats: dict[tuple[str, int, int, int], None] = {}
        for fmt in player_cfg[CONF_FORMATS]:
            sample_rate = fmt[CONF_SAMPLE_RATE]
            for codec in player_cfg[CONF_CODECS]:
                if codec == CODEC_OPUS and sample_rate != OPUS_SAMPLE_RATE:
                    continue
                bit_depth = 16 if codec == CODEC_OPUS else fmt[CONF_BITS_PER_SAMPLE]
                for channels in player_channels:
                    audio_formats[(codec, channels, sample_rate, bit_depth)] = None

        audio_format_structs = [
            cg.StructInitializer(
                AudioSupportedFormatObject,
                ("codec", CODECS[codec]),
                ("channels", channels),
                ("sample_rate", sample_rate),
                ("bit_depth", bit_depth),
            )
            for codec, channels, sample_rate, bit_depth in audio_formats
        ]

        for warning in buffer_size_warnings(
            player_cfg[CONF_BUFFER_SIZE], audio_formats
        ):
            _LOGGER.warning(warning)

        psram_stack = player_cfg.get(CONF_TASK_STACK_IN_PSRAM, False)
        if psram_stack:
            psram.request_external_task_stack()

        player_struct_fields = [
            ("audio_formats", audio_format_structs),
            ("audio_buffer_capacity", player_cfg[CONF_BUFFER_SIZE]),
            ("fixed_delay_us", player_cfg[CONF_FIXED_DELAY]),
            # The released YAML key name is kept for compatibility.
            ("initial_output_delay_ms", player_cfg[CONF_INITIAL_STATIC_DELAY]),
            ("min_buffer_ms", MIN_BUFFER_MS),
            ("psram_stack", psram_stack),
        ]
        if (decode_memory := player_cfg.get(CONF_DECODE_MEMORY)) is not None:
            player_struct_fields.append(
                ("decode_buffer_location", MEMORY_LOCATION_ENUM[decode_memory])
            )
        player_config_struct = cg.StructInitializer(
            PlayerRoleConfig,
            *player_struct_fields,
        )
        cg.add(var.set_player_config(player_config_struct))
    else:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_PLAYER", False)

    if (source := config.get(CONF_SOURCE)) is not None:
        cg.add_define("USE_SENDSPIN_SOURCE", True)

        mic_source = await microphone.microphone_source_to_code(source[CONF_MICROPHONE])
        cg.add(var.set_microphone_source(mic_source))

        source_psram_stack = source.get(CONF_TASK_STACK_IN_PSRAM, False)
        if source_psram_stack:
            psram.request_external_task_stack()

        # Designated initializers must follow SourceRoleConfig's declaration order. The fields left out keep
        # sendspin-cpp's defaults.
        cg.add(
            var.set_source_config(
                cg.StructInitializer(
                    SourceRoleConfig,
                    ("sample_rate", data.source_sample_rate),
                    ("codec", source.get(CONF_CODEC)),
                    ("channels", len(source[CONF_MICROPHONE][CONF_CHANNELS])),
                    ("bit_depth", source[CONF_MICROPHONE][CONF_BITS_PER_SAMPLE]),
                    ("psram_stack", source_psram_stack),
                )
            )
        )

        await automation.build_callback_automations(
            var, source, _SOURCE_CALLBACK_AUTOMATIONS
        )
    else:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_SOURCE", False)

    if not data.player_support or CODEC_OPUS not in data.player_config[CONF_CODECS]:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_OPUS", False)

    if data.visualizer_support:
        cg.add_define("USE_SENDSPIN_VISUALIZER", True)
    else:
        esp32.add_idf_sdkconfig_option("CONFIG_SENDSPIN_ENABLE_VISUALIZER", False)
