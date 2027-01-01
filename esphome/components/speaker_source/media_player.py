from esphome import automation
import esphome.codegen as cg
from esphome.components import audio, media_player, media_source, speaker
from esphome.components.const import (
    CONF_ANNOUNCEMENT_VOLUME,
    CONF_BITRATE,
    CONF_SOURCES,
    CONF_VOLUME_INCREMENT,
    CONF_VOLUME_INITIAL,
    CONF_VOLUME_MAX,
    CONF_VOLUME_MIN,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_DELAY,
    CONF_FORMAT,
    CONF_NUM_CHANNELS,
    CONF_ON_TURN_OFF,
    CONF_ON_TURN_ON,
    CONF_SAMPLE_RATE,
    CONF_SPEAKER,
    CONF_VOLUME,
)
from esphome.core import ID
from esphome.types import ConfigType

AUTO_LOAD = ["audio"]
DEPENDENCIES = ["media_source", "speaker"]

CODEOWNERS = ["@kahrendt"]

CONF_ANNOUNCEMENT_PIPELINE = "announcement_pipeline"
CONF_MEDIA_PIPELINE = "media_pipeline"
CONF_ON_MUTE = "on_mute"
CONF_PIPELINE = "pipeline"
CONF_ON_UNMUTE = "on_unmute"
CONF_ON_VOLUME = "on_volume"

speaker_source_ns = cg.esphome_ns.namespace("speaker_source")

SpeakerSourceMediaPlayer = speaker_source_ns.class_(
    "SpeakerSourceMediaPlayer", cg.Component, media_player.MediaPlayer
)

PipelineContext = speaker_source_ns.struct("PipelineContext")

Pipeline = speaker_source_ns.enum("Pipeline")
PIPELINE_ENUM = {
    "media": Pipeline.MEDIA_PIPELINE,
    "announcement": Pipeline.ANNOUNCEMENT_PIPELINE,
}

# Maps config key -> (C++ Pipeline enum value, format purpose)
_PIPELINE_INFO = {
    CONF_MEDIA_PIPELINE: (
        Pipeline.MEDIA_PIPELINE,
        media_player.MEDIA_PLAYER_FORMAT_PURPOSE_ENUM["default"],
    ),
    CONF_ANNOUNCEMENT_PIPELINE: (
        Pipeline.ANNOUNCEMENT_PIPELINE,
        media_player.MEDIA_PLAYER_FORMAT_PURPOSE_ENUM["announcement"],
    ),
}


_validate_pipeline = media_player.validate_preferred_format(
    "speaker_source media_player", CONF_SPEAKER
)


def _check_source(
    config: ConfigType, name: str, hint: str | None, **stream: int
) -> None:
    """Check one stream property a source may send against the pipeline's speaker, adding the source's hint."""
    try:
        audio.final_validate_audio_schema(name, audio_device=CONF_SPEAKER, **stream)(
            config
        )
    except cv.Invalid as exc:
        if hint is None:
            raise
        raise cv.Invalid(f"{exc.msg.rstrip('.')}. {hint}") from exc


def _supported_channels(config: ConfigType, counts: list[int]) -> list[int]:
    """Return the channel counts in ``counts`` that the pipeline's speaker supports."""
    supported = []
    for channels in counts:
        try:
            _check_source(config, "media source", None, channels=channels)
        except cv.Invalid:
            continue
        supported.append(channels)
    return supported


def _channels_hint(config: ConfigType, hint: str | None) -> str | None:
    """Fill the source's channels hint with the counts the speaker supports."""
    if hint is None:
        return None
    # Every audio component handles one or two channels
    supported = _supported_channels(config, [2, 1])
    return hint.format(channels=f"[{', '.join(map(str, supported))}]")


def _fit_default_channels(
    config: ConfigType, source: ID, advertised: media_source.AdvertisedFormats
) -> list[int]:
    """Return the source's default channel counts that the pipeline's speaker supports."""
    if supported := _supported_channels(config, advertised.channels):
        return supported
    hint = _channels_hint(config, advertised.channels_hint)
    raise cv.Invalid(
        f"The speaker supports none of the default channel counts {advertised.channels} of "
        f"media source {source}. {hint or ''}".rstrip()
    )


def _validate_source_formats(config: ConfigType) -> ConfigType:
    """Check the formats and channel counts each source may send against the pipeline's speaker."""
    for source in config[CONF_SOURCES]:
        if (advertised := media_source.get_advertised_formats(source)) is None:
            continue
        for sample_rate, bits_per_sample in advertised.formats:
            _check_source(
                config,
                f"media source {source} ({sample_rate} Hz, {bits_per_sample}-bit format)",
                advertised.hint,
                bits_per_sample=bits_per_sample,
                sample_rate=sample_rate,
            )
        if advertised.fit_channels:
            advertised.channels = _fit_default_channels(config, source, advertised)
            continue
        hint = _channels_hint(config, advertised.channels_hint)
        for channels in advertised.channels:
            _check_source(
                config,
                f"media source {source} ({channels}-channel format)",
                hint,
                channels=channels,
            )
    return config


PIPELINE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(
            PipelineContext
        ),  # Needed to inherit audio settings from the speaker
        cv.Required(CONF_SPEAKER): cv.use_id(speaker.Speaker),
        cv.Required(CONF_SOURCES): cv.All(
            cv.ensure_list(cv.use_id(media_source.MediaSource)),
            cv.Length(min=1),
        ),
        cv.Optional(CONF_FORMAT, default="FLAC"): cv.enum(audio.AUDIO_FILE_TYPE_ENUM),
        cv.Optional(CONF_SAMPLE_RATE): cv.int_range(min=1),
        cv.Optional(CONF_NUM_CHANNELS): cv.int_range(1, 2),
        cv.Optional(CONF_BITRATE): media_player.validate_mp3_bitrate,
    }
)


def _validate_no_shared_resources(config: ConfigType) -> ConfigType:
    announcement_config = config.get(CONF_ANNOUNCEMENT_PIPELINE)
    media_config = config.get(CONF_MEDIA_PIPELINE)

    # Check for duplicates within each pipeline
    for pipeline_key in (CONF_ANNOUNCEMENT_PIPELINE, CONF_MEDIA_PIPELINE):
        if pipeline_config := config.get(pipeline_key):
            source_ids = [s.id for s in pipeline_config[CONF_SOURCES]]
            if len(source_ids) != len(set(source_ids)):
                raise cv.Invalid(
                    f"Duplicate media sources in {pipeline_key}. "
                    "Each media source can only appear once per pipeline."
                )

    # Check for sources shared between pipelines
    if announcement_config and media_config:
        if announcement_config[CONF_SPEAKER] == media_config[CONF_SPEAKER]:
            raise cv.Invalid(
                "The announcement and media pipelines cannot use the same speaker. "
                "Use the `mixer` speaker component to create two source speakers."
            )

        announcement_source_ids = {s.id for s in announcement_config[CONF_SOURCES]}
        media_source_ids = {s.id for s in media_config[CONF_SOURCES]}
        shared = announcement_source_ids & media_source_ids
        if shared:
            raise cv.Invalid(
                f"Media sources cannot be shared between pipelines: {', '.join(shared)}. "
                "Create separate media source instances for each pipeline."
            )

    return config


def _validate_volume_settings(config: ConfigType) -> ConfigType:
    # CONF_VOLUME_INITIAL is in the scaled volume domain (0.0-1.0) and doesn't need to be validated
    if config[CONF_VOLUME_MIN] > config[CONF_VOLUME_MAX]:
        raise cv.Invalid(
            f"{CONF_VOLUME_MIN} ({config[CONF_VOLUME_MIN]}) must be less than or equal to {CONF_VOLUME_MAX} ({config[CONF_VOLUME_MAX]})"
        )
    return config


def _validate_announcement_volume(config: ConfigType) -> ConfigType:
    # With a single pipeline, announcements and media share one playlist, so there is no idle announcement to tell apart
    if CONF_ANNOUNCEMENT_VOLUME in config and not (
        CONF_ANNOUNCEMENT_PIPELINE in config and CONF_MEDIA_PIPELINE in config
    ):
        raise cv.Invalid(
            f"{CONF_ANNOUNCEMENT_VOLUME} requires both {CONF_ANNOUNCEMENT_PIPELINE} and {CONF_MEDIA_PIPELINE}"
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_VOLUME_INCREMENT, default=0.05): cv.percentage,
            cv.Optional(CONF_VOLUME_INITIAL, default=0.5): cv.percentage,
            cv.Optional(CONF_VOLUME_MAX, default=1.0): cv.percentage,
            cv.Optional(CONF_VOLUME_MIN, default=0.0): cv.percentage,
            cv.Optional(CONF_ANNOUNCEMENT_VOLUME): cv.percentage,
            cv.Optional(CONF_ANNOUNCEMENT_PIPELINE): PIPELINE_SCHEMA,
            cv.Optional(CONF_MEDIA_PIPELINE): PIPELINE_SCHEMA,
            cv.Optional(CONF_ON_MUTE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_UNMUTE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_VOLUME): automation.validate_automation(single=True),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(media_player.media_player_schema(SpeakerSourceMediaPlayer)),
    cv.only_on_esp32,
    cv.has_at_least_one_key(CONF_ANNOUNCEMENT_PIPELINE, CONF_MEDIA_PIPELINE),
    _validate_no_shared_resources,
    _validate_volume_settings,
    _validate_announcement_volume,
)


def _final_validate_codecs(config: ConfigType) -> ConfigType:
    media_player.request_codecs_for_format_configs(
        config, [CONF_ANNOUNCEMENT_PIPELINE, CONF_MEDIA_PIPELINE]
    )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_ANNOUNCEMENT_PIPELINE): cv.All(
                _validate_pipeline, _validate_source_formats
            ),
            cv.Optional(CONF_MEDIA_PIPELINE): cv.All(
                _validate_pipeline, _validate_source_formats
            ),
        },
        extra=cv.ALLOW_EXTRA,
    ),
    _final_validate_codecs,
)


async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)
    await media_player.register_media_player(var, config)

    if CONF_ON_TURN_OFF in config or CONF_ON_TURN_ON in config:
        cg.add_define("USE_SPEAKER_SOURCE_MEDIA_PLAYER_ON_OFF", True)
        cg.add(var.set_on_off_enabled(True))

    cg.add(var.set_volume_increment(config[CONF_VOLUME_INCREMENT]))
    cg.add(var.set_volume_initial(config[CONF_VOLUME_INITIAL]))
    cg.add(var.set_volume_max(config[CONF_VOLUME_MAX]))
    cg.add(var.set_volume_min(config[CONF_VOLUME_MIN]))
    cg.add_optional(var.set_announcement_volume, config.get(CONF_ANNOUNCEMENT_VOLUME))

    for pipeline_key, (pipeline_enum, purpose) in _PIPELINE_INFO.items():
        if pipeline_config := config.get(pipeline_key):
            for source in pipeline_config[CONF_SOURCES]:
                src = await cg.get_variable(source)
                cg.add(var.add_media_source(pipeline_enum, src))

            cg.add(
                var.set_speaker(
                    pipeline_enum,
                    await cg.get_variable(pipeline_config[CONF_SPEAKER]),
                )
            )
            if pipeline_config[CONF_FORMAT] != "NONE":
                cg.add(
                    var.set_format(
                        pipeline_enum,
                        media_player.build_supported_format_struct(
                            pipeline_config, purpose
                        ),
                    )
                )

    for key, define, method, args, forwarder in (
        (
            CONF_ON_MUTE,
            "USE_SPEAKER_SOURCE_MUTE_CALLBACK",
            "add_on_mute_callback",
            [],
            automation.TriggerOnTrueForwarder,
        ),
        (
            CONF_ON_UNMUTE,
            "USE_SPEAKER_SOURCE_MUTE_CALLBACK",
            "add_on_mute_callback",
            [],
            automation.TriggerOnFalseForwarder,
        ),
        (
            CONF_ON_VOLUME,
            "USE_SPEAKER_SOURCE_VOLUME_CALLBACK",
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


SET_PLAYLIST_DELAY_ACTION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(SpeakerSourceMediaPlayer),
        cv.Required(CONF_PIPELINE): cv.enum(PIPELINE_ENUM, lower=True),
        cv.Required(CONF_DELAY): cv.templatable(cv.positive_time_period_milliseconds),
    }
)


automation.register_apply_action(
    "speaker_source.set_playlist_delay",
    SET_PLAYLIST_DELAY_ACTION_SCHEMA,
    automation.ApplyCall(
        "set_playlist_delay_ms({}, {})",
        ((CONF_PIPELINE, cg.uint8), (CONF_DELAY, cg.uint32)),
    ),
)


automation.register_apply_action(
    "speaker_source.set_announcement_volume",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(SpeakerSourceMediaPlayer),
            cv.Required(CONF_VOLUME): cv.templatable(cv.percentage),
        },
        key=CONF_VOLUME,
    ),
    automation.ApplyField(CONF_VOLUME, "set_announcement_volume", cg.float_),
)
