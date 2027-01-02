import esphome.codegen as cg
from esphome.components import microphone
from esphome.types import ConfigType

from . import CONF_AEC_SPEEXDSP_ID, DOMAIN, aec_speexdsp_ns, audio_schema

DEPENDENCIES = [DOMAIN]

AECMicrophone = aec_speexdsp_ns.class_("AECMicrophone", microphone.Microphone)
CONFIG_SCHEMA = audio_schema(microphone.MICROPHONE_SCHEMA, AECMicrophone)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_AEC_SPEEXDSP_ID])
    await microphone.register_microphone(parent.get_microphone(), config)
