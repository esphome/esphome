"""The device wizard of the api component: schema, validation and code generation.

Home Assistant shows the wizard when the device is added. See api_wizard.h for the C++ side.
"""

from collections.abc import Callable
from dataclasses import dataclass, field
import importlib
import json
import re
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components.const import CONF_DESCRIPTION
from esphome.components.homeassistant import DOMAIN as HOMEASSISTANT_DOMAIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_DEVICE_CLASS,
    CONF_DEVICE_ID,
    CONF_DOMAIN,
    CONF_ENTITY_ID,
    CONF_ID,
    CONF_INTERNAL,
    CONF_MAX_LENGTH,
    CONF_MULTIPLE,
    CONF_NAME,
    CONF_PAGES,
    CONF_PLATFORM,
    CONF_TARGET,
)
from esphome.core import CORE, ID
import esphome.final_validate as fv
from esphome.helpers import fnv1_hash, fnv1_hash_name, fnv1a_32bit_hash, zstd_module
from esphome.types import ConfigType

API_DOMAIN = "api"

CONF_ENTITIES = "entities"
CONF_ENTITY = "entity"
CONF_INPUTS = "inputs"
CONF_INTEGRATION = "integration"
CONF_SUPPORTED_FEATURES = "supported_features"
CONF_TITLE = "title"
CONF_WIZARD = "wizard"

_API = cg.esphome_ns.namespace("api")
WizardInput = _API.class_("WizardInput")

WIZARD_ENTITY_ID_BUFFER_SIZE = (
    256  # api_wizard.h; Home Assistant entity IDs are at most 255 bytes
)
WIZARD_ENTITY_ID_MAX_LENGTH = WIZARD_ENTITY_ID_BUFFER_SIZE - 1
# The value of a multiple input fits one WizardInputSetRequest, which the device accepts up to 8 KiB on ESP8266;
# api.proto max_data_length documents the same value
WIZARD_MULTIPLE_MAX_LENGTH = 4095
# One API message must fit APIBuffer::MAX_SIZE (65535) together with the largest frame header (7 bytes,
# Noise) and footer (16 bytes, Noise MAC)
WIZARD_RESPONSE_MAX_SIZE = 65535 - 7 - 16
# Version of the JSON the wizard is sent as, see wizard_document()
WIZARD_JSON_VERSION = 1
# zstd level the JSON is compressed with. Output is deterministic for a given zstd version.
WIZARD_ZSTD_LEVEL = 19

# Wizard string limits; api.proto documents the same values
WIZARD_TITLE_MAX_LENGTH = 127
WIZARD_DESCRIPTION_MAX_LENGTH = 255
WIZARD_FILTER_MAX_LENGTH = 63
WIZARD_SUPPORTED_FEATURE_MAX_LENGTH = 127
WIZARD_ROLE_MAX_LENGTH = 63
# <component>.<name>, so roles of different components never clash
WIZARD_ROLE_PATTERN = re.compile(r"[a-z0-9_]+\.[a-z0-9_]+")


@dataclass
class WizardData:
    """Codegen state of the wizard, kept in the api component's CORE.data entry."""

    # The entities that components gave a role, and the role, in the order they were registered
    roles: list[tuple[ID, str]] = field(default_factory=list)
    # The entity ID buffer of each input, by input ID, created on first use
    buffers: dict[str, cg.MockObj] = field(default_factory=dict)


def _get_data() -> WizardData:
    # Imported here: the api package imports this module
    from . import _get_data as get_api_data

    return get_api_data().wizard


def register_entity_role(entity_id: ID, role: str) -> None:
    """Give an entity a role, a stable name that Home Assistant recognises it by on a wizard page.

    For a component to call while its config is validated, so the role is known before the wizard
    is built. The role is <component>.<name>; the component picks it or takes it from its config.
    The wizard only sends it when the entity is on one of its pages.
    """
    if len(role) > WIZARD_ROLE_MAX_LENGTH or not WIZARD_ROLE_PATTERN.fullmatch(role):
        raise ValueError(f"Invalid wizard role '{role}'")
    _get_data().roles.append((entity_id, role))


def _wizard_roles() -> dict[str, str]:
    """The role of every entity that has one, by its ESPHome id."""
    return {entity_id.id: role for entity_id, role in _get_data().roles}


def _wizard_text(max_length: int) -> Callable[[Any], str]:
    """A string passed to Home Assistant verbatim, so it may be a [%key:...%] translation placeholder."""
    return cv.All(cv.string_strict, cv.Length(max=max_length))


def _wizard_strings(max_length: int) -> Callable[[Any], list[str]]:
    """A single string or a list of strings, always validated to a non-empty list."""
    return cv.All(
        cv.ensure_list(cv.All(cv.string_strict, cv.Length(min=1, max=max_length))),
        cv.Length(min=1),
    )


# Mirrors Home Assistant's EntityFilterSelectorConfig
WIZARD_ENTITY_FILTER_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_INTEGRATION): cv.All(
                cv.string_strict, cv.Length(min=1, max=WIZARD_FILTER_MAX_LENGTH)
            ),
            cv.Optional(CONF_DOMAIN): _wizard_strings(WIZARD_FILTER_MAX_LENGTH),
            cv.Optional(CONF_DEVICE_CLASS): _wizard_strings(WIZARD_FILTER_MAX_LENGTH),
            cv.Optional(CONF_SUPPORTED_FEATURES): _wizard_strings(
                WIZARD_SUPPORTED_FEATURE_MAX_LENGTH
            ),
        }
    ),
    cv.has_at_least_one_key(
        CONF_INTEGRATION, CONF_DOMAIN, CONF_DEVICE_CLASS, CONF_SUPPORTED_FEATURES
    ),
)

WIZARD_ENTITY_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(cg.EntityBase),
        cv.Optional(CONF_DESCRIPTION): _wizard_text(WIZARD_DESCRIPTION_MAX_LENGTH),
    }
)


def _validate_multiple(conf: ConfigType) -> ConfigType:
    if conf[CONF_MULTIPLE] and CONF_ENTITY in conf:
        raise cv.Invalid(
            "A linked input follows the state of exactly one Home Assistant entity, so multiple "
            "is only for standalone inputs (id)",
            path=[CONF_MULTIPLE],
        )
    return conf


# An input is either standalone (id declares a new WizardInput) or linked to a homeassistant entity that has no
# entity_id of its own: Home Assistant sets it
WIZARD_INPUT_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_ID): cv.declare_id(WizardInput),
            cv.Optional(CONF_ENTITY): cv.use_id(cg.EntityBase),
            cv.Optional(CONF_DESCRIPTION): _wizard_text(WIZARD_DESCRIPTION_MAX_LENGTH),
            cv.Optional(CONF_MULTIPLE, default=False): cv.boolean,
            cv.Optional(CONF_MAX_LENGTH): cv.int_range(
                min=WIZARD_ENTITY_ID_MAX_LENGTH, max=WIZARD_MULTIPLE_MAX_LENGTH
            ),
            cv.Optional(CONF_TARGET): cv.Schema(
                {
                    cv.Required(CONF_ENTITY): cv.All(
                        cv.ensure_list(WIZARD_ENTITY_FILTER_SCHEMA), cv.Length(min=1)
                    ),
                }
            ),
        }
    ),
    cv.has_exactly_one_key(CONF_ID, CONF_ENTITY),
    _validate_multiple,
    cv.only_when(CONF_MAX_LENGTH, CONF_MULTIPLE, True),
)

WIZARD_PAGE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_TITLE): _wizard_text(WIZARD_TITLE_MAX_LENGTH),
            cv.Optional(CONF_DESCRIPTION): _wizard_text(WIZARD_DESCRIPTION_MAX_LENGTH),
            cv.Optional(CONF_ENTITIES): cv.All(
                cv.ensure_list(WIZARD_ENTITY_SCHEMA), cv.Length(min=1)
            ),
            cv.Optional(CONF_INPUTS): cv.All(
                cv.ensure_list(WIZARD_INPUT_SCHEMA), cv.Length(min=1)
            ),
        }
    ),
    cv.has_at_least_one_key(CONF_ENTITIES, CONF_INPUTS),
)


def _wizard_inputs(wizard: ConfigType) -> list[ConfigType]:
    return [conf for page in wizard[CONF_PAGES] for conf in page.get(CONF_INPUTS, [])]


def _wizard_input_id(conf: ConfigType) -> ID:
    """The ID that names an input: the one a standalone input declares, or its linked entity."""
    return conf[CONF_ID] if CONF_ID in conf else conf[CONF_ENTITY]


def _validate_unique_wizard_inputs(wizard: ConfigType) -> ConfigType:
    """An input is identified on the wire by a hash of its ID, so IDs and hashes must be unique."""
    seen: dict[int, str] = {}
    for conf in _wizard_inputs(wizard):
        input_id = _wizard_input_id(conf).id
        if (key := fnv1_hash(input_id)) in seen:
            if seen[key] == input_id:
                raise cv.Invalid(f"Wizard input '{input_id}' is used more than once")
            raise cv.Invalid(
                f"Wizard inputs '{seen[key]}' and '{input_id}' have the same hash, rename one"
            )
        seen[key] = input_id
    return wizard


WIZARD_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_PAGES): cv.All(
                cv.ensure_list(WIZARD_PAGE_SCHEMA), cv.Length(min=1)
            ),
        }
    ),
    _validate_unique_wizard_inputs,
)

# Platforms of the homeassistant component that a wizard input can stand for
WIZARD_INPUT_DOMAINS = (
    "binary_sensor",
    "button",
    "light",
    "number",
    "select",
    "sensor",
    "switch",
    "text",
    "text_sensor",
)
# Platforms that act on one family of Home Assistant domains, which the input's filters must stay within
WIZARD_DOMAIN_LIMITED_PLATFORMS = (
    "button",
    "light",
    "number",
    "select",
    "switch",
    "text",
)


def _wizard_input_size(conf: ConfigType) -> int:
    return conf.get(CONF_MAX_LENGTH, WIZARD_ENTITY_ID_MAX_LENGTH) + 1


def _wizard_input_buffer(conf: ConfigType) -> cg.MockObj:
    """The buffer an input's entity ID is written to, declared once by whichever caller comes first."""
    input_id = _wizard_input_id(conf)
    data = _get_data()
    if (buffer := data.buffers.get(input_id.id)) is None:
        owner = ID(input_id.id, type=WizardInput)
        buffer = cg.static_buffer(owner, cg.char, _wizard_input_size(conf))
        data.buffers[input_id.id] = buffer
    return buffer


def _linked_inputs(api_config: ConfigType) -> dict[str, ConfigType]:
    """The inputs linked to a homeassistant entity, by the entity's ID."""
    if (wizard := api_config.get(CONF_WIZARD)) is None:
        return {}
    return {
        conf[CONF_ENTITY].id: conf
        for conf in _wizard_inputs(wizard)
        if CONF_ENTITY in conf
    }


def wizard_input_buffer(entity_id: ID) -> cg.MockObj | None:
    """The buffer holding the entity ID of a linked wizard input, or None if the entity is not one."""
    conf = _linked_inputs(CORE.config.get(API_DOMAIN, {})).get(entity_id.id)
    return None if conf is None else _wizard_input_buffer(conf)


# The C++ base class of each kind of entity a wizard page can show, and the platform an API client
# knows it by. An entity key is only unique within its platform, so the wizard sends both.
WIZARD_ENTITY_PLATFORMS: dict[str, str] = {
    "alarm_control_panel::AlarmControlPanel": "alarm_control_panel",
    "binary_sensor::BinarySensor": "binary_sensor",
    "button::Button": "button",
    "climate::Climate": "climate",
    "cover::Cover": "cover",
    "datetime::DateEntity": "date",
    "datetime::DateTimeEntity": "datetime",
    "datetime::TimeEntity": "time",
    "event::Event": "event",
    "fan::Fan": "fan",
    "humidifier::Humidifier": "humidifier",
    "infrared::Infrared": "infrared",
    "light::LightState": "light",
    "lock::Lock": "lock",
    "number::Number": "number",
    "radio_frequency::RadioFrequency": "radio_frequency",
    "select::Select": "select",
    "sensor::Sensor": "sensor",
    "switch_::Switch": "switch",
    "text::Text": "text",
    "text_sensor::TextSensor": "text_sensor",
    "update::UpdateEntity": "update",
    "valve::Valve": "valve",
    "water_heater::WaterHeater": "water_heater",
}


def _wizard_entity_platform(
    config: fv.FinalValidateConfig, entity_id: ID
) -> str | None:
    """The platform of an entity, from the C++ class it is declared with, as some entities are not
    declared under their platform (the sensors of gps:, for example)."""
    declared: ID = config.get_config_for_path(config.get_path_for_id(entity_id))
    for cls in (declared.type, *declared.type.parents):
        if (platform := WIZARD_ENTITY_PLATFORMS.get(str(cls))) is not None:
            return platform
    return None


def wizard_input_ids(api_config: ConfigType) -> set[str]:
    """The IDs of the entities that are linked inputs of the wizard in the given api config."""
    return set(_linked_inputs(api_config))


def _wizard_input_declaration(
    config: fv.FinalValidateConfig, entity_id: ID
) -> tuple[str, ConfigType]:
    """The domain (like sensor) and the config an input ID is declared in."""
    path = config.get_path_for_id(entity_id)[:-1]
    return path[0], config.get_config_for_path(path)


def _wizard_input_filters(
    conf: ConfigType, config: fv.FinalValidateConfig
) -> list[ConfigType]:
    """The entity filters of an input, with the defaults of a domain limited linked platform."""
    if (filters := conf.get(CONF_TARGET, {}).get(CONF_ENTITY)) is not None:
        return filters
    if CONF_ENTITY in conf:
        domain, _ = _wizard_input_declaration(config, conf[CONF_ENTITY])
        if domains := _wizard_default_domains(domain):
            return [{CONF_DOMAIN: domains}]
    return []


def _wizard_defines(wizard: ConfigType) -> set[str]:
    """The defines for the parts of the wizard the configuration uses, so the rest is not compiled."""
    inputs = _wizard_inputs(wizard)
    defines = {"USE_API_WIZARD"}
    if inputs:
        defines.add("USE_API_WIZARD_INPUTS")
    if any(CONF_ENTITY in conf for conf in inputs):
        defines.add("USE_API_WIZARD_LINKED_INPUTS")
    if any(CONF_ID in conf for conf in inputs):
        defines.add("USE_API_WIZARD_STANDALONE_INPUTS")
    if any(conf.get(CONF_MULTIPLE) for conf in inputs):
        defines.add("USE_API_WIZARD_MULTIPLE_INPUTS")
    return defines


def _wizard_default_domains(domain: str) -> list[str] | None:
    """The domains Home Assistant entities can be picked from when the input sets no target."""
    if domain in WIZARD_DOMAIN_LIMITED_PLATFORMS:
        platform = importlib.import_module(f"esphome.components.homeassistant.{domain}")
        return list(platform.SUPPORTED_DOMAINS)
    return None


def _validate_wizard_input(conf: ConfigType) -> ConfigType:
    if CONF_ENTITY not in conf:
        return conf
    domain, declaration = _wizard_input_declaration(
        fv.full_config.get(), conf[CONF_ENTITY]
    )
    if (
        declaration.get(CONF_PLATFORM) != HOMEASSISTANT_DOMAIN
        or domain not in WIZARD_INPUT_DOMAINS
    ):
        raise cv.Invalid(
            f"Wizard input '{conf[CONF_ENTITY].id}' must be a homeassistant "
            f"{', '.join(WIZARD_INPUT_DOMAINS)} entity"
        )
    if CONF_ENTITY_ID in declaration:
        # An entity_id in the configuration is a static entry, which is kept apart from the dynamic ones
        raise cv.Invalid(
            f"'{conf[CONF_ENTITY].id}' has an entity_id set in its configuration, so it cannot be a "
            "wizard input. Remove entity_id to let Home Assistant set it through the wizard."
        )
    if domain in WIZARD_DOMAIN_LIMITED_PLATFORMS:
        supported = _wizard_default_domains(domain)
        for entity_filter in conf.get(CONF_TARGET, {}).get(CONF_ENTITY, []):
            if not (domains := entity_filter.get(CONF_DOMAIN)):
                raise cv.Invalid(
                    f"Every filter of a homeassistant {domain} input must set domain"
                )
            if unsupported := [d for d in domains if d not in supported]:
                raise cv.Invalid(
                    f"The homeassistant {domain} does not support the domain(s) "
                    f"{', '.join(unsupported)}. Supported: {', '.join(supported)}"
                )
    return conf


def _validate_wizard_entity_exposed(value: ID) -> ID:
    """Reject entities that are internal, as they are not exposed over the API, have no name, or
    are of a platform the wizard does not know.

    The key a client knows an entity by is a hash of its name. Without a name of its own, the
    device works the name out at runtime from its friendly name, which can add the MAC address,
    so the key cannot be known when the wizard is built.
    """
    _, declaration = _wizard_input_declaration(fv.full_config.get(), value)
    if declaration.get(CONF_INTERNAL, False):
        raise cv.Invalid(
            f"Entity '{value.id}' is internal, so it is not exposed over the API "
            "and cannot be used in the wizard"
        )
    if not declaration.get(CONF_NAME):
        raise cv.Invalid(
            f"Entity '{value.id}' has no name of its own, so its key is not known "
            "when the wizard is built. Give it a name to use it in the wizard"
        )
    if _wizard_entity_platform(fv.full_config.get(), value) is None:
        raise cv.Invalid(
            f"Entity '{value.id}' is not of a platform the wizard can show"
        )
    return value


_WIZARD_FINAL_VALIDATE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_WIZARD): {
            cv.Optional(CONF_PAGES): [
                {
                    cv.Optional(CONF_ENTITIES): [
                        {cv.Optional(CONF_ID): _validate_wizard_entity_exposed}
                    ],
                    cv.Optional(CONF_INPUTS): [_validate_wizard_input],
                }
            ]
        }
    },
    extra=cv.ALLOW_EXTRA,
)


def _validate_unique_wizard_roles(wizard: ConfigType) -> None:
    """A role tells Home Assistant which entity it is, so no two entities of the wizard may share one."""
    roles = _wizard_roles()
    seen: dict[str, str] = {}
    for page in wizard[CONF_PAGES]:
        for conf in page.get(CONF_ENTITIES, []):
            entity_id = conf[CONF_ID].id
            if (role := roles.get(entity_id)) is None:
                continue
            if (other := seen.get(role)) is not None and other != entity_id:
                raise cv.Invalid(
                    f"Wizard entities '{other}' and '{entity_id}' both have the role '{role}'. "
                    "Keep only one of them in the wizard, or change the role of one "
                    "if its configuration sets it",
                    path=[CONF_WIZARD],
                )
            seen[role] = entity_id


def final_validate(config: ConfigType) -> None:
    """Final validation of the wizard in the given api config, if it has one."""
    _WIZARD_FINAL_VALIDATE_SCHEMA(config)
    if (wizard := config.get(CONF_WIZARD)) is not None:
        _validate_unique_wizard_roles(wizard)
        size = len(wizard_blob(wizard, fv.full_config.get()))
        if size > WIZARD_RESPONSE_MAX_SIZE:
            raise cv.Invalid(
                f"The compressed wizard is {size} bytes, {size - WIZARD_RESPONSE_MAX_SIZE} "
                f"bytes over the {WIZARD_RESPONSE_MAX_SIZE} bytes one API message can hold. "
                "Shorten the texts or use fewer pages, entities or filters",
                path=[CONF_WIZARD],
            )


WIZARD_INPUT_IS_SET_SCHEMA = cv.maybe_simple_value(
    {cv.Required(CONF_ID): cv.use_id(WizardInput)}, key=CONF_ID
)

# Only for standalone inputs: a linked input is read through its homeassistant entity
automation.register_apply_condition(
    "api.wizard.input_is_set", WIZARD_INPUT_IS_SET_SCHEMA, "has_entity_id()"
)


def _entity_document(
    conf: ConfigType, config: fv.FinalValidateConfig, roles: dict[str, str]
) -> ConfigType:
    """An entity of the device that the page shows, keyed as ListEntitiesResponse keys it."""
    _, declaration = _wizard_input_declaration(config, conf[CONF_ID])
    document: ConfigType = {
        "key": fnv1_hash_name(declaration[CONF_NAME]),
        "platform": _wizard_entity_platform(config, conf[CONF_ID]),
    }
    if (device := declaration.get(CONF_DEVICE_ID)) is not None:
        document["device_id"] = fnv1a_32bit_hash(device.id)
    if description := conf.get(CONF_DESCRIPTION):
        document[CONF_DESCRIPTION] = description
    if (role := roles.get(conf[CONF_ID].id)) is not None:
        document["role"] = role
    return document


def _input_document(conf: ConfigType, config: fv.FinalValidateConfig) -> ConfigType:
    document: ConfigType = {"key": fnv1_hash(_wizard_input_id(conf).id)}
    if description := conf.get(CONF_DESCRIPTION):
        document[CONF_DESCRIPTION] = description
    if conf.get(CONF_MULTIPLE):
        document["multiple"] = True
    if (max_length := conf.get(CONF_MAX_LENGTH)) is not None:
        document["max_length"] = max_length
    if filters := _wizard_input_filters(conf, config):
        document["entity_filters"] = [dict(entity_filter) for entity_filter in filters]
    return document


def wizard_document(wizard: ConfigType, config: fv.FinalValidateConfig) -> ConfigType:
    """The wizard as the JSON document the device sends, before it is serialised.

    This is the format Home Assistant reads, and api.proto documents it for clients. Version 1:

        {"version": 1,
         "pages": [{"title": "...", "description": "...",
           "entities": [{"key": 123, "platform": "sensor", "device_id": 456,
                         "description": "...", "role": "..."}],
           "inputs": [{"key": 789, "description": "...", "multiple": true, "max_length": 1023,
             "entity_filters": [{"integration": "...", "domain": ["..."],
                                 "device_class": ["..."], "supported_features": ["..."]}]}]}]}

    Anything empty or unset, and every empty list, is left out. Strings are passed through as
    written, so they may be Home Assistant translation placeholders.

    - An entity key is the key ListEntitiesResponse sends for the entity: the FNV-1 hash of the
      object id made from its name (entity_helpers). device_id is the hash of the ESPHome id of
      the device it belongs to (esphome/core/config.py), and is left out for the main device.
    - An entity platform is the platform of the entity: sensor, switch and so on, or date, time or
      datetime for an entity of the datetime component. A key is only unique within its platform
      and device, so a client matches an entity by platform, device_id and key together. A client
      that does not know platform ignores it, so the version stays 1.
    - An entity role is a stable name, always <component>.<name>, that the component of the entity
      gives it with register_entity_role, so Home Assistant can recognise the entity. The name
      is fixed by the component or, where it has an option for it, by the configuration. No two
      entities of a wizard share a role. A client that does not know role ignores it, so the
      version stays 1.
    - An input key is the FNV-1 hash of the ESPHome id of the input, or of the linked entity. A linked
      entity must not set entity_id, as that is a static entry kept apart from the ones the wizard sets.
    - multiple means the user may pick several entities. The client sends them in one
      WizardInputSetRequest as a comma separated list ("calendar.a,calendar.b") with no spaces; the
      device trims spaces around each id and stores the list without them. The whole request is
      ignored when any id is empty or has no '.', or when the list without spaces does not fit
      max_length (only on a multiple input, 255 when left out). A single input is ignored when the id
      is empty, longer than 255 bytes or has no '.'. The version stays 1: a client that does not know
      multiple ignores it, shows a single picker and sends one entity id, which a multiple input
      accepts.
    - entity_filters are the filters of the input, or the default filters of a linked switch,
      number, text, select or button.
    """
    pages: list[ConfigType] = []
    roles = _wizard_roles()
    for page in wizard[CONF_PAGES]:
        document: ConfigType = {}
        for key in (CONF_TITLE, CONF_DESCRIPTION):
            if value := page.get(key):
                document[key] = value
        if entities := [
            _entity_document(e, config, roles) for e in page.get(CONF_ENTITIES, [])
        ]:
            document[CONF_ENTITIES] = entities
        if inputs := [_input_document(i, config) for i in page.get(CONF_INPUTS, [])]:
            document[CONF_INPUTS] = inputs
        pages.append(document)
    return {"version": WIZARD_JSON_VERSION, CONF_PAGES: pages}


def wizard_blob(wizard: ConfigType, config: fv.FinalValidateConfig) -> bytes:
    """The wizard document as compact, sorted UTF-8 JSON in a single zstd frame."""
    text = json.dumps(
        wizard_document(wizard, config),
        separators=(",", ":"),
        sort_keys=True,
        ensure_ascii=False,
    )
    return zstd_module().compress(text.encode("utf-8"), level=WIZARD_ZSTD_LEVEL)


async def to_code(wizard: ConfigType) -> None:
    """Emit the compressed wizard, the table of inputs and the defines.

    The API reads both tables from its own sources, so they are externally linked PROGMEM arrays.
    """
    blob = wizard_blob(wizard, CORE.config)
    cg.extern_progmem_array("esphome::api::API_WIZARD_DATA", cg.uint8, list(blob))
    cg.add_define("API_WIZARD_DATA_SIZE", len(blob))
    for define in sorted(_wizard_defines(wizard)):
        cg.add_define(define)
    entries: list[cg.RawExpression] = []
    for conf in _wizard_inputs(wizard):
        input_id = _wizard_input_id(conf)
        # A linked entity takes its buffer from wizard_input_buffer()
        buffer = _wizard_input_buffer(conf)
        if CONF_ID in conf:
            cg.new_Pvariable(input_id, buffer)
        key = fnv1_hash(input_id.id)
        if conf[CONF_MULTIPLE]:
            size = _wizard_input_size(conf)
            entries.append(cg.RawExpression(f"{{{key}u, {buffer}, {size}}}"))
        else:
            entries.append(cg.RawExpression(f"{{{key}u, {buffer}}}"))
    if entries:
        cg.extern_progmem_array(
            "esphome::api::API_WIZARD_INPUTS",
            cg.esphome_ns.namespace("api").struct("WizardInputEntry"),
            entries,
        )
        cg.add_define("API_WIZARD_INPUT_COUNT", len(entries))
