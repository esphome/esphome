from esphome import automation
import esphome.codegen as cg
from esphome.components import text
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INITIAL_VALUE,
    CONF_LAMBDA,
    CONF_MAX_LENGTH,
    CONF_MIN_LENGTH,
    CONF_OPTIMISTIC,
    CONF_PATTERN,
    CONF_RESTORE_VALUE,
    CONF_SET_ACTION,
)
from esphome.core import ID

from .. import template_ns

# The root package holds the shared set_action.h header.
AUTO_LOAD = ["template"]
TemplateText = template_ns.class_("TemplateText", text.Text, cg.PollingComponent)

TextSaverBase = template_ns.class_("TemplateTextSaverBase")
TextSaverTemplate = template_ns.class_("TextSaver", TextSaverBase)

CONF_MAX_RESTORE_DATA_LENGTH = "max_restore_data_length"


def validate(config):
    if CONF_LAMBDA in config:
        if config[CONF_OPTIMISTIC]:
            raise cv.Invalid("optimistic cannot be used with lambda")
        if CONF_INITIAL_VALUE in config:
            raise cv.Invalid("initial_value cannot be used with lambda")
        if config[CONF_RESTORE_VALUE]:
            raise cv.Invalid("restore_value cannot be used with lambda")
    elif CONF_INITIAL_VALUE not in config:
        config[CONF_INITIAL_VALUE] = ""

    if not config[CONF_OPTIMISTIC] and CONF_SET_ACTION not in config:
        raise cv.Invalid(
            "Either optimistic mode must be enabled, or set_action must be set, to handle the text input being set."
        )

    with cv.prepend_path(CONF_MIN_LENGTH):
        if config[CONF_MIN_LENGTH] > config[CONF_MAX_LENGTH]:
            raise cv.Invalid("min_length must be less than or equal to max_length")
    return config


CONFIG_SCHEMA = cv.All(
    text.text_schema(TemplateText)
    .extend(
        {
            cv.Optional(CONF_MIN_LENGTH, default=0): cv.uint8_t,
            cv.Optional(CONF_MAX_LENGTH, default=255): cv.uint8_t,
            cv.Optional(CONF_PATTERN): cv.string,
            cv.Optional(CONF_LAMBDA): cv.returning_lambda,
            cv.Optional(CONF_OPTIMISTIC, default=False): cv.boolean,
            cv.Optional(CONF_SET_ACTION): automation.validate_automation(single=True),
            cv.Optional(CONF_INITIAL_VALUE): cv.string_strict,
            cv.Optional(CONF_RESTORE_VALUE, default=False): cv.boolean,
        }
    )
    .extend(cv.polling_component_schema("60s")),
    validate,
)


async def to_code(config):
    var = await text.new_text(
        config,
        min_length=config[CONF_MIN_LENGTH],
        max_length=config[CONF_MAX_LENGTH],
        pattern=config.get(CONF_PATTERN),
    )
    await cg.register_component(var, config)

    if CONF_LAMBDA in config:
        template_ = await cg.process_lambda(
            config[CONF_LAMBDA], [], return_type=cg.optional.template(cg.std_string)
        )
        cg.add(var.set_template(template_))

    else:
        cg.add(var.set_optimistic(config[CONF_OPTIMISTIC]))
        if initial_value_config := config.get(CONF_INITIAL_VALUE):
            cg.add(var.set_initial_value(initial_value_config))
        if config[CONF_RESTORE_VALUE]:
            saver_id = ID(
                f"{config[CONF_ID].id}_value_saver",
                is_declaration=True,
                type=TextSaverBase,
            )
            saver_type = TextSaverTemplate.template(
                cg.TemplateArguments(config[CONF_MAX_LENGTH])
            )
            saver = cg.Pvariable(saver_id, saver_type.new())
            cg.add(var.set_value_saver(saver))

    if (set_action := config.get(CONF_SET_ACTION)) is not None:
        cg.add_define("USE_TEMPLATE_TEXT_SET_ACTION")
        args = [(cg.std_string, "x")]
        cg.add(
            var.set_set_action(
                await automation.build_trigger_callback(args, set_action, args)
            )
        )
