import esphome.codegen as cg
from esphome.components import speaker

CODEOWNERS = ["@jesserockz"]
DOMAIN = "speaker_level"

CONF_SPEAKER_LEVEL_ID = "speaker_level_id"

speaker_level_ns = cg.esphome_ns.namespace("speaker_level")
SpeakerLevel = speaker_level_ns.class_("SpeakerLevel", cg.Component, speaker.Speaker)
