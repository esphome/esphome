from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import audio, esp32, i2s_audio, psram
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_MICROPHONE,
    CONF_NUM_CHANNELS,
    CONF_SAMPLE_RATE,
    CONF_SPEAKER,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

DOMAIN = "aec_speexdsp"
CODEOWNERS = ["@matt123p"]
DEPENDENCIES = ["esp32", "i2s_audio", "psram"]

CONF_AEC_SPEEXDSP_ID = "aec_speexdsp_id"
CONF_AGC_MAX_GAIN_DB = "agc_max_gain_db"
CONF_ECHO_SUPPRESS_DB = "echo_suppress_db"
CONF_ECHO_SUPPRESS_ACTIVE_DB = "echo_suppress_active_db"
CONF_NOISE_SUPPRESSION_LEVEL_DB = "noise_suppression_level_db"
CONF_FILTER_LENGTH = "filter_length"
CONF_MICROPHONE_SLOT = "microphone_slot"
CONF_REFERENCE_SLOT = "reference_slot"
CONF_PLAYBACK_GAIN_DB = "playback_gain_db"

aec_speexdsp_ns = cg.esphome_ns.namespace(DOMAIN)
AECSpeexDSP = aec_speexdsp_ns.class_("AECSpeexDSP", cg.Component)


def _validate_slots(config: ConfigType) -> ConfigType:
    if config[CONF_MICROPHONE_SLOT] == config[CONF_REFERENCE_SLOT]:
        raise cv.Invalid("microphone_slot and reference_slot must be different")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(AECSpeexDSP),
            cv.GenerateID(i2s_audio.CONF_I2S_AUDIO_ID): cv.use_id(
                i2s_audio.I2SAudioComponent
            ),
            cv.Required(
                i2s_audio.CONF_I2S_DIN_PIN
            ): pins.internal_gpio_input_pin_number,
            cv.Required(
                i2s_audio.CONF_I2S_DOUT_PIN
            ): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_MICROPHONE_SLOT, default=0): cv.int_range(min=0, max=3),
            cv.Required(CONF_REFERENCE_SLOT): cv.int_range(min=0, max=3),
            cv.Optional(CONF_FILTER_LENGTH, default=1024): cv.one_of(
                256, 512, 1024, 2048, 4096, 8192, 16384, int=True
            ),
            cv.Optional(CONF_AGC_MAX_GAIN_DB, default=0): cv.int_range(min=0, max=60),
            cv.Optional(CONF_NOISE_SUPPRESSION_LEVEL_DB, default=15): cv.int_range(
                min=0, max=60
            ),
            cv.Optional(CONF_ECHO_SUPPRESS_DB, default=40): cv.int_range(min=0, max=60),
            cv.Optional(CONF_ECHO_SUPPRESS_ACTIVE_DB, default=15): cv.int_range(
                min=0, max=60
            ),
            cv.Optional(CONF_PLAYBACK_GAIN_DB, default=-12): cv.All(
                cv.decibel, cv.float_range(min=-60, max=0)
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    esp32.only_on_variant(supported=[esp32.VARIANT_ESP32P4, esp32.VARIANT_ESP32S3]),
    cv.only_with_framework("esp-idf"),
    _validate_slots,
)


def _final_validate(config: ConfigType) -> None:
    if not psram.is_enabled():
        raise cv.Invalid("Echo cancellation requires PSRAM")
    bus_id = config[i2s_audio.CONF_I2S_AUDIO_ID]
    bus = fv.get_declaring_config(bus_id)
    for key in (i2s_audio.CONF_I2S_BCLK_PIN, i2s_audio.CONF_I2S_LRCLK_PIN):
        if key not in bus:
            raise cv.Invalid(f"Bus '{bus_id}' requires {key} for {DOMAIN}")
    for domain in (CONF_MICROPHONE, CONF_SPEAKER):
        if len(fv.platform_entries(domain=domain, platform=DOMAIN)) != 1:
            raise cv.Invalid(f"Configure exactly one {DOMAIN} {domain}")
        if fv.platform_entries(
            domain=domain,
            platform=i2s_audio.DOMAIN,
            match={i2s_audio.CONF_I2S_AUDIO_ID: bus_id},
        ):
            raise cv.Invalid(f"{DOMAIN} requires a dedicated I2S bus")


FINAL_VALIDATE_SCHEMA = _final_validate


def _set_stream_limits(config: ConfigType) -> ConfigType:
    audio.set_stream_limits(
        min_bits_per_sample=16,
        max_bits_per_sample=16,
        min_channels=1,
        max_channels=1,
        min_sample_rate=16000,
        max_sample_rate=16000,
    )(config)
    return config


def audio_schema(schema: cv.Schema, class_: cg.MockObjClass) -> cv.All:
    return cv.All(
        schema.extend(
            {
                cv.GenerateID(): cv.declare_id(class_),
                cv.GenerateID(CONF_AEC_SPEEXDSP_ID): cv.use_id(AECSpeexDSP),
                cv.Optional(CONF_BITS_PER_SAMPLE, default=16): cv.one_of(16, int=True),
                cv.Optional(CONF_NUM_CHANNELS, default=1): cv.one_of(1, int=True),
                cv.Optional(CONF_SAMPLE_RATE, default=16000): cv.one_of(
                    16000, int=True
                ),
            }
        ),
        _set_stream_limits,
    )


async def to_code(config: ConfigType) -> None:
    esp32.add_idf_component(name="espressif/esp-dsp", ref="1.8.2")
    bus = await cg.get_variable(config[i2s_audio.CONF_I2S_AUDIO_ID])
    var = await cg.new_component(config, bus)
    cg.add(
        var.set_data_pins(
            config[i2s_audio.CONF_I2S_DIN_PIN], config[i2s_audio.CONF_I2S_DOUT_PIN]
        )
    )
    cg.add(var.set_slots(config[CONF_MICROPHONE_SLOT], config[CONF_REFERENCE_SLOT]))
    cg.add(
        var.set_dsp_config(
            config[CONF_FILTER_LENGTH],
            config[CONF_NOISE_SUPPRESSION_LEVEL_DB],
            config[CONF_ECHO_SUPPRESS_DB],
            config[CONF_ECHO_SUPPRESS_ACTIVE_DB],
            config[CONF_AGC_MAX_GAIN_DB],
        )
    )
    cg.add(var.set_playback_gain(10 ** (config[CONF_PLAYBACK_GAIN_DB] / 20)))


automation.register_apply_action(
    "aec_speexdsp.play_wake_beep",
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(AECSpeexDSP)}),
    automation.ApplyCall("play_wake_beep()"),
)
