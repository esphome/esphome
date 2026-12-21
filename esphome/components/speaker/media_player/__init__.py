"""Speaker Media Player Setup."""

import logging
from pathlib import Path

from esphome import automation
import esphome.codegen as cg
from esphome.components import (
    audio,
    audio_file,
    esp32,
    media_player,
    network,
    ota,
    psram,
    socket,
    speaker,
)
from esphome.components.const import (
    CONF_ANNOUNCEMENT_VOLUME,
    CONF_BITRATE,
    CONF_VERIFY_SSL,
    CONF_VOLUME_INCREMENT,
    CONF_VOLUME_INITIAL,
    CONF_VOLUME_MAX,
    CONF_VOLUME_MIN,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUFFER_SIZE,
    CONF_FILES,
    CONF_FORMAT,
    CONF_ID,
    CONF_NUM_CHANNELS,
    CONF_ON_TURN_OFF,
    CONF_ON_TURN_ON,
    CONF_SAMPLE_RATE,
    CONF_SPEAKER,
    CONF_TASK_STACK_IN_PSRAM,
    CONF_VOLUME,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

AUTO_LOAD = ["audio"]
DEPENDENCIES = ["network"]

CODEOWNERS = ["@kahrendt", "@synesthesiam"]
DOMAIN = "media_player"

CONF_ANNOUNCEMENT = "announcement"
CONF_ANNOUNCEMENT_PIPELINE = "announcement_pipeline"
CONF_CA_CERTIFICATE_PATH = "ca_certificate_path"
CONF_CODEC_SUPPORT_ENABLED = "codec_support_enabled"  # Remove before 2027.4.0
CONF_ENQUEUE = "enqueue"
CONF_HTTP_REQUEST = "http_request"
CONF_MEDIA_FILE = "media_file"
CONF_MEDIA_PIPELINE = "media_pipeline"
CONF_ON_MUTE = "on_mute"
CONF_ON_UNMUTE = "on_unmute"
CONF_ON_VOLUME = "on_volume"
CONF_STREAM = "stream"


speaker_ns = cg.esphome_ns.namespace("speaker")
SpeakerMediaPlayer = speaker_ns.class_(
    "SpeakerMediaPlayer",
    media_player.MediaPlayer,
    cg.Component,
)

AudioPipeline = speaker_ns.class_("AudioPipeline")
AudioPipelineType = speaker_ns.enum("AudioPipelineType", is_class=True)
AUDIO_PIPELINE_TYPE_ENUM = AudioPipelineType.options("MEDIA", "ANNOUNCEMENT")

StopStreamAction = speaker_ns.class_(
    "StopStreamAction", automation.Action, cg.Parented.template(SpeakerMediaPlayer)
)


_PURPOSE_MAP = {
    "MEDIA": media_player.MEDIA_PLAYER_FORMAT_PURPOSE_ENUM["default"],
    "ANNOUNCEMENT": media_player.MEDIA_PLAYER_FORMAT_PURPOSE_ENUM["announcement"],
}


_validate_pipeline = media_player.validate_preferred_format(
    "speaker media_player", CONF_SPEAKER
)


def _consume_reader_sockets(config: ConfigType) -> ConfigType:
    # The announcement and media readers can hold independent connections.
    readers = 2 if CONF_MEDIA_PIPELINE in config else 1
    return socket.consume_sockets(readers, "speaker_media_player")(config)


def _validate_repeated_speaker(config):
    if (
        (announcement_config := config.get(CONF_ANNOUNCEMENT_PIPELINE))
        and (media_config := config.get(CONF_MEDIA_PIPELINE))
        and announcement_config[CONF_SPEAKER] == media_config[CONF_SPEAKER]
    ):
        raise cv.Invalid(
            "The announcement and media pipelines cannot use the same speaker. Use the `mixer` speaker component to create two source speakers."
        )

    return config


def _final_validate(config):
    # Request codecs based on pipeline formats. Codecs needed by local files are
    # already requested during CONFIG_SCHEMA validation (via audio_files_schema).
    media_player.request_codecs_for_format_configs(
        config, [CONF_ANNOUNCEMENT_PIPELINE, CONF_MEDIA_PIPELINE]
    )

    return config


def _inherit_ca_certificate_path(config: ConfigType) -> None:
    # Default to the CA certificate configured on the http_request component so
    # HTTPS playback verifies against the same trust anchor without repeating
    # the option. Needed because the speaker media player is often declared by
    # device packages and cannot be extended from the device config.
    # The PEM replaces the built-in certificate bundle as the sole trust anchor,
    # so make the inheritance visible in the log.
    if CONF_CA_CERTIFICATE_PATH in config:
        return
    fconf = fv.full_config.get()
    if CONF_HTTP_REQUEST not in fconf:
        return
    http_request_config = fconf[CONF_HTTP_REQUEST]
    # Mirror http_request's own semantics: it only applies its CA when SSL
    # verification is enabled, so neither does the inheritance.
    if not http_request_config.get(CONF_VERIFY_SSL, True):
        return
    if ca_cert_path := http_request_config.get(CONF_CA_CERTIFICATE_PATH):
        _LOGGER.info(
            "speaker media player '%s' is inheriting ca_certificate_path from the "
            "http_request component; HTTPS playback will verify against that PEM "
            "instead of the built-in certificate bundle",
            config[CONF_ID].id,
        )
        # Already validated by http_request's schema; the value is a resolved
        # Path.
        config[CONF_CA_CERTIFICATE_PATH] = ca_cert_path


PIPELINE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(AudioPipeline),
        cv.Required(CONF_SPEAKER): cv.use_id(speaker.Speaker),
        cv.Optional(CONF_FORMAT, default="FLAC"): cv.enum(audio.AUDIO_FILE_TYPE_ENUM),
        cv.Optional(CONF_SAMPLE_RATE): cv.int_range(min=1),
        cv.Optional(CONF_NUM_CHANNELS): cv.int_range(1, 2),
        cv.Optional(CONF_BITRATE): media_player.validate_mp3_bitrate,
    }
)


def _request_high_performance_networking(config):
    """Request high performance networking for streaming media.

    Speaker media player streams audio data, so it always benefits from
    optimized WiFi and lwip settings regardless of codec support.
    Called during config validation to ensure flags are set before to_code().
    """
    network.require_high_performance_networking()
    return config


CONFIG_SCHEMA = cv.All(
    media_player.media_player_schema(SpeakerMediaPlayer).extend(
        {
            cv.Required(CONF_ANNOUNCEMENT_PIPELINE): PIPELINE_SCHEMA,
            cv.Optional(CONF_MEDIA_PIPELINE): PIPELINE_SCHEMA,
            cv.Optional(CONF_BUFFER_SIZE, default=1000000): cv.int_range(
                min=4000, max=4000000
            ),
            # Removed in 2026.10.0 - kept to provide helpful error message
            cv.Optional(CONF_CODEC_SUPPORT_ENABLED): cv.invalid(
                "The 'codec_support_enabled' option has been removed in ESPHome 2026.10.0.\n"
                "Codec support is now determined from the pipeline 'format' setting.\n"
                "Set 'format: NONE' on the pipeline to enable all codecs."
            ),
            cv.Optional(CONF_FILES): audio_file.audio_files_schema(),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            cv.Optional(CONF_VOLUME_INCREMENT, default=0.05): cv.percentage,
            cv.Optional(CONF_VOLUME_INITIAL, default=0.5): cv.percentage,
            cv.Optional(CONF_VOLUME_MAX, default=1.0): cv.percentage,
            cv.Optional(CONF_VOLUME_MIN, default=0.0): cv.percentage,
            cv.Optional(CONF_ANNOUNCEMENT_VOLUME): cv.percentage,
            cv.Optional(CONF_ON_MUTE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_UNMUTE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_VOLUME): automation.validate_automation(single=True),
            cv.Optional(CONF_CA_CERTIFICATE_PATH): cv.file_,
        }
    ),
    cv.only_on_esp32,
    _validate_repeated_speaker,
    _consume_reader_sockets,
    _request_high_performance_networking,
)


def _final_validate_with_ca(config: ConfigType) -> None:
    # Single function on purpose: final validation ignores the return value of
    # FINAL_VALIDATE_SCHEMA, so anything it changes must land on the live entry
    # it is handed, and a Schema in the chain would return a copy instead.
    with cv.prepend_path(CONF_ANNOUNCEMENT_PIPELINE):
        _validate_pipeline(config[CONF_ANNOUNCEMENT_PIPELINE])
    if media_pipeline := config.get(CONF_MEDIA_PIPELINE):
        with cv.prepend_path(CONF_MEDIA_PIPELINE):
            _validate_pipeline(media_pipeline)
    _inherit_ca_certificate_path(config)
    _final_validate(config)


FINAL_VALIDATE_SCHEMA = _final_validate_with_ca


async def to_code(config):
    if CONF_ON_TURN_OFF in config or CONF_ON_TURN_ON in config:
        cg.add_define("USE_SPEAKER_MEDIA_PLAYER_ON_OFF", True)

    var = await media_player.new_media_player(config)
    await cg.register_component(var, config)

    ota.request_ota_global_state_listener()
    # Home Assistant can serve media over TLS 1.3 only
    esp32.require_mbedtls_tls13()

    cg.add(var.set_buffer_size(config[CONF_BUFFER_SIZE]))

    if config.get(CONF_TASK_STACK_IN_PSRAM):
        cg.add(var.set_task_stack_in_psram(True))
        psram.request_external_task_stack()

    cg.add(var.set_volume_increment(config[CONF_VOLUME_INCREMENT]))
    cg.add(var.set_volume_initial(config[CONF_VOLUME_INITIAL]))
    cg.add(var.set_volume_max(config[CONF_VOLUME_MAX]))
    cg.add(var.set_volume_min(config[CONF_VOLUME_MIN]))
    cg.add_optional(var.set_announcement_volume, config.get(CONF_ANNOUNCEMENT_VOLUME))

    announcement_pipeline_config = config[CONF_ANNOUNCEMENT_PIPELINE]
    await cg.add_variable(
        var.set_announcement_speaker, announcement_pipeline_config[CONF_SPEAKER]
    )
    if announcement_pipeline_config[CONF_FORMAT] != "NONE":
        cg.add(
            var.set_announcement_format(
                media_player.build_supported_format_struct(
                    announcement_pipeline_config, _PURPOSE_MAP["ANNOUNCEMENT"]
                )
            )
        )

    if media_pipeline_config := config.get(CONF_MEDIA_PIPELINE):
        await cg.add_variable(
            var.set_media_speaker, media_pipeline_config[CONF_SPEAKER]
        )
        if media_pipeline_config[CONF_FORMAT] != "NONE":
            cg.add(
                var.set_media_format(
                    media_player.build_supported_format_struct(
                        media_pipeline_config, _PURPOSE_MAP["MEDIA"]
                    )
                )
            )

    for key, define, method, args, forwarder in (
        (
            CONF_ON_MUTE,
            "USE_SPEAKER_MEDIA_PLAYER_MUTE_CALLBACK",
            "add_on_mute_callback",
            [],
            automation.TriggerOnTrueForwarder,
        ),
        (
            CONF_ON_UNMUTE,
            "USE_SPEAKER_MEDIA_PLAYER_MUTE_CALLBACK",
            "add_on_mute_callback",
            [],
            automation.TriggerOnFalseForwarder,
        ),
        (
            CONF_ON_VOLUME,
            "USE_SPEAKER_MEDIA_PLAYER_VOLUME_CALLBACK",
            "add_on_volume_callback",
            [(cg.float_, "x")],
            None,
        ),
    ):
        if (conf := config.get(key)) is not None:
            cg.add_define(define)
            await automation.build_callback_automation(
                var, method, args, conf, forwarder=forwarder
            )

    # Embed the certificate content, like http_request does. Passed to
    # AudioReader's esp_http_client_config_t cert_pem, which then verifies HTTPS
    # against this PEM only instead of the built-in certificate bundle.
    if ca_cert_path := config.get(CONF_CA_CERTIFICATE_PATH):
        cg.add_define("USE_SPEAKER_MEDIA_PLAYER_CA_CERTIFICATE")
        with Path(ca_cert_path).open(encoding="utf-8") as f:
            ca_cert_content = f.read()
        cg.add(var.set_ca_certificate(ca_cert_content))

    for file_config in config.get(CONF_FILES, []):
        audio_file.generate_audio_file_code(file_config)


automation.register_apply_action(
    "media_player.speaker.play_on_device_media_file",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(SpeakerMediaPlayer),
            cv.Required(CONF_MEDIA_FILE): cv.use_id(audio.AudioFile),
            cv.Optional(CONF_ANNOUNCEMENT, default=False): cv.templatable(cv.boolean),
            cv.Optional(CONF_ENQUEUE, default=False): cv.templatable(cv.boolean),
        },
        key=CONF_MEDIA_FILE,
    ),
    automation.ApplyCall(
        "play_file({}, {}, {})",
        (
            # The file is a use_id of a global AudioFile pointer; global-scope qualified
            # so a trigger arg with the same name cannot shadow it.
            (
                CONF_MEDIA_FILE,
                audio.AudioFile.operator("const").operator("ptr"),
                lambda _, value: f"::{value}",
            ),
            (CONF_ANNOUNCEMENT, cg.bool_),
            (CONF_ENQUEUE, cg.bool_),
        ),
    ),
)


automation.register_apply_action(
    "media_player.speaker.set_announcement_volume",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(SpeakerMediaPlayer),
            cv.Required(CONF_VOLUME): cv.templatable(cv.percentage),
        },
        key=CONF_VOLUME,
    ),
    automation.ApplyField(CONF_VOLUME, "set_announcement_volume", cg.float_),
)
