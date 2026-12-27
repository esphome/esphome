from dataclasses import dataclass, field

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE, ID, core_data_accessor
from esphome.coroutine import CoroPriority, coroutine_with_priority
from esphome.cpp_generator import MockObj, MockObjClass
from esphome.types import ConfigType

CODEOWNERS = ["@kahrendt"]
DOMAIN = "media_source"

AUTO_LOAD = ["audio"]

IS_PLATFORM_COMPONENT = True

media_source_ns = cg.esphome_ns.namespace("media_source")

MediaSource = media_source_ns.class_("MediaSource")


@dataclass
class MediaSourceData:
    # (sample_rate, bits_per_sample) pairs each source may send to its speaker, keyed by source id
    advertised_formats: dict[str, list[tuple[int, int]]] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, MediaSourceData)


def register_advertised_formats(source_id: ID, formats: list[tuple[int, int]]) -> None:
    """Record the (sample_rate, bits_per_sample) pairs a source may send to its speaker.

    Call it from the source's config validation, so a media player's final validation can check
    them against the speaker. Public API for media source platforms.
    """
    _get_data().advertised_formats[source_id.id] = formats


def get_advertised_formats(source_id: ID) -> list[tuple[int, int]]:
    """Return the formats the source registered, or an empty list."""
    return _get_data().advertised_formats.get(source_id.id, [])


async def register_media_source(var: MockObj, config: ConfigType) -> MockObj:
    if not CORE.has_id(config[CONF_ID]):
        var = cg.Pvariable(config[CONF_ID], var)
    CORE.register_platform_component("media_source", var)
    return var


_MEDIA_SOURCE_SCHEMA = cv.Schema({})


def media_source_schema(
    class_: MockObjClass,
) -> cv.Schema:
    schema = {cv.GenerateID(CONF_ID): cv.declare_id(class_)}

    return _MEDIA_SOURCE_SCHEMA.extend(schema)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config: ConfigType) -> None:
    cg.add_global(media_source_ns.using)
    cg.add_define("USE_MEDIA_SOURCE")
