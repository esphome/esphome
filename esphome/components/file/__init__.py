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
    CONF_TIME_ID,
    CONF_TO,
)
from esphome.core import ID, Lambda
from esphome.cpp_generator import MockObj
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
CONF_UPDATE_PATH = "update_path"

file_ns = cg.esphome_ns.namespace("file")
FileRef = file_ns.class_("FileRef")
FileLog = file_ns.class_("FileLog", cg.Component)
FsError = cg.esphome_ns.namespace("filesystem").enum("FsError", is_class=True)


def _validate_path_length(config: ConfigType) -> ConfigType:
    if (path := config.get(CONF_PATH)) is not None and len(path.encode()) > config[
        CONF_MAX_PATH_LENGTH
    ]:
        raise cv.Invalid(
            f"The path is longer than {CONF_MAX_PATH_LENGTH} ({config[CONF_MAX_PATH_LENGTH]} bytes)",
            path=[CONF_PATH],
        )
    return config


def _validate_log_path(config: ConfigType) -> ConfigType:
    if CONF_LOGGER in config and CONF_PATH not in config:
        raise cv.Invalid(
            f"A file with '{CONF_LOGGER}' needs a '{CONF_PATH}'", path=[CONF_LOGGER]
        )
    return config


_LOG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FileLog),
        cv.Optional(CONF_LEVEL, default="DEBUG"): logger.is_log_level,
        cv.Optional(CONF_TIME_ID): cv.use_id(time_.RealTimeClock),
        # The previous log is kept as <path>.1, so the logs can take twice this size
        cv.Optional(CONF_MAX_SIZE): storage.storage_size_range(min_size=1024),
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
    _validate_path_length,
    _validate_log_path,
)

FILE_ID_SCHEMA = automation.maybe_simple_id({cv.GenerateID(): cv.use_id(FileRef)})

automation.register_apply_condition("file.exists", FILE_ID_SCHEMA, "exists()")
automation.register_apply_condition("file.is_file", FILE_ID_SCHEMA, "is_file()")
automation.register_apply_condition(
    "file.is_directory", FILE_ID_SCHEMA, "is_directory()"
)

automation.register_apply_action(
    "file.set_path",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            cv.Required(CONF_PATH): cv.templatable(filesystem.validate_path),
        },
        key=CONF_PATH,
    ),
    automation.ApplyField(CONF_PATH, "set_path", cg.std_string),
)

automation.register_apply_action(
    "file.remove", FILE_ID_SCHEMA, automation.ApplyCall("remove()")
)

automation.register_apply_action(
    "file.rename",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            cv.Required(CONF_TO): cv.templatable(filesystem.validate_path),
            cv.Optional(CONF_UPDATE_PATH, default=True): cv.boolean,
        }
    ),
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

_FORMAT_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_FORMAT): cv.string,
            cv.Optional(CONF_ARGS, default=list): cv.ensure_list(cv.lambda_),
        }
    ),
    logger.validate_printf,
)

FILE_WRITE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(FileRef),
            cv.Optional(CONF_TEXT): cv.Any(_FORMAT_SCHEMA, cv.templatable(cv.string)),
            cv.Optional(CONF_DATA): cv.templatable(cv.ensure_list(cv.hex_uint8_t)),
            cv.Optional(CONF_APPEND, default=True): cv.boolean,
        }
    ),
    cv.has_exactly_one_key(CONF_TEXT, CONF_DATA),
)


@automation.register_action(
    "file.write", automation.ApplyAction, FILE_WRITE_SCHEMA, synchronous=True
)
async def file_write_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    parent = await automation.apply_parent(config)
    append = "true" if config[CONF_APPEND] else "false"
    if (data := config.get(CONF_DATA)) is not None:
        if isinstance(data, Lambda):
            bind = await automation.bind_lambda(
                data, args, cg.std_vector.template(cg.uint8), "esphome__data"
            )
            statements = [
                bind,
                f"{parent}->write(esphome__data.data(), esphome__data.size(), {append});",
            ]
        elif data:
            values = ", ".join(f"0x{b:02X}" for b in data)
            statements = [
                f"static const uint8_t esphome__data[] = {{{values}}};",
                f"{parent}->write(esphome__data, sizeof(esphome__data), {append});",
            ]
        else:
            statements = [f"{parent}->write(nullptr, 0, {append});"]
        return automation.apply_statements_action(
            action_id, template_arg, args, statements
        )
    text = config[CONF_TEXT]
    if isinstance(text, Lambda):
        bind = await automation.bind_lambda(text, args, cg.std_string, "esphome__text")
        statements = [
            bind,
            f"{parent}->write(esphome__text.data(), esphome__text.size(), {append});",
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
        )
        await cg.register_component(log_var, log)
        logger.request_log_listener()
        # The log file stays open
        filesystem.request_open_handles(config[filesystem.CONF_FILESYSTEM_ID])
        if (time_id := log.get(CONF_TIME_ID)) is not None:
            cg.add(log_var.set_time(await cg.get_variable(time_id)))
