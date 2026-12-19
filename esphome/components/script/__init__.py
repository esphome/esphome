from typing import Any

from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components.const import CONF_ON_STOP
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MODE, CONF_PARAMETERS, CONF_RESTART
from esphome.core import CORE, ID, EsphomeError
from esphome.cpp_generator import AssignmentExpression, MockObj, call_lambda
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
DOMAIN = "script"
script_ns = cg.esphome_ns.namespace("script")
Script = script_ns.class_("Script", automation.Trigger.template())
ScriptWaitAction = script_ns.class_("ScriptWaitAction", automation.Action, cg.Component)
# The fold of a script.wait with the merged runs around it
ApplyScriptWaitAction = script_ns.class_(
    "ApplyScriptWaitAction", automation.Action, cg.Component
)
ApplyScriptWaitEntry = script_ns.struct("ApplyScriptWaitEntry")
SingleScript = script_ns.class_("SingleScript", Script)
RestartScript = script_ns.class_("RestartScript", Script)
QueueingScript = script_ns.class_("QueueingScript", Script, cg.Component)
ParallelScript = script_ns.class_("ParallelScript", Script)

CONF_SINGLE = "single"
CONF_QUEUED = "queued"
CONF_PARALLEL = "parallel"
CONF_MAX_RUNS = "max_runs"
CONF_SCRIPT_STOP = "script.stop"

SCRIPT_MODES = {
    CONF_SINGLE: SingleScript,
    CONF_RESTART: RestartScript,
    CONF_QUEUED: QueueingScript,
    CONF_PARALLEL: ParallelScript,
}

PARAMETER_TYPE_TRANSLATIONS = {
    "string": "std::string",
    "boolean": "bool",
}


def get_script(script_id):
    scripts = CORE.config.get(DOMAIN, {})
    for script in scripts:
        if script.get(CONF_ID, None) == script_id:
            return script
    raise cv.Invalid(f"Script id '{script_id}' not found")


def check_max_runs(value):
    # Set default for queued mode to prevent unbounded queue growth
    if CONF_MAX_RUNS not in value and value[CONF_MODE] == CONF_QUEUED:
        value[CONF_MAX_RUNS] = 5

    if CONF_MAX_RUNS not in value:
        return value

    if value[CONF_MODE] not in [CONF_QUEUED, CONF_PARALLEL]:
        raise cv.Invalid(
            "The option 'max_runs' is only valid in 'queued' and 'parallel' mode.",
            path=[CONF_MAX_RUNS],
        )

    # Queued mode must have bounded queue (min 1), parallel mode can be unlimited (0)
    if value[CONF_MODE] == CONF_QUEUED and value[CONF_MAX_RUNS] < 1:
        raise cv.Invalid(
            "The option 'max_runs' must be at least 1 for queued mode.",
            path=[CONF_MAX_RUNS],
        )

    return value


def assign_declare_id(value):
    value = value.copy()
    value[CONF_ID] = cv.declare_id(SCRIPT_MODES[value[CONF_MODE]])(value[CONF_ID])
    return value


def parameters_to_template(args):
    template_args = []
    func_args = []
    script_arg_names = []
    for name, type_ in args.items():
        array = False
        if type_.endswith("[]"):
            array = True
            type_ = type_[:-2]
        type_ = PARAMETER_TYPE_TRANSLATIONS.get(type_, type_)
        if array:
            type_ = f"std::vector<{type_}>"
        type_ = cg.esphome_ns.namespace(type_)
        template_args.append(type_)
        func_args.append((type_, name))
        script_arg_names.append(name)
    template = cg.TemplateArguments(*template_args)
    return template, func_args


def validate_parameter_name(value):
    value = cv.string(value)
    if value != CONF_ID:
        return value
    raise cv.Invalid(f"Script's parameter name cannot be {CONF_ID}")


ALLOWED_PARAM_TYPE_CHARSET = set("abcdefghijklmnopqrstuvwxyz0123456789_:*&[]<>")


def validate_parameter_type(value):
    value = cv.string_strict(value)
    if set(value.lower()) <= ALLOWED_PARAM_TYPE_CHARSET:
        return value
    raise cv.Invalid("Parameter type contains invalid characters")


def _fill_script_stop_ids(value: Any, script_id: str) -> Any:
    """Give `script.stop` actions without an id in a raw action tree the id `script_id`.

    Containers are copied only along changed paths so untouched YAML nodes keep their source locations.
    """
    if isinstance(value, list):
        result = [
            {CONF_SCRIPT_STOP: {CONF_ID: script_id}}
            if item == CONF_SCRIPT_STOP
            else _fill_script_stop_ids(item, script_id)
            for item in value
        ]
        if all(new is old for new, old in zip(result, value, strict=True)):
            return value
        return result
    if not isinstance(value, dict):
        return value
    result = value
    for key, item in value.items():
        if key == CONF_SCRIPT_STOP and (
            item is None or (isinstance(item, dict) and CONF_ID not in item)
        ):
            new_item = {**(item or {}), CONF_ID: script_id}
        else:
            new_item = _fill_script_stop_ids(item, script_id)
        if new_item is not item:
            if result is value:
                result = value.copy()
            result[key] = new_item
    return result


def _fill_script_stop_ids_in_script(item: Any) -> Any:
    if isinstance(item, dict) and isinstance(script_id := item.get(CONF_ID), str):
        return _fill_script_stop_ids(item, script_id)
    return item


def default_script_stop_ids(value: Any) -> Any:
    """Make `script.stop` with no id, used inside a script, stop that script."""
    if isinstance(value, list):
        return [_fill_script_stop_ids_in_script(item) for item in value]
    # A single script may be given as a mapping instead of a list
    return _fill_script_stop_ids_in_script(value)


CONFIG_SCHEMA = cv.All(
    default_script_stop_ids,
    automation.validate_automation(
        {
            # Don't declare id as cv.declare_id yet, because the ID type
            # depends on the mode. Will be checked later with assign_declare_id
            cv.Required(CONF_ID): cv.string_strict,
            cv.Optional(CONF_MODE, default=CONF_SINGLE): cv.one_of(
                *SCRIPT_MODES, lower=True
            ),
            cv.Optional(CONF_MAX_RUNS): cv.int_range(min=0, max=100),
            cv.Optional(CONF_PARAMETERS, default={}): cv.Schema(
                {
                    validate_parameter_name: validate_parameter_type,
                }
            ),
            cv.Optional(CONF_ON_STOP): automation.validate_automation(single=True),
        },
        extra_validators=cv.All(check_max_runs, assign_declare_id),
    ),
)


async def to_code(config):
    # Register all variables first, so that scripts can use other scripts
    triggers = []
    for conf in config:
        template, func_args = parameters_to_template(conf[CONF_PARAMETERS])
        trigger = cg.new_Pvariable(conf[CONF_ID], template)
        # Add a human-readable name to the script
        cg.add(trigger.set_name(cg.LogStringLiteral(conf[CONF_ID].id)))

        cg.add_optional(trigger.set_max_runs, conf.get(CONF_MAX_RUNS))

        if conf[CONF_MODE] == CONF_QUEUED:
            await cg.register_component(trigger, conf)

        triggers.append((trigger, func_args, conf))

    if any(CONF_ON_STOP in conf for conf in config):
        cg.add_define("USE_SCRIPT_ON_STOP")
    for trigger, func_args, conf in triggers:
        await automation.build_automation(trigger, func_args, conf)
        if (stop_conf := conf.get(CONF_ON_STOP)) is not None:
            callback = await automation.build_trigger_callback([], stop_conf, params=[])
            cg.add(trigger.set_on_stop(callback))


@automation.register_action(
    "script.execute",
    automation.ApplyAction,
    maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(Script),
            cv.Optional(validate_parameter_name): cv.templatable(cv.valid),
        },
    ),
    synchronous=True,
)
async def script_execute_action_to_code(config, action_id, template_arg, args):
    def convert(type: str):
        def converter(value):
            if type == "std::string":
                return value
            if type == "bool":
                return cg.RawExpression(str(value).lower())
            if isinstance(value, (list, tuple)):
                return cg.ArrayInitializer(*value)
            return cg.RawExpression(str(value))

        return converter

    async def get_ordered_args(config, script_params):
        config_args = config.copy()
        config_args.pop(CONF_ID)

        # match script_args to the formal parameter order
        script_args = []
        for type, name in script_params:
            if name not in config_args:
                raise EsphomeError(
                    f"Missing parameter: '{name}' in script.execute {config[CONF_ID]}"
                )
            value = config_args[name]
            if cg.is_template(value):
                arg = await automation.call_user_lambda(value, args, type)
            else:
                arg = call_lambda(
                    await cg.templatable(value, args, type, convert(str(type)))
                )
            script_args.append(arg)
        return script_args

    script = get_script(config[CONF_ID])
    params = script.get(CONF_PARAMETERS, [])
    _, script_params = parameters_to_template(params)
    script_args = await get_ordered_args(config, script_params)

    parent = await automation.apply_parent(config)
    # Separate statements, because the order of evaluation inside one call is not defined
    names = [cg.MockObj(f"esphome__arg_{index}") for index in range(len(script_args))]
    statements = [
        str(cg.statement(AssignmentExpression("auto", "", name, arg)))
        for name, arg in zip(names, script_args, strict=True)
    ]
    moved = ", ".join(str(cg.std_ns.move(name)) for name in names)
    statements.append(f"{parent}->execute({moved});")
    return automation.apply_statements_action(action_id, template_arg, args, statements)


def _require_script_stop_id(config: ConfigType) -> ConfigType:
    # Inside a script the id has already been filled in by default_script_stop_ids
    if CONF_ID not in config:
        raise cv.Invalid(
            "'script.stop' without an id can only be used inside a script",
            path=[CONF_ID],
        )
    return config


automation.register_apply_action(
    CONF_SCRIPT_STOP,
    maybe_simple_id({cv.Optional(CONF_ID): cv.use_id(Script)}, _require_script_stop_id),
    automation.ApplyCall("stop()"),
)


@automation.register_action(
    "script.wait",
    ScriptWaitAction,
    maybe_simple_id({cv.Required(CONF_ID): cv.use_id(Script)}),
    synchronous=False,
)
async def script_wait_action_to_code(config, action_id, template_arg, args):
    full_id, paren = await cg.get_variable_with_full_id(config[CONF_ID])
    wait_args = cg.TemplateArguments(full_id.type, *template_arg)
    # Declared when the plan is emitted, but registered where it is in the YAML
    registration = cg.reserve_component_registration()

    def emit(id_: ID) -> MockObj:
        var = cg.new_Pvariable(id_, wait_args, paren)
        registration.register(var)
        return var

    def emit_folded(id_: ID, fns: list[Any]) -> MockObj:
        # The script's static address is in the flash entry, not in RAM
        id_.type = ApplyScriptWaitAction
        entry = automation.async_fold_entry(
            ApplyScriptWaitEntry.template(wait_args),
            fns,
            cg.RawExpression(cg.require_static_address(paren, "for script.wait")),
            constexpr=False,
        )
        var = cg.new_Pvariable(id_, wait_args, entry)
        registration.register(var)
        return var

    if (
        collected := automation.collect_async_action(action_id, emit, emit_folded)
    ) is not None:
        return collected
    return emit(action_id)


automation.register_apply_condition(
    "script.is_running",
    automation.maybe_simple_id({cv.Required(CONF_ID): cv.use_id(Script)}),
    "is_running()",
)
