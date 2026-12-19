from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import filesystem, logger, storage, time as time_
import esphome.config_validation as cv
from esphome.const import (
    CONF_ARGS,
    CONF_DATA,
    CONF_FORMAT,
    CONF_ID,
    CONF_LEVEL,
    CONF_LOGGER,
    CONF_PATH,
    CONF_TEXT,
    CONF_TIME,
    CONF_TIME_ID,
    CONF_TO,
)
from esphome.core import CORE, ID, EsphomeError, Lambda
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType, TemplateArgsType

CODEOWNERS = ["@esphome/core"]
# No DEPENDENCIES: `image: platform: file` loads this component too, and does not need a filesystem
DOMAIN = "file"
MULTI_CONF = True
MULTI_CONF_NO_DEFAULT = True

CONF_APPEND = "append"
CONF_FILE_ID = "file_id"
CONF_MAX_PATH_LENGTH = "max_path_length"
CONF_MAX_SIZE = "max_size"
CONF_PARENT_ONLY = "parent_only"
CONF_SYNC_INTERVAL = "sync_interval"
CONF_TIME_FORMAT = "time_format"
CONF_UPDATE_PATH = "update_path"

file_ns = cg.esphome_ns.namespace("file")
FileRef = file_ns.class_("FileRef")
FileLog = file_ns.class_("FileLog", cg.Component)
FsError = cg.esphome_ns.namespace("filesystem").enum("FsError", is_class=True)


def get_filesystem_id(file_id: ID) -> ID:
    """The id of the filesystem that a `file:` entry is on. Call it from to_code."""
    return fv.get_declaring_config(file_id, CORE.config)[filesystem.CONF_FILESYSTEM_ID]


def _validate_paths(config: ConfigType) -> ConfigType:
    limit = config[CONF_MAX_PATH_LENGTH]
    if len(config.get(CONF_PATH, "").encode()) > limit:
        msg = f"The path is longer than {CONF_MAX_PATH_LENGTH} ({limit} bytes)"
        raise cv.Invalid(msg, path=[CONF_PATH])
    if CONF_LOGGER not in config:
        return config
    if CONF_PATH not in config:
        msg = f"A file with '{CONF_LOGGER}' needs a '{CONF_PATH}'"
        raise cv.Invalid(msg, path=[CONF_LOGGER])
    # Room for the .1 of the previous log, within the 255-byte limit
    if limit > 253:
        msg = f"A file with '{CONF_LOGGER}' needs {CONF_MAX_PATH_LENGTH} of at most 253"
        raise cv.Invalid(msg, path=[CONF_MAX_PATH_LENGTH])
    return config


_LOG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FileLog),
        cv.Optional(CONF_LEVEL, default="DEBUG"): logger.is_log_level,
        cv.Optional(CONF_TIME_ID): cv.use_id(time_.RealTimeClock),
        cv.Optional(CONF_MAX_SIZE): storage.storage_size_range(
            min_size=1024, max_size=0x7FFFFFFF
        ),
        # How often the collected lines are written and the file synced
        cv.Optional(CONF_SYNC_INTERVAL, default="10s"): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(min=cv.TimePeriod(seconds=1), max=cv.TimePeriod(days=1)),
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


@schema_extractor("schema")
def _validate_log(value: object) -> ConfigType:
    """The log options; an empty `logger:` takes the defaults."""
    if value is SCHEMA_EXTRACT:
        return _LOG_SCHEMA
    cv.requires_component(logger.DOMAIN)(value)
    return _LOG_SCHEMA({} if value is None else value)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(FileRef),
            cv.GenerateID(filesystem.CONF_FILESYSTEM_ID): cv.use_id(
                filesystem.Filesystem
            ),
            cv.Optional(CONF_PATH): filesystem.validate_path,
            cv.Optional(CONF_MAX_PATH_LENGTH, default=64): cv.int_range(min=1, max=255),
            cv.Optional(CONF_LOGGER): _validate_log,
        }
    ),
    _validate_paths,
)

FILE_ID_SCHEMA = automation.maybe_simple_id({cv.GenerateID(): cv.use_id(FileRef)})

automation.register_apply_condition("file.exists", FILE_ID_SCHEMA, "exists()")
automation.register_apply_condition("file.is_file", FILE_ID_SCHEMA, "is_file()")
automation.register_apply_condition(
    "file.is_directory", FILE_ID_SCHEMA, "is_directory()"
)


def _check_new_path(name: str, config: ConfigType, key: str) -> None:
    """Refuse a literal new path that is longer than the file's max_path_length."""
    path = config[key]
    if isinstance(path, Lambda):
        return
    limit = fv.get_declaring_config(config[CONF_ID], CORE.config)[CONF_MAX_PATH_LENGTH]
    if len(path.encode()) > limit:
        raise EsphomeError(
            f"{name}: the path '{path}' is longer than {CONF_MAX_PATH_LENGTH} of '{config[CONF_ID]}' ({limit} bytes)"
        )


def _register_new_path_action(
    name: str, schema: cv.Schema, key: str, field: automation.ApplyCall
) -> None:
    """Register an action that changes the path, checking a literal new path at build time."""
    builder = automation.apply_action_builder(name, schema, field)

    @automation.register_action(name, automation.ApplyAction, schema, synchronous=True)
    async def new_path_to_code(
        config: ConfigType, *args: Any, **kwargs: Any
    ) -> MockObj:
        if config.get(CONF_UPDATE_PATH, True):
            _check_new_path(name, config, key)
        return await builder(config, *args, **kwargs)


_register_new_path_action(
    "file.set_path",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            cv.Required(CONF_PATH): cv.templatable(filesystem.validate_path),
        },
        key=CONF_PATH,
    ),
    CONF_PATH,
    automation.ApplyCall("set_path({})", ((CONF_PATH, cg.std_string),)),
)


automation.register_apply_action(
    "file.remove", FILE_ID_SCHEMA, automation.ApplyCall("remove()")
)

_register_new_path_action(
    "file.rename",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            cv.Required(CONF_TO): cv.templatable(filesystem.validate_path),
            cv.Optional(CONF_UPDATE_PATH, default=True): cv.boolean,
        }
    ),
    CONF_TO,
    automation.ApplyCall(
        "rename({}, {})", ((CONF_TO, cg.std_string), (CONF_UPDATE_PATH, cg.bool_))
    ),
)


automation.register_apply_action(
    "file.copy",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            cv.Required(CONF_TO): cv.templatable(filesystem.validate_path),
        }
    ),
    automation.ApplyCall("copy_to({})", ((CONF_TO, cg.std_string),)),
)

automation.register_apply_action(
    "file.mkdir",
    automation.maybe_simple_id(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            cv.Optional(CONF_PARENT_ONLY, default=False): cv.boolean,
        }
    ),
    automation.ApplyCall("make_directories({})", ((CONF_PARENT_ONLY, cg.bool_),)),
)


def _validate_text_format(config: ConfigType) -> ConfigType:
    if CONF_FORMAT in config:
        if CONF_TIME in config:
            raise cv.Invalid(
                f"'{CONF_TIME}' goes with '{CONF_TIME_FORMAT}'", path=[CONF_TIME]
            )
        return logger.validate_printf({CONF_ARGS: [], **config})
    if config.get(CONF_ARGS):
        raise cv.Invalid(f"'{CONF_ARGS}' goes with '{CONF_FORMAT}'", path=[CONF_ARGS])
    config.pop(CONF_ARGS, None)
    if CONF_TIME not in config:
        config[CONF_TIME] = cv.use_id(time_.RealTimeClock)(None)
    return config


FILE_WRITE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            # printf-style text, as in logger.log, or the time as strftime formats it, as in lvgl.
            # Inline, not a module-level schema, so the language schema dump keeps it.
            cv.Optional(CONF_TEXT): cv.Any(
                cv.All(
                    cv.Schema(
                        {
                            cv.Optional(CONF_FORMAT): cv.string,
                            cv.Optional(CONF_ARGS): cv.ensure_list(cv.lambda_),
                            cv.Optional(CONF_TIME_FORMAT): cv.string,
                            cv.Optional(CONF_TIME): cv.templatable(
                                cv.use_id(time_.RealTimeClock)
                            ),
                        }
                    ),
                    cv.has_exactly_one_key(CONF_FORMAT, CONF_TIME_FORMAT),
                    _validate_text_format,
                ),
                cv.templatable(cv.string),
            ),
            cv.Optional(CONF_DATA): cv.templatable(cv.ensure_list(cv.hex_uint8_t)),
            cv.Optional(CONF_APPEND, default=True): cv.boolean,
        }
    ),
    cv.has_exactly_one_key(CONF_TEXT, CONF_DATA),
)


# One builder for each value of append, which is a constant
_WRITE_DATA = {
    append: automation.apply_action_builder(
        "file.write",
        FILE_WRITE_SCHEMA,
        automation.ApplyBytes(CONF_DATA, f"write({{}}, {str(append).lower()})"),
    )
    for append in (True, False)
}


@automation.register_action(
    "file.write", automation.ApplyAction, FILE_WRITE_SCHEMA, synchronous=True
)
async def file_write_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    if CONF_DATA in config:
        return await _WRITE_DATA[config[CONF_APPEND]](
            config, action_id, template_arg, args
        )
    parent = await automation.apply_parent(config)
    append = "true" if config[CONF_APPEND] else "false"
    text = config[CONF_TEXT]
    if isinstance(text, Lambda):
        bind = await automation.bind_lambda(text, args, cg.std_string, "esphome__text")
        statements = [
            bind,
            f"{parent}->write(esphome__text.data(), esphome__text.size(), {append});",
        ]
    elif isinstance(text, dict) and CONF_TIME_FORMAT in text:
        source = text[CONF_TIME]
        if isinstance(source, Lambda):
            now = await automation.call_user_lambda(source, args, cg.ESPTime)
        else:
            now = f"{automation.parent_ref(await cg.get_variable(source))}->now()"
        statements = [
            # Not const: strftime_to() is not a const method
            f"ESPTime esphome__time = {now};",
            "char esphome__text[ESPTime::STRFTIME_BUFFER_SIZE];",
            f"const size_t esphome__len = esphome__time.strftime_to(esphome__text, {cg.safe_exp(text[CONF_TIME_FORMAT])});",
            f"{parent}->write(esphome__text, esphome__len, {append});",
        ]
    elif isinstance(text, dict):
        # The args are C++ expressions, so they go through the lambda processing that resolves id()
        call_args = "".join(f", {arg}" for arg in text[CONF_ARGS])
        body = Lambda(
            f"return {parent}->write_printf({append}, {cg.safe_exp(text[CONF_FORMAT])}{call_args});"
        )
        call = await automation.call_user_lambda(body, args, FsError)
        statements = [f"{call};"]
    else:
        statements = [
            f"{parent}->write({automation.literal_with_length(config, text)}, {append});"
        ]
    return automation.apply_statements_action(action_id, template_arg, args, statements)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_FILE")
    fs = await cg.get_variable(config[filesystem.CONF_FILESYSTEM_ID])
    var = cg.new_Pvariable(
        config[CONF_ID],
        fs,
        config[CONF_MAX_PATH_LENGTH],
        config.get(CONF_PATH, cg.nullptr),
    )
    if (log := config.get(CONF_LOGGER)) is not None:
        cg.add_define("USE_FILE_LOG")
        log_var = cg.new_Pvariable(
            log[CONF_ID],
            var,
            logger.LOG_LEVELS[log[CONF_LEVEL]],
            log.get(CONF_MAX_SIZE, 0),
            log[CONF_SYNC_INTERVAL].total_milliseconds,
        )
        await cg.register_component(log_var, log)
        logger.request_log_listener()
        # The log file stays open
        filesystem.request_open_handles(config[filesystem.CONF_FILESYSTEM_ID])
        if (time_id := log.get(CONF_TIME_ID)) is not None:
            cg.add(log_var.set_time(await cg.get_variable(time_id)))
