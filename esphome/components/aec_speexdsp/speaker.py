import esphome.codegen as cg
from esphome.components import speaker
from esphome.types import ConfigType

from . import CONF_AEC_SPEEXDSP_ID, DOMAIN, aec_speexdsp_ns, audio_schema

DEPENDENCIES = [DOMAIN]

AECSpeaker = aec_speexdsp_ns.class_("AECSpeaker", speaker.Speaker)
CONFIG_SCHEMA = audio_schema(speaker.SPEAKER_SCHEMA, AECSpeaker)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_AEC_SPEEXDSP_ID])
    await speaker.register_speaker(parent.get_speaker(), config)
