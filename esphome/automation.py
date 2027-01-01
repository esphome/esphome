from collections.abc import Awaitable, Callable, Sequence
from contextvars import ContextVar
from dataclasses import dataclass, field
from functools import partial
import logging
import math
import re
import string
import struct
from typing import Any

import voluptuous as vol

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_ABOVE,
    CONF_ALL,
    CONF_ANY,
    CONF_AUTOMATION_ID,
    CONF_BELOW,
    CONF_CONDITION,
    CONF_COUNT,
    CONF_ELSE,
    CONF_ID,
    CONF_IF,
    CONF_THEN,
    CONF_TIME,
    CONF_TIMEOUT,
    CONF_TRIGGER_ID,
    CONF_TYPE_ID,
    CONF_UPDATE_INTERVAL,
)
from esphome.core import CORE, ID, EsphomeError, HexInt, Lambda
from esphome.cpp_generator import (
    AssignmentExpression,
    BinOpExpression,
    CallExpression,
    Expression,
    LambdaExpression,
    MockObj,
    MockObjClass,
    Statement,
    StaticCastExpression,
    TemplateArgsType,
    UnaryOpExpression,
    VariableDeclarationExpression,
    call_lambda,
)
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType, SafeExpType
from esphome.util import Registry

CONF_CHOOSE = "choose"
CONF_CHOICE_ID = "choice_id"


_BYTE_VECTOR = cg.std_vector.template(cg.uint8)


def progmem_bytes(name: str, data: bytes | list[int]) -> MockObj:
    """Shared PROGMEM table for constant bytes; equal payloads share one, empty is nullptr."""
    if not data:
        return cg.nullptr
    return cg.shared_progmem_array(
        name, cg.uint8, cg.ArrayInitializer(*(HexInt(x) for x in data))
    )


async def templatable_bytes(
    value: Any,
    args: TemplateArgsType,
    set_template: MockObj,
    set_static: MockObj,
    table_name: str,
    return_type: MockObj = _BYTE_VECTOR,
) -> None:
    """Set a TemplatableBytes: a lambda via set_template, constant bytes via set_static."""
    if cg.is_template(value):
        fn = await cg.templatable(value, args, return_type)
        cg.add(set_template(fn))
    else:
        cg.add(set_static(*_static_bytes(table_name, value)))


def _static_bytes(table_name: str, value: bytes | list[int]) -> tuple[MockObj, int]:
    """The shared PROGMEM table for a constant payload and its length."""
    if (size := len(value)) > 0xFFFF:
        raise EsphomeError(f"Byte payload is {size} bytes; the maximum is 65535")
    return progmem_bytes(table_name, value), size


def maybe_simple_id(*validators):
    """Allow a raw ID to be specified in place of a config block.
    If the value that's being validated is a dictionary, it's passed as-is to the specified validators. Otherwise, it's
    wrapped in a dict that looks like ``{"id": <value>}``, and that dict is then handed off to the specified validators.
    """
    return maybe_conf(CONF_ID, *validators)


def maybe_conf(conf, *validators):
    """Allow a raw value to be specified in place of a config block.
    If the value that's being validated is a dictionary, it's passed as-is to the specified validators. Otherwise, it's
    wrapped in a dict that looks like ``{<conf>: <value>}``, and that dict is then handed off to the specified
    validators.
    (This is a general case of ``maybe_simple_id`` that allows the wrapping key to be something other than ``id``.)
    """
    validator = cv.All(*validators)

    @schema_extractor("maybe")
    def validate(value):
        if value == SCHEMA_EXTRACT:
            return (validator, conf)

        if isinstance(value, dict):
            return validator(value)
        with cv.remove_prepend_path([conf]):
            return validator({conf: value})

    validate.inner_schema = validator
    return validate


_LOGGER = logging.getLogger(__name__)


def register_action(
    name: str,
    action_type: MockObjClass,
    schema: cv.Schema,
    *,
    synchronous: bool | None = None,
):
    """Register an action type.

    All callers must pass ``synchronous`` explicitly.

    ``synchronous=True`` — the action never defers ``play_next_()`` to a
    later point (callback, timer, or ``loop()``).  Trigger arguments are
    only used during the initial call, so string args can use non-owning
    StringRef for zero-copy access.

    ``synchronous=False`` — the action defers ``play_next_()`` via a
    callback, timer, or ``Component::loop()``.  Trigger arguments must
    outlive the initial call, so string args use owning std::string to
    prevent dangling references.
    """
    if synchronous is None:
        _LOGGER.warning(
            "register_action('%s', ...) is missing the synchronous= parameter. "
            "Defaulting to synchronous=False (safe but prevents StringRef "
            "optimization). Check the C++ class: use synchronous=False if "
            "play_next_() is deferred to a callback, timer, or loop(); "
            "use synchronous=True if play_next_() always runs before the "
            "initial play/play_complex call returns",
            name,
        )
        synchronous = False
    return ACTION_REGISTRY.register(name, action_type, schema, synchronous=synchronous)


def register_condition(name: str, condition_type: MockObjClass, schema: cv.Schema):
    return CONDITION_REGISTRY.register(name, condition_type, schema)


async def _build_with_parent(
    config: ConfigType,
    automation_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(automation_id, template_arg, parent)


async def _build_without_parent(
    config: ConfigType,
    automation_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    return cg.new_Pvariable(automation_id, template_arg)


async def _build_parented(
    config: ConfigType,
    automation_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    var = cg.new_Pvariable(automation_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


def register_simple_action(
    name: str,
    action_type: MockObjClass,
    schema: cv.Schema,
    *,
    synchronous: bool,
) -> None:
    """Register an action whose constructor takes the object named by ``config[CONF_ID]``.

    Use the ``register_action`` decorator instead when the builder must also set fields.
    """
    register_action(name, action_type, schema, synchronous=synchronous)(
        _build_with_parent
    )


def register_simple_condition(
    name: str, condition_type: MockObjClass, schema: cv.Schema
) -> None:
    """Condition counterpart of ``register_simple_action``."""
    register_condition(name, condition_type, schema)(_build_with_parent)


def register_bare_action(
    name: str,
    action_type: MockObjClass,
    schema: cv.Schema,
    *,
    synchronous: bool,
) -> None:
    """Register an action whose constructor takes no arguments."""
    register_action(name, action_type, schema, synchronous=synchronous)(
        _build_without_parent
    )


def register_bare_condition(
    name: str, condition_type: MockObjClass, schema: cv.Schema
) -> None:
    """Condition counterpart of ``register_bare_action``."""
    register_condition(name, condition_type, schema)(_build_without_parent)


def register_parented_action(
    name: str,
    action_type: MockObjClass,
    schema: cv.Schema,
    *,
    synchronous: bool,
) -> None:
    """Register an action deriving from ``Parented<T>``.

    The object is constructed without arguments and ``set_parent()`` receives the object
    named by ``config[CONF_ID]``.
    """
    register_action(name, action_type, schema, synchronous=synchronous)(_build_parented)


def register_parented_condition(
    name: str, condition_type: MockObjClass, schema: cv.Schema
) -> None:
    """Condition counterpart of ``register_parented_action``."""
    register_condition(name, condition_type, schema)(_build_parented)


Action = cg.esphome_ns.class_("Action")
Trigger = cg.esphome_ns.class_("Trigger")
ACTION_REGISTRY = Registry()
Condition = cg.esphome_ns.class_("Condition")
CONDITION_REGISTRY = Registry()
validate_action = cv.validate_registry_entry("action", ACTION_REGISTRY)
validate_action_list = cv.validate_registry("action", ACTION_REGISTRY)
validate_condition = cv.validate_registry_entry("condition", CONDITION_REGISTRY)
validate_condition_list = cv.validate_registry("condition", CONDITION_REGISTRY)

ApplyAction = cg.esphome_ns.class_("ApplyAction", Action)
ApplyRunAction = cg.esphome_ns.class_("ApplyRunAction", Action)
ApplyDelayAction = cg.esphome_ns.class_("ApplyDelayAction", Action)
ApplyDelayEntry = cg.esphome_ns.struct("ApplyDelayEntry")
ApplyWaitUntilAction = cg.esphome_ns.class_(
    "ApplyWaitUntilAction", Action, cg.Component
)
ApplyWaitUntilEntry = cg.esphome_ns.struct("ApplyWaitUntilEntry")
ApplyCondition = cg.esphome_ns.class_("ApplyCondition", Condition)
# A component whose logic calls fire(); FireCallback<fn, Base> implements it, so pass the base in template_args
FiringComponent = cg.esphome_ns.class_("FiringComponent", cg.Component)
FireCallback = cg.esphome_ns.class_("FireCallback", FiringComponent)


@dataclass(frozen=True)
class _InlineAction:
    """An action whose builder only produced statements, not yet emitted as an object."""

    id_: ID
    statements: list[str]
    # None for control flow, which always needs the stop checks of a merged run
    emit: Callable[[], MockObj] | None
    # False for a condition that runs no user code, so it cannot stop the automation
    can_stop: bool = True


@dataclass(frozen=True)
class _InlineCondition:
    """A condition whose builder only produced an expression, not yet emitted as an object."""

    expression: str
    emit: Callable[[], MockObj]
    can_stop: bool = True


@dataclass
class _InlineAsync:
    """An async action not yet emitted, so its fold can take the inline runs next to it."""

    id_: ID
    # Declares the plain action, when it took no run
    emit: Callable[[], MockObj]
    # Declares the fold as the given id, given its Before and After functions (or nullptr)
    emit_folded: Callable[[ID, list[SafeExpType]], MockObj]
    # The free run before it and every run after it, added by the plan
    before: list[_InlineAction] = field(default_factory=list)
    after: list[_InlineAction] = field(default_factory=list)


_PlanItem = MockObj | list[_InlineAction] | _InlineAsync


@dataclass
class _InlineCollector:
    """Takes the statements of the action being built, instead of it emitting an object."""

    action_id: ID
    # For errors, from _builder_name
    name: str
    action: _InlineAction | _InlineAsync | None = None


_INLINE_COLLECTOR: ContextVar[_InlineCollector | None] = ContextVar(
    "esphome_automation_inline_collector", default=None
)


class _CollectedAction(MockObj):
    """What a collected builder returns: it names no C++ object, so any use of it is an error."""

    __slots__ = ()

    def _misuse(self) -> EsphomeError:
        collector = _INLINE_COLLECTOR.get()
        name = "an action" if collector is None else collector.name
        return EsphomeError(
            f"The builder of {name} used the result of its apply builder. It must return "
            "that result unchanged, because a merged action has no C++ object"
        )

    def __getattr__(self, attr: str) -> MockObj:
        # Python looks up dunder methods itself and expects AttributeError
        if attr.startswith("__"):
            raise AttributeError(attr)
        raise self._misuse()

    def __call__(self, *args: SafeExpType) -> MockObj:
        raise self._misuse()

    def __str__(self) -> str:
        raise self._misuse()


_COLLECTED_ACTION = _CollectedAction("esphome__collected_action", "->")
_RUNNING_PARAM = "esphome__running"
# One statement of its own, so a function that nothing can stop can leave them all out
_STOP_CHECK = f"if (!{_RUNNING_PARAM})\n  return;"


def _is_collecting(id_: ID) -> bool:
    collector = _INLINE_COLLECTOR.get()
    return collector is not None and collector.action_id is id_


def _collect_action(action: _InlineAction | _InlineAsync) -> bool:
    """Record ``action`` as inline if it is the action or condition being collected.

    Matching the id leaves the conditions and child actions a builder creates to emit normally.
    """
    if not _is_collecting(action.id_):
        return False
    collector = _INLINE_COLLECTOR.get()
    # Replacing it would silently lose the statements already collected
    if collector.action is not None:
        raise EsphomeError(f"The builder of {collector.name} built its action twice")
    collector.action = action
    return True


def collect_async_action(
    action_id: ID,
    emit: Callable[[], MockObj],
    emit_folded: Callable[[ID, list[SafeExpType]], MockObj],
) -> MockObj:
    """Leave a waiting action in its plan, which calls ``emit_folded`` if it took a run, else ``emit``.

    An action that is not collected (it has a user-set id) is emitted at once.
    """
    if _collect_action(_InlineAsync(action_id, emit, emit_folded)):
        return _COLLECTED_ACTION
    return emit()


def async_fold_entry(
    entry_type: MockObjClass,
    fns: list[SafeExpType],
    *rest: SafeExpType,
    constexpr: bool = True,
) -> MockObj:
    """A fold's PROGMEM entry: Before, After, then ``rest``. Pass ``constexpr=False`` if it holds an object's address."""
    fns_init = cg.ArrayInitializer(*fns)
    entry = cg.ArrayInitializer(fns_init, *rest) if rest else fns_init
    return cg.shared_progmem_array(
        "esphome__async_fold",
        entry_type,
        cg.ArrayInitializer(entry),
        constexpr=constexpr,
    )


def _collect_control_flow(action_id: ID, statements: list[str]) -> MockObj:
    _collect_action(_InlineAction(action_id, statements, None))
    return _COLLECTED_ACTION


def _control_flow_builders(action_id: ID) -> tuple[Callable, Callable]:
    """How a control flow builder builds its condition and branches.

    Only while it is being collected can the result become statements, so only then are
    they left unemitted.
    """
    if _is_collecting(action_id):
        return _build_condition_or_inline, _build_action_plan
    return build_condition, build_action_list


def _plans_inline(*plans: list[_PlanItem] | None) -> bool:
    return all(
        not plan or (len(plan) == 1 and isinstance(plan[0], list)) for plan in plans
    )


def _run_statements(run: list[_InlineAction]) -> list[str]:
    statements: list[str] = []
    for index, action in enumerate(run):
        # Any action can stop this automation, and then the rest must not run
        if index > 0:
            statements.append(_STOP_CHECK)
        statements.extend(["{", *action.statements, "}"])
    return statements


def _statements_without_stop_checks(run: list[_InlineAction]) -> list[str]:
    """``_run_statements`` without its stop checks, nested ones included, for a run nothing can stop
    (no Trigger or manual id reaches it)."""
    return [line for line in _run_statements(run) if line != _STOP_CHECK]


def _plan_statements(plan: list[_PlanItem] | None) -> list[str]:
    return _run_statements(plan[0]) if plan else []


def _condition_statements(
    condition: MockObj | _InlineCondition, args: TemplateArgsType
) -> list[str]:
    """Evaluate ``condition`` into ``esphome__condition``, then stop if it stopped the automation."""
    statements = [
        f"const bool esphome__condition = {_condition_expression(condition, args)};"
    ]
    if _condition_can_stop(condition):
        statements.append(_STOP_CHECK)
    return statements


def _condition_can_stop(condition: MockObj | _InlineCondition) -> bool:
    # An object may be a lambda or anything else that runs user code
    return not isinstance(condition, _InlineCondition) or condition.can_stop


def _if_statements(
    condition: MockObj | _InlineCondition,
    args: TemplateArgsType,
    then: list[str],
    otherwise: list[str] | None,
) -> list[str]:
    statements = [
        "{",
        *_condition_statements(condition, args),
        "if (esphome__condition) {",
        *then,
    ]
    if otherwise is not None:
        statements.extend(["} else {", *otherwise])
    return [*statements, "}", "}"]


def _condition_expression(
    condition: MockObj | _InlineCondition, args: TemplateArgsType
) -> str:
    if isinstance(condition, _InlineCondition):
        return f"({condition.expression})"
    return f"{parent_ref(condition)}->check({_arg_names(args)})"


def _condition_object(condition: MockObj | _InlineCondition) -> MockObj:
    return condition.emit() if isinstance(condition, _InlineCondition) else condition


def flash_string(config: ConfigType, value: str) -> str:
    """Default renderer for ``std::string`` constants; copies the literal out of flash on ESP8266."""
    return str(cg.progmem_string(value))


def flash_compare(config: ConfigType, value: str) -> str:
    """Default renderer for ``std::string`` constants in conditions; compares in flash on ESP8266."""
    if CORE.is_esp8266:
        return f"::esphome::ProgmemStringRef{{PSTR({cg.safe_exp(value)}), {len(value.encode('utf-8'))}}}"
    return str(cg.safe_exp(value))


def _default_std_string(
    members: list[tuple[str, Any, Any]], renderer: Callable[[ConfigType, str], str]
) -> list[tuple[str, Any, Any]]:
    """Give ``cg.std_string`` members without a renderer the given default."""
    return [
        (key, t, fn or (renderer if t is cg.std_string else None))
        for key, t, fn in members
    ]


def literal_with_length(config: ConfigType, value: str) -> str:
    """Renderer for a ``(const char *, size_t)`` target: a plain literal plus its byte length.

    The target compares or copies the bytes in place, so it needs the RAM literal rather than
    the PROGMEM rendering on ESP8266, and the length saves a strlen.
    """
    return f"{cg.safe_exp(value)}, {len(value.encode('utf-8'))}"


def string_ref_literal(config: ConfigType, value: str) -> str:
    """Renderer for a ``StringRef`` comparison: a flash literal on ESP8266, else ``StringRef(literal, length)``."""
    if CORE.is_esp8266:
        return str(cg.FlashStringLiteral(value))
    return f"StringRef({literal_with_length(config, value)})"


def _names_parent(text: str) -> bool:
    return any(f == "parent" for _, f, _, _ in string.Formatter().parse(text))


def _lambda_type(type_: Any, parent: str | None) -> Any:
    """Raw C++ type text becomes an expression with ``{parent}`` filled in."""
    if isinstance(type_, str):
        return cg.RawExpression(type_.format(parent=parent))
    return type_


@dataclass(frozen=True)
class ApplyCall:
    """One statement from config keys, e.g. ``"set_range({}, {})"`` with ``((CONF_LOW, cg.float_), ...)``.

    Each arg is ``(conf_key, type_)`` or ``(conf_key, type_, const_fn)``. A ``conf_key`` may be a
    path into nested sections. ``target`` and a plain ``str`` ``type_`` (raw C++ type text) may
    name the parent object as ``{parent}``. ``const_fn(config, value)`` renders a constant's argument text; a lambda or an
    id bypasses it. The statement is skipped when none of its keys is set, always emitted when it
    has no keys, and a partial set is a config error.
    """

    target: str
    args: tuple[tuple[Any, ...], ...] = ()

    def __post_init__(self) -> None:
        fields = [
            f for _, f, _, _ in string.Formatter().parse(self.target) if f is not None
        ]
        if any(f not in ("", "parent") for f in fields):
            raise ValueError(
                f"apply target {self.target!r}: only {{}} and {{parent}} placeholders"
            )
        if (count := fields.count("")) != len(self.args):
            raise ValueError(
                f"apply target {self.target!r} has {count} "
                f"placeholder(s) for {len(self.args)} config key(s)"
            )
        if any(len(arg) not in (2, 3) for arg in self.args):
            raise ValueError(
                f"apply target {self.target!r}: each arg is (conf_key, type_[, const_fn])"
            )

    @property
    def names_parent(self) -> bool:
        return _names_parent(self.target) or any(
            isinstance(arg[1], str) and _names_parent(arg[1]) for arg in self.args
        )

    @property
    def members(self) -> list[tuple[Any, Any, Any]]:
        """Each arg as ``(conf_key, type_, const_fn or None)``."""
        return [
            (arg[0], arg[1], arg[2] if len(arg) == 3 else None) for arg in self.args
        ]


@dataclass(frozen=True)
class ApplyField:
    """One config key forwarded as ``target(value)``, or as statement ``target`` when it has ``{}``.

    Double a literal brace in a template. ``conf_key`` may be a path into nested sections.
    ``type_`` may be a C++ type string using ``{parent}`` when the type is only known per
    instance. ``const_fn(config, value)`` renders a constant's argument text when ``cg.safe_exp``
    is not the right spelling, or the value depends on another entity's config, such as the unit
    a climate reports in; a lambda or an id bypasses it, so the target must also take a plain
    ``type_``. An absent key emits nothing.
    """

    conf_key: str | tuple[str, ...]
    target: str
    type_: SafeExpType
    const_fn: Callable[[ConfigType, Any], str] | None = None

    def call(self) -> ApplyCall:
        target = self.target if "{}" in self.target else f"{self.target}({{}})"
        return ApplyCall(target, ((self.conf_key, self.type_, self.const_fn),))


def _in_range_low(config: ConfigType, value: float) -> str:
    return "-INFINITY" if math.isnan(value) else str(cg.safe_exp(value))


def _in_range_high(config: ConfigType, value: float) -> str:
    # With no lower bound, an unset upper bound stays NaN so the check is false, as before.
    if math.isnan(value):
        return "NAN" if math.isnan(config[CONF_ABOVE]) else "INFINITY"
    return str(cg.safe_exp(value))


# ``above <= state <= below`` on the parent's float ``state``; register with ``IN_RANGE_DEFAULTS``.
IN_RANGE_CHECK = ApplyCall(
    "state >= {} && {parent}->state <= {}",
    ((CONF_ABOVE, cg.float_, _in_range_low), (CONF_BELOW, cg.float_, _in_range_high)),
)
IN_RANGE_DEFAULTS = {CONF_ABOVE: math.nan, CONF_BELOW: math.nan}

ValueRange = cg.esphome_ns.struct("ValueRange")
# The bounds of an on_value_range trigger, rendered by ``build_value_range_automation``.
_VALUE_RANGE_BOUNDS = ApplyCall(
    "ValueRange{{{}, {}}}", ((CONF_ABOVE, cg.float_), (CONF_BELOW, cg.float_))
)


@dataclass(frozen=True)
class ApplyBytes:
    """A byte payload key forwarded as ``target``, whose ``{}`` stands for ``data, len``.

    A constant payload is a shared PROGMEM table passed as is; on ESP8266 it is first copied
    out, to the stack up to ``stack`` bytes and to the heap beyond, unless ``progmem_target``
    names a call that reads flash itself. A lambda's ``std::vector<uint8_t>`` is passed as
    its data and size. The template may name the parent as ``{parent}``. An absent key
    emits nothing.
    """

    conf_key: str | tuple[str, ...]
    target: str
    stack: int = 64
    progmem_target: str | None = None

    def __post_init__(self) -> None:
        for target in (self.target, self.progmem_target):
            if target is None:
                continue
            fields = [
                f for _, f, _, _ in string.Formatter().parse(target) if f is not None
            ]
            if fields.count("") != 1 or any(f not in ("", "parent") for f in fields):
                raise ValueError(f"apply bytes target {target!r} needs one {{}}")


def _config_lookup(config: ConfigType, key: str | tuple[str, ...]) -> Any:
    if isinstance(key, str):
        return config.get(key)
    for part in key:
        if (config := config.get(part)) is None:
            return None
    return config


def _dict_schema(schema: Any) -> Any:
    """The dict-backed cv.Schema inside cv.All and maybe_* wrappers, or None; cv.Any is not inspected."""
    if isinstance(schema, dict):
        return cv.Schema(schema)
    if isinstance(getattr(schema, "schema", None), dict):
        return schema
    if isinstance(schema, vol.All):
        inner = schema.validators
    else:
        inner = (
            getattr(schema, "inner_schema", None),
        )  # maybe_conf / maybe_simple_value
    for candidate in inner:
        if candidate is not None and (found := _dict_schema(candidate)) is not None:
            return found
    return None


def _check_key_in_schema(
    name: str, schema: Any, conf_key: str | tuple[str, ...]
) -> None:
    """Reject a key path the schema does not have; a typo would otherwise be a silent no-op.

    Only dict-backed schemas, also inside cv.All and maybe_* wrappers, can be checked.
    """
    for part in (conf_key,) if isinstance(conf_key, str) else conf_key:
        if (schema := _dict_schema(schema)) is None:
            return
        markers = {
            getattr(marker, "schema", marker): marker for marker in schema.schema
        }
        if part not in markers:
            raise ValueError(f"{name}: config key {part!r} is not in the schema")
        schema = schema.schema[markers[part]]


def _check_call_keys(
    name: str, schema: Any, members: list[tuple[Any, Any, Any]]
) -> None:
    for conf_key, _, _ in members:
        _check_key_in_schema(name, schema, conf_key)


def parent_ref(var: MockObj) -> MockObj:
    """``var`` named from global scope, so a trigger argument cannot shadow it.

    Also how a generated callback names its Automation.
    """
    return MockObj(f"::{var}", "->")


async def apply_parent(config: ConfigType, id_key: str = CONF_ID) -> str:
    """The object ``config[id_key]`` names, as ``parent_ref`` spells it."""
    return str(parent_ref(await cg.get_variable(config[id_key])))


def _is_reference(type_: SafeExpType) -> bool:
    return str(cg.safe_exp(type_)).rstrip().endswith("&")


def _apply_param_type(type_: SafeExpType) -> SafeExpType:
    # A reference keeps its spelling; a value is taken by const reference, so it is never copied.
    if _is_reference(type_):
        return type_
    return cg.RawExpression(f"const std::remove_cvref_t<{cg.safe_exp(type_)}> &")


def _apply_params(args: TemplateArgsType) -> TemplateArgsType:
    """The generated function's parameters."""
    return [(_apply_param_type(t), arg) for t, arg in args]


def _apply_function(
    id_: ID,
    return_type: SafeExpType,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
    statements: list[str],
    can_stop: bool = True,
) -> MockObj:
    """Emit the generated function and declare ``id_`` as the ``ApplyAction`` or
    ``ApplyCondition`` templated on it, so ``play()`` calls it directly."""
    action = _inline_action(id_, return_type, template_arg, args, statements, can_stop)
    return _COLLECTED_ACTION if _collect_action(action) else action.emit()


def _inline_action(
    id_: ID,
    return_type: SafeExpType,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
    statements: list[str],
    can_stop: bool = True,
) -> _InlineAction:
    def emit() -> MockObj:
        fn = apply_static_function(id_, return_type, _apply_params(args), statements)
        return cg.new_Pvariable(id_, cg.TemplateArguments(fn, *template_arg))

    return _InlineAction(id_, statements, emit, can_stop)


def apply_statements_action(
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
    statements: list[str],
) -> MockObj:
    """Build an action from C++ statements, for a builder registered with ``ApplyAction``.

    Use it when the statements do not fit ``register_apply_action``. Generated names should
    start with ``esphome__`` so a trigger argument cannot shadow them.
    """
    return _apply_function(action_id, cg.void, template_arg, args, statements)


def apply_static_function(
    id_: ID,
    return_type: SafeExpType,
    params: TemplateArgsType,
    statements: list[str],
    share: bool = False,
    suffix: str = "fn",
) -> MockObj:
    """Emit the static function for ``id_``; ``suffix`` names a second one, ``share`` reuses an identical one."""
    return cg.shared_static_function(
        _apply_function_name(id_, suffix), return_type, params, statements, share=share
    )


def _apply_function_name(id_: ID, suffix: str = "fn") -> str:
    return f"esphome__{id_.id}__{suffix}"


# Comments, raw strings, strings and char literals; a ' after a digit is a digit separator.
_CPP_NOISE = re.compile(
    r"//[^\n]*|/\*.*?\*/"
    r'|\b(?:u8|u|U|L)?R"([^()\\\s]{0,16})\(.*?\)\1"'
    r'|"(?:\\.|[^"\\\n])*"'
    r"|(?<!\w)'(?:\\.[^'\\\n]{0,8}|[^'\\\n])'",
    re.DOTALL,
)


def _cpp_code_only(text: str) -> str:
    return _CPP_NOISE.sub(" ", text)


def _names_arg(code: str, name: str) -> bool:
    """Whether ``code`` (with noise removed) names ``name`` other than as a member."""
    return re.search(rf"(?<!\.)(?<!->)(?<!::)\b{re.escape(name)}\b", code) is not None


def _has_top_level_comma(code: str) -> bool:
    depth = 0
    for ch in code:
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif ch == "," and depth == 0:
            return True
    return False


async def call_user_lambda(
    value: Lambda, args: TemplateArgsType, return_type: SafeExpType
) -> Expression:
    """Call a config lambda in an apply function's statements; a value arg its body names is a copy it may modify.

    The other args are the function's const references (``register_apply_action``, ``apply_statements_action``),
    so a body that names none of them is reduced to its expression, as ``call_lambda`` does. When unsure the
    name check counts a use: a needless copy is only a cost, a missed one fails to compile.
    The result is safe as an argument or initializer; parenthesize it before using it as an operand.
    """
    code = _cpp_code_only(value.value)
    by_value = {
        name for t, name in args if not _is_reference(t) and _names_arg(code, name)
    }
    params = [
        (t if name in by_value else _apply_param_type(t), name) for t, name in args
    ]
    inner = await cg.process_lambda(value, params, return_type=return_type)
    if by_value:
        return immediate_lambda_call(inner)
    expr = call_lambda(inner)
    # An uncast `a, b` would split into two arguments or end an initializer early
    if isinstance(expr, cg.RawExpression) and _has_top_level_comma(
        _cpp_code_only(str(expr))
    ):
        return cg.RawExpression(f"({expr})")
    return expr


async def bind_lambda(
    value: Lambda, args: TemplateArgsType, return_type: SafeExpType, name: str
) -> str:
    """``const <return_type> <name> = <value>(args...);``, a statement of its own so the
    order of evaluation is fixed; args are passed as ``call_user_lambda`` does."""
    call = await call_user_lambda(value, args, return_type)
    return f"const {return_type} {name} = {call};"


async def _render_call(
    name: str,
    target: str,
    members: list[tuple[Any, Any, Any]],
    values: list[Any],
    config: ConfigType,
    parent: str | None,
    args: TemplateArgsType,
    compare: bool = False,
) -> str:
    """Render ``target`` with its config values filled in; every key must be present.

    ``compare``: a reduced lambda expression is parenthesized so it binds as a whole
    beside an operator.
    """
    if any(value is None for value in values):
        keys = [key for key, _, _ in members]
        raise EsphomeError(f"{name}: {target!r} needs all of {keys}")
    exprs: list[str] = []
    for (_, type_, const_fn), value in zip(members, values, strict=True):
        if isinstance(value, Lambda):
            expr = await call_user_lambda(value, args, _lambda_type(type_, parent))
            bare = compare and isinstance(expr, cg.RawExpression)
            exprs.append(f"({expr})" if bare else str(expr))
        elif isinstance(value, ID):
            # Qualified like the parent, so a trigger arg named like the id cannot shadow it.
            exprs.append(f"::{await cg.get_variable(value)}")
        elif const_fn is not None:
            exprs.append(const_fn(config, value))
        else:
            exprs.append(str(cg.safe_exp(value)))
    return target.format(*exprs, parent=parent)


def _apply_values(config: ConfigType, members: list[tuple[Any, Any, Any]]) -> list[Any]:
    return [_config_lookup(config, key) for key, _, _ in members]


def register_apply_action(
    name: str,
    schema: cv.Schema,
    *fields: ApplyField | ApplyCall | ApplyBytes,
    call: str | None = None,
    id_key: str = CONF_ID,
) -> None:
    """Register an action that only forwards config values to its parent, with no C++ class.

    See ``apply_action_builder``.
    """
    register_action(name, ApplyAction, schema, synchronous=True)(
        apply_action_builder(name, schema, *fields, call=call, id_key=id_key)
    )


def apply_action_builder(
    name: str,
    schema: cv.Schema,
    *fields: ApplyField | ApplyCall | ApplyBytes,
    call: str | None = None,
    id_key: str = CONF_ID,
) -> Callable[..., Awaitable[MockObj]]:
    """The builder ``register_apply_action`` registers, for a caller that wraps it.

    Generates one static function with the parent (read from ``id_key``) and constants baked
    in, lambdas called inline with the trigger args, and an ``ApplyAction`` templated on it.
    A constant that is an id (``cv.use_id`` under ``cv.templatable``) is the object it names.
    With ``call`` every statement targets the call object ``auto apply_call = parent->call()``,
    and ``apply_call.perform()`` is appended.

    A wrapper may do other work first, but must return the builder's result unchanged and not
    use it: when the action merges with its neighbors, the result names no C++ object.
    """
    # An action stores the value, so a std::string constant stays in flash on ESP8266.
    _check_key_in_schema(name, schema, id_key)
    statements_spec: list[ApplyBytes | tuple[str, list[tuple[Any, Any, Any]]]] = []
    for f in fields:
        if isinstance(f, ApplyBytes):
            _check_key_in_schema(name, schema, f.conf_key)
            statements_spec.append(f)
            continue
        c = f if isinstance(f, ApplyCall) else f.call()
        members = _default_std_string(c.members, flash_string)
        _check_call_keys(name, schema, members)
        statements_spec.append((c.target, members))
    # Named like the generated function, so it cannot clash with an SDK symbol
    table_name = f"esphome__{name.replace('.', '_')}__bytes"

    async def builder(
        config: ConfigType,
        action_id: ID,
        template_arg: cg.TemplateArguments,
        args: TemplateArgsType,
    ) -> MockObj:
        parent = await apply_parent(config, id_key)
        receiver = "apply_call." if call else f"{parent}->"
        statements: list[str] = []
        for spec in statements_spec:
            if isinstance(spec, ApplyBytes):
                statements.extend(
                    await _render_bytes(
                        spec, config, receiver, parent, args, table_name
                    )
                )
                continue
            target, members = spec
            values = _apply_values(config, members)
            if not _apply_call_active(members, values):
                continue
            rendered = await _render_call(
                name, target, members, values, config, parent, args
            )
            statements.append(f"{receiver}{rendered};")
        if call:
            statements = [
                f"auto apply_call = {parent}->{call}();",
                *statements,
                "apply_call.perform();",
            ]
        return _apply_function(action_id, cg.void, template_arg, args, statements)

    return builder


async def _render_bytes(
    spec: ApplyBytes,
    config: ConfigType,
    receiver: str,
    parent: str,
    args: TemplateArgsType,
    table_name: str,
) -> list[str]:
    """The statements for one ``ApplyBytes``: what ``TemplatableBytes::visit`` does, inlined."""
    value = _config_lookup(config, spec.conf_key)
    if value is None:
        return []

    # The temporary carries the generated-name prefix so a trigger argument cannot shadow it
    def send(target: str, data: str) -> str:
        return f"{receiver}{target.format(data, parent=parent)};"

    if isinstance(value, Lambda):
        bind = await bind_lambda(value, args, _BYTE_VECTOR, "esphome__bytes")
        return [
            "{",
            f"  {bind}",
            f"  {send(spec.target, 'esphome__bytes.data(), esphome__bytes.size()')}",
            "}",
        ]
    table, size = _static_bytes(table_name, value)
    # Qualified so a trigger argument cannot shadow a reused table; an empty payload is nullptr
    table_args = f"::{table}, {size}" if size else f"{table}, {size}"
    if CORE.is_esp8266 and spec.progmem_target is not None:
        return [send(spec.progmem_target, table_args)]
    if not CORE.is_esp8266:
        return [send(spec.target, table_args)]
    # A PROGMEM table must be read with aligned loads on ESP8266, so copy it out first;
    # the length is known here, so the copy is an exact array, on the heap past ``stack``.
    # An empty payload still gets a one byte array: the raw lwIP socket rejects a null buffer.
    if size <= spec.stack:
        buffer, data = f"uint8_t esphome__bytes[{max(size, 1)}];", "esphome__bytes"
    else:
        buffer, data = (
            f"auto esphome__bytes = std::make_unique<uint8_t[]>({size});",
            "esphome__bytes.get()",
        )
    statements = ["{", f"  {buffer}"]
    if size:
        statements.append(f"  esphome::progmem_memcpy({data}, {table_args});")
    return [*statements, f"  {send(spec.target, f'{data}, {size}')}", "}"]


def _apply_call_active(members: list[tuple[Any, Any, Any]], values: list[Any]) -> bool:
    """An ``ApplyCall`` is emitted unless it has keys and none of them is set."""
    return not members or any(value is not None for value in values)


async def build_value_range_automation(
    config: ConfigType, base: MockObjClass, parent: MockObj
) -> MockObj:
    """Build ``FireCallback<fn, base>`` for ``parent`` with a generated ``ValueRange (*)(float x)``: the bounds at ``x``.

    The component exists before its bounds are rendered, so a bound may use the component's own id.
    A bound that names ``x`` gets its own copy, so it cannot change the value the other bound sees;
    the const ``x`` is a backstop if bounds are ever inlined again.
    """
    bounds_name = _apply_function_name(config[CONF_TRIGGER_ID])
    var = await build_component_automation(
        config,
        FireCallback,
        template_args=[base],
        args=[(cg.float_, "x")],
        ctor_args=[parent, cg.RawExpression(bounds_name)],
    )
    config = {**IN_RANGE_DEFAULTS, **config}
    members = _VALUE_RANGE_BOUNDS.members
    bounds = await _render_call(
        "on_value_range",
        _VALUE_RANGE_BOUNDS.target,
        members,
        _apply_values(config, members),
        config,
        None,
        [(cg.float_, "x")],
    )
    # The component above already names this function, so it must keep this exact name
    cg.static_function(
        bounds_name,
        ValueRange,
        [(cg.RawExpression("const float"), "x")],
        [f"return {bounds};"],
    )
    return var


def register_apply_condition(
    name: str,
    schema: cv.Schema,
    check: str | ApplyCall,
    id_key: str = CONF_ID,
    defaults: ConfigType | None = None,
) -> None:
    """Register a condition that is one expression on its parent, with no C++ class.

    ``check`` is applied to the parent: ``"is_playing()"`` becomes ``parent->is_playing()``; an
    ``ApplyCall`` such as ``ApplyCall("state == {}", ((CONF_STATE, cg.bool_),))`` compares
    against config values, all of which must be present. Write ``== false`` to negate.
    A ``cg.std_string`` constant stays in flash on ESP8266 and supports only ``==`` or ``!=``
    against a ``std::string`` or ``StringRef`` member; other string types are plain literals.
    ``defaults`` fills absent keys at code generation only, so the validated config is unchanged.
    The check itself must not run user code; only a lambda value can.
    Generates one static predicate and an ``ApplyCondition`` templated on it.
    """
    call = check if isinstance(check, ApplyCall) else ApplyCall(check)
    members = _default_std_string(call.members, flash_compare)
    _check_key_in_schema(name, schema, id_key)
    _check_call_keys(name, schema, members)

    async def builder(
        config: ConfigType,
        condition_id: ID,
        template_arg: cg.TemplateArguments,
        args: TemplateArgsType,
    ) -> MockObj:
        if defaults:
            config = {**defaults, **config}
        parent = await apply_parent(config, id_key)
        values = _apply_values(config, members)
        check = await _render_call(
            name, call.target, members, values, config, parent, args, compare=True
        )
        return _apply_function(
            condition_id,
            cg.bool_,
            template_arg,
            args,
            [f"return {parent}->{check};"],
            # A lambda value is user code, which can stop the automation
            can_stop=any(isinstance(value, Lambda) for value in values),
        )

    register_condition(name, ApplyCondition, schema)(builder)


# The key of a filter whose schema is a single value rather than a mapping
WHOLE_CONFIG: tuple[str, ...] = ()


def _apply_calls(name: str, statements: tuple[str | ApplyCall, ...]) -> list[ApplyCall]:
    if not statements:
        # A non-void function with no statement would never return
        raise ValueError(f"{name}: a filter needs at least one statement")
    return [s if isinstance(s, ApplyCall) else ApplyCall(s) for s in statements]


async def _apply_value_function(
    filter_id: ID, index: int, value: Lambda, type_: SafeExpType
) -> cg.RawExpression:
    """A value lambda as its own function, called from the filter's function; inlined there,
    its ids would be shadowed by the filter's parameters, such as an id ``x``."""
    lambda_ = await cg.process_lambda(value, [], return_type=type_)
    fn = apply_static_function(
        filter_id, type_, [], lambda_.body_lines, suffix=f"value{index}"
    )
    return cg.RawExpression(f"{fn}()")


@dataclass(frozen=True)
class ApplyFilterDomain:
    """How one entity domain declares filters that are one generated function.

    ``filter_class`` is the domain's ``ApplyFilter``, templated on the function, whose
    ``params`` and ``return_type`` follow what that class passes and expects.
    """

    registry: Registry
    filter_class: MockObjClass
    return_type: SafeExpType
    params: tuple[tuple[Any, str], ...]

    def new(self, filter_id: ID, statements: list[str], share: bool = False) -> MockObj:
        """Declare ``filter_id`` as the domain's ``ApplyFilter`` on a function of ``statements`` taking ``params``."""
        id_ = filter_id.copy()
        id_.type = self.filter_class
        fn = apply_static_function(
            id_, self.return_type, list(self.params), statements, share=share
        )
        return cg.new_Pvariable(id_, cg.TemplateArguments(fn))

    async def build(
        self,
        name: str,
        config: Any,
        filter_id: ID,
        *statements: str | ApplyCall,
        schema: Any,
    ) -> MockObj:
        """Declare filter ``name`` as the function of ``statements`` over ``config``.

        Value lambdas become their own functions; a statement whose keys are all absent is skipped,
        except the last; ``schema`` checks the statement keys, so a typo is not a skipped statement.
        """
        calls = _apply_calls(name, statements)
        for c in calls:
            _check_call_keys(name, schema, c.members)
        body: list[str] = []
        lambdas = 0
        for index, c in enumerate(calls):
            values = _apply_values(config, c.members)
            if not _apply_call_active(c.members, values):
                if index == len(calls) - 1:
                    raise ValueError(
                        f"{name}: the last statement is skipped, so the function may not return"
                    )
                continue
            members = list(c.members)
            for i, ((key, type_, _), value) in enumerate(
                zip(members, values, strict=True)
            ):
                if isinstance(value, Lambda):
                    type_ = _lambda_type(type_, None)
                    # The call is already the argument text, so no const_fn applies
                    members[i] = (key, type_, None)
                    values[i] = await _apply_value_function(
                        filter_id, lambdas, value, type_
                    )
                    lambdas += 1
            body.append(
                await _render_call(
                    name, c.target, members, values, config, None, [], compare=True
                )
            )
        return self.new(filter_id, body, share=not lambdas)

    def register(self, name: str, schema: Any, *statements: str | ApplyCall) -> None:
        """Register filter ``name`` as the function of ``statements``; see ``build``."""
        calls = _apply_calls(name, statements)

        async def builder(config: Any, filter_id: ID) -> MockObj:
            return await self.build(name, config, filter_id, *calls, schema=schema)

        self.registry.register(name, self.filter_class, schema)(builder)


def validate_potentially_and_condition(value):
    if isinstance(value, list):
        with cv.remove_prepend_path(["and"]):
            return validate_condition({"and": value})
    return validate_condition(value)


def validate_potentially_or_condition(value):
    if isinstance(value, list):
        with cv.remove_prepend_path(["or"]):
            return validate_condition({"or": value})
    return validate_condition(value)


DelayAction = cg.esphome_ns.class_("DelayAction", Action)
LambdaAction = cg.esphome_ns.class_("LambdaAction", Action)
StatelessLambdaAction = cg.esphome_ns.class_("StatelessLambdaAction", Action)
IfAction = cg.esphome_ns.class_("IfAction", Action)
WhileAction = cg.esphome_ns.class_("WhileAction", Action)
RepeatAction = cg.esphome_ns.class_("RepeatAction", Action)
WaitUntilAction = cg.esphome_ns.class_("WaitUntilAction", Action, cg.Component)
Automation = cg.esphome_ns.class_("Automation")
TriggerForwarder = cg.esphome_ns.class_("TriggerForwarder")
TriggerOnTrueForwarder = cg.esphome_ns.class_("TriggerOnTrueForwarder")
TriggerOnFalseForwarder = cg.esphome_ns.class_("TriggerOnFalseForwarder")
TriggerTarget = cg.esphome_ns.class_("TriggerTarget")
_trigger_target_call = cg.esphome_ns.trigger_target_call
_trigger_target_stoppable = cg.esphome_ns.trigger_target_stoppable
_trigger_target_automation = cg.esphome_ns.trigger_target_automation

LambdaCondition = cg.esphome_ns.class_("LambdaCondition", Condition)
StatelessLambdaCondition = cg.esphome_ns.class_("StatelessLambdaCondition", Condition)
ForCondition = cg.esphome_ns.class_("ForCondition", Condition, cg.Component)


def new_lambda_pvariable(
    id_obj: ID,
    lambda_expr: LambdaExpression,
    stateless_class: MockObjClass,
    template_arg: cg.TemplateArguments | None = None,
) -> MockObj:
    """Create Pvariable for lambda, using stateless class if applicable.

    Combines ID selection and Pvariable creation in one call. For stateless
    lambdas (empty capture), uses function pointer instead of std::function.

    Args:
        id_obj: The ID object (action_id, condition_id, or filter_id)
        lambda_expr: The lambda expression object
        stateless_class: The stateless class to use for stateless lambdas
        template_arg: Optional template arguments (for actions/conditions)

    Returns:
        The created Pvariable
    """
    # Not ``in``: comparing two MockObj values gives a truthy MockObj
    if (
        lambda_expr.capture == ""
        and (
            stateless_class is StatelessLambdaAction
            or stateless_class is StatelessLambdaCondition
        )
        and _collect_action(
            _InlineAction(
                id_obj,
                [f"{immediate_lambda_call(lambda_expr)};"],
                lambda: new_lambda_pvariable(
                    id_obj, lambda_expr, stateless_class, template_arg
                ),
            )
        )
    ):
        return _COLLECTED_ACTION

    # For stateless lambdas, use function pointer instead of std::function
    if lambda_expr.capture == "":
        id_obj = id_obj.copy()
        id_obj.type = stateless_class

    if template_arg is not None:
        return cg.new_Pvariable(id_obj, template_arg, lambda_expr)
    return cg.new_Pvariable(id_obj, lambda_expr)


def immediate_lambda_call(lambda_expr: LambdaExpression) -> CallExpression:
    """Call a lambda on the spot with its own parameter names; a ``return`` ends only the lambda."""
    names = [MockObj(param.id) for param in lambda_expr.parameters.parameters]
    return CallExpression(lambda_expr, *names)


# Actions with their own then: block, which a mis-indented then: may belong to
_NESTED_THEN_ACTIONS = frozenset({CONF_IF, "while", "repeat"})


def validate_automation(extra_schema=None, extra_validators=None, single=False):
    if extra_schema is None:
        extra_schema = {}
    if isinstance(extra_schema, cv.Schema):
        extra_schema = extra_schema.schema
    schema = AUTOMATION_SCHEMA.extend(extra_schema)
    has_required_extra = any(
        isinstance(k, vol.Required) and k != CONF_THEN and k.default is vol.UNDEFINED
        for k in schema.schema
    )

    def validator_(value):
        if isinstance(value, list):
            # List of items: either a sequence of actions (no then:) or a list of automations.
            # If the schema requires extra keys beyond then: (e.g. script's id:) or an item has
            # then: and does not start with an action that takes its own then:, it can only be a list
            # of automations. An item such as {if: ..., then: ...} is more likely a then: mis-indented
            # under its action; a then: listed before the action is not.
            if has_required_extra or any(
                isinstance(item, dict)
                and CONF_THEN in item
                and next((k for k in item if k != CONF_TYPE_ID), None)
                not in _NESTED_THEN_ACTIONS
                for item in value
            ):
                return cv.Schema([schema])(value)
            try:
                # First try as a sequence of actions
                # If that succeeds, return immediately
                with cv.remove_prepend_path([CONF_THEN]):
                    return [schema({CONF_THEN: value})]
            except cv.Invalid as err:
                # Next try as a sequence of automations
                try:
                    return cv.Schema([schema])(value)
                except cv.Invalid as err2:
                    if "extra keys not allowed" in str(err2) and len(err2.path) == 2:
                        raise err from None
                    if "Unable to find action" in str(err):
                        raise err2 from None
                    raise cv.MultipleInvalid([err, err2]) from None
        elif isinstance(value, dict):
            if CONF_THEN in value or has_required_extra:
                return [schema(value)]
            with cv.remove_prepend_path([CONF_THEN]):
                return [schema({CONF_THEN: value})]
        # This should only happen with invalid configs, but let's have a nice error message.
        return [schema(value)]

    @schema_extractor("automation")
    def validator(value):
        if value == SCHEMA_EXTRACT:
            return schema

        value = validator_(value)
        if extra_validators is not None:
            value = cv.Schema([extra_validators])(value)
        if single:
            if len(value) != 1:
                raise cv.Invalid("This trigger allows only a single automation")
            return value[0]
        return value

    return validator


AUTOMATION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(Trigger),
        cv.GenerateID(CONF_AUTOMATION_ID): cv.declare_id(Automation),
        cv.Required(CONF_THEN): validate_action_list,
    }
)

AndCondition = cg.esphome_ns.class_("AndCondition", Condition)
OrCondition = cg.esphome_ns.class_("OrCondition", Condition)
NotCondition = cg.esphome_ns.class_("NotCondition", Condition)
XorCondition = cg.esphome_ns.class_("XorCondition", Condition)


@register_condition("and", AndCondition, validate_condition_list)
@register_condition("all", AndCondition, validate_condition_list)
@register_condition("or", OrCondition, validate_condition_list)
@register_condition("any", OrCondition, validate_condition_list)
@register_condition("xor", XorCondition, validate_condition_list)
async def condition_group_to_code(
    config: ConfigType,
    condition_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    # Xor of several stays an object, which evaluates every condition in order; C++ does not
    # define the order of the operands of ``+``.
    if (
        config
        and _is_collecting(condition_id)
        and (len(config) == 1 or condition_id.type is not XorCondition)
    ):
        items = [
            await _build_condition_or_inline(c, template_arg, args) for c in config
        ]

        def emit() -> MockObj:
            return _new_condition_group(
                condition_id, template_arg, [_condition_object(i) for i in items]
            )

        operator = " || " if condition_id.type is OrCondition else " && "
        check = operator.join(_condition_expression(item, args) for item in items)
        can_stop = any(_condition_can_stop(item) for item in items)
        _collect_action(
            _InlineAction(condition_id, [f"return {check};"], emit, can_stop)
        )
        return _COLLECTED_ACTION
    conditions = await build_condition_list(config, template_arg, args)
    return _new_condition_group(condition_id, template_arg, conditions)


def _new_condition_group(
    condition_id: ID, template_arg: cg.TemplateArguments, conditions: list[MockObj]
) -> MockObj:
    # A group of one is that condition for and, or and xor; skip the wrapper.
    if len(conditions) == 1:
        return conditions[0]
    return cg.new_Pvariable(
        condition_id, cg.TemplateArguments(len(conditions), *template_arg), *conditions
    )


@register_condition("not", NotCondition, validate_potentially_and_condition)
async def not_condition_to_code(
    config: ConfigType,
    condition_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    if _is_collecting(condition_id):
        item = await _build_condition_or_inline(config, template_arg, args)
        _collect_action(
            _InlineAction(
                condition_id,
                [f"return !{_condition_expression(item, args)};"],
                lambda: cg.new_Pvariable(
                    condition_id, template_arg, _condition_object(item)
                ),
                _condition_can_stop(item),
            )
        )
        return _COLLECTED_ACTION
    condition = await build_condition(config, template_arg, args)
    return cg.new_Pvariable(condition_id, template_arg, condition)


@register_condition("lambda", LambdaCondition, cv.returning_lambda)
async def lambda_condition_to_code(
    config: ConfigType,
    condition_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    lambda_ = await cg.process_lambda(config, args, return_type=bool)
    return new_lambda_pvariable(
        condition_id, lambda_, StatelessLambdaCondition, template_arg
    )


@register_condition(
    "for",
    ForCondition,
    cv.Schema(
        {
            cv.Required(CONF_TIME): cv.templatable(
                cv.positive_time_period_milliseconds
            ),
            cv.Required(CONF_CONDITION): validate_potentially_and_condition,
        }
    ).extend(cv.COMPONENT_SCHEMA),
)
async def for_condition_to_code(
    config: ConfigType,
    condition_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    condition = await build_condition(
        config[CONF_CONDITION], cg.TemplateArguments(), []
    )
    var = cg.new_Pvariable(condition_id, template_arg, condition)
    await cg.register_component(var, config)
    templ = await cg.templatable(config[CONF_TIME], args, cg.uint32)
    cg.add(var.set_time(templ))
    return var


register_apply_condition(
    "component.is_idle",
    maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(cg.Component),
        }
    ),
    "is_idle()",
)


@register_action(
    "delay",
    DelayAction,
    cv.templatable(cv.positive_time_period_milliseconds),
    synchronous=False,
)
async def delay_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    if not _is_collecting(action_id):
        # Declared before the duration is built, so a lambda can refer to it by its type_id
        var = cg.new_Pvariable(action_id, template_arg)
        cg.add(var.set_delay(await cg.templatable(config, args, cg.uint32)))
        return var
    delay = await cg.templatable(config, args, cg.uint32)

    def emit() -> MockObj:
        var = cg.new_Pvariable(action_id, template_arg)
        cg.add(var.set_delay(delay))
        return var

    def emit_folded(id_: ID, fns: list[SafeExpType]) -> MockObj:
        id_.type = ApplyDelayAction
        entry = async_fold_entry(ApplyDelayEntry.template(template_arg), fns, delay)
        return cg.new_Pvariable(id_, template_arg, entry)

    return collect_async_action(action_id, emit, emit_folded)


def _wrap_bare_if_condition(value: Any) -> Any:
    """Allow a single condition directly under `if:` in place of `condition: {...}`."""
    if not isinstance(value, dict):
        return value
    # `any` and `all` are also registered conditions, but here they are the if action's own keys
    bare = [
        key
        for key in value
        if key in CONDITION_REGISTRY and key not in (CONF_ANY, CONF_ALL)
    ]
    if not bare:
        return value
    if len(bare) > 1:
        raise cv.Invalid(
            f"Only one condition may be given directly under 'if', found {', '.join(bare)}. "
            f"Use '{CONF_CONDITION}', '{CONF_ALL}' or '{CONF_ANY}' to combine conditions"
        )
    if other := [k for k in (CONF_CONDITION, CONF_ANY, CONF_ALL) if k in value]:
        raise cv.Invalid(
            f"'{bare[0]}' given directly under 'if' cannot be used with '{other[0]}'. "
            f"Move it into '{other[0]}'"
        )
    key = bare[0]
    result = {k: v for k, v in value.items() if k != key}
    result[CONF_CONDITION] = {key: value[key]}
    return result


@register_action(
    "if",
    IfAction,
    cv.All(
        _wrap_bare_if_condition,
        {
            cv.Exclusive(
                CONF_CONDITION, CONF_CONDITION
            ): validate_potentially_and_condition,
            cv.Exclusive(CONF_ANY, CONF_CONDITION): validate_potentially_or_condition,
            cv.Exclusive(CONF_ALL, CONF_CONDITION): validate_potentially_and_condition,
            cv.Optional(CONF_THEN): validate_action_list,
            cv.Optional(CONF_ELSE): validate_action_list,
        },
        cv.has_at_least_one_key(CONF_THEN, CONF_ELSE),
        cv.has_at_least_one_key(CONF_CONDITION, CONF_ANY, CONF_ALL),
    ),
    synchronous=True,
)
async def if_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    has_else = CONF_ELSE in config
    # Prepend HasElse bool to template arguments: IfAction<HasElse, Ts...>
    if_template_arg = cg.TemplateArguments(has_else, *template_arg)
    cond_conf = next(el for el in config if el in (CONF_ANY, CONF_ALL, CONF_CONDITION))
    build_cond, build_list = _control_flow_builders(action_id)
    condition = await build_cond(config[cond_conf], template_arg, args)
    then_actions = else_actions = None
    if CONF_THEN in config:
        then_actions = await build_list(config[CONF_THEN], template_arg, args)
    if has_else:
        else_actions = await build_list(config[CONF_ELSE], template_arg, args)
    if _is_collecting(action_id) and _plans_inline(then_actions, else_actions):
        return _collect_control_flow(
            action_id,
            _if_statements(
                condition,
                args,
                _plan_statements(then_actions),
                _plan_statements(else_actions) if has_else else None,
            ),
        )
    var = cg.new_Pvariable(action_id, if_template_arg, _condition_object(condition))
    _add_if_branches(
        var,
        None
        if then_actions is None
        else _emit_action_plan(then_actions, template_arg, args),
        None
        if else_actions is None
        else _emit_action_plan(else_actions, template_arg, args),
    )
    return var


def _add_if_branches(
    var: MockObj,
    then_actions: list[MockObj] | None,
    else_actions: list[MockObj] | None,
) -> None:
    """Add the branches of an IfAction one action at a time; None leaves a branch out."""
    if then_actions is not None:
        for action in then_actions:
            cg.add(var.add_then_action(action))
        cg.add(var.finish_then())
    if else_actions is not None:
        for action in else_actions:
            cg.add(var.add_else_action(action))
        cg.add(var.finish_else())


def _validate_choice(choice: ConfigType) -> ConfigType:
    """A choice is either `if` with `then`, or `else` on its own."""
    if CONF_ELSE in choice:
        for key in (CONF_IF, CONF_THEN):
            if key in choice:
                raise cv.Invalid(f"'{key}' cannot be used with 'else'", path=[key])
        return choice
    for key in (CONF_IF, CONF_THEN):
        if key not in choice:
            raise cv.Invalid(f"'{key}' is required", path=[key])
    return choice


def _validate_choose_else(choices: list[ConfigType]) -> list[ConfigType]:
    """`else` may only be the last choice, and not the only one."""
    for index, choice in enumerate(choices[:-1]):
        if CONF_ELSE in choice:
            raise cv.Invalid(
                "Only the last choice may be 'else'", path=[index, CONF_ELSE]
            )
    if len(choices) == 1 and CONF_ELSE in choices[0]:
        raise cv.Invalid(
            "At least one choice must have 'if' and 'then'", path=[0, CONF_ELSE]
        )
    return choices


@register_action(
    CONF_CHOOSE,
    IfAction,
    cv.All(
        cv.ensure_list(
            cv.All(
                cv.Schema(
                    {
                        cv.GenerateID(CONF_CHOICE_ID): cv.declare_id(IfAction),
                        cv.Optional(CONF_IF): validate_potentially_and_condition,
                        cv.Optional(CONF_THEN): validate_action_list,
                        cv.Optional(CONF_ELSE): validate_action_list,
                    }
                ),
                _validate_choice,
            )
        ),
        cv.Length(min=1),
        _validate_choose_else,
    ),
    synchronous=True,
)
async def choose_action_to_code(
    config: list[ConfigType],
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    # Built as a chain of if/else actions: each choice's else branch holds the next choice,
    # and the last choice's else branch holds the `else` actions, if any.
    build_cond, build_list = _control_flow_builders(action_id)
    else_actions: list[MockObj] | None = None
    if CONF_ELSE in config[-1]:
        else_actions = await build_list(config[-1][CONF_ELSE], template_arg, args)
        config = config[:-1]
    built = [
        (
            await build_cond(choice[CONF_IF], template_arg, args),
            await build_list(choice[CONF_THEN], template_arg, args),
        )
        for choice in config
    ]
    # A lambda can reach a choice by a manual id, so those stay objects
    if (
        _is_collecting(action_id)
        and not any(choice[CONF_CHOICE_ID].is_manual for choice in config)
        and _plans_inline(else_actions, *(then for _, then in built))
    ):
        statements = None if else_actions is None else _plan_statements(else_actions)
        for condition, then_actions in reversed(built):
            statements = _if_statements(
                condition,
                args,
                _plan_statements(then_actions),
                statements,
            )
        return _collect_control_flow(action_id, statements)
    if else_actions is not None:
        else_actions = _emit_action_plan(else_actions, template_arg, args)
    var: MockObj | None = None
    for index in reversed(range(len(config))):
        choice = config[index]
        condition, then_actions = built[index]
        if_template_arg = cg.TemplateArguments(else_actions is not None, *template_arg)
        choice_id = action_id if index == 0 else choice[CONF_CHOICE_ID]
        var = cg.new_Pvariable(choice_id, if_template_arg, _condition_object(condition))
        _add_if_branches(
            var, _emit_action_plan(then_actions, template_arg, args), else_actions
        )
        else_actions = [var]
    return var


@register_action(
    "while",
    WhileAction,
    cv.Schema(
        {
            cv.Required(CONF_CONDITION): validate_potentially_and_condition,
            cv.Required(CONF_THEN): validate_action_list,
        }
    ),
    synchronous=True,
)
async def while_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    build_cond, build_list = _control_flow_builders(action_id)
    condition = await build_cond(config[CONF_CONDITION], template_arg, args)
    actions = await build_list(config[CONF_THEN], template_arg, args)
    # An empty body exits the loop at once, unlike an empty C++ loop body
    if _is_collecting(action_id) and actions and _plans_inline(actions):
        return _collect_control_flow(
            action_id,
            [
                "while (true) {",
                *_condition_statements(condition, args),
                "if (!esphome__condition)\n  break;",
                *_plan_statements(actions),
                _STOP_CHECK,
                "}",
            ],
        )
    var = cg.new_Pvariable(action_id, template_arg, _condition_object(condition))
    for action in _emit_action_plan(actions, template_arg, args):
        cg.add(var.add_then_action(action))
    cg.add(var.finish_then())
    return var


def _shadow_iteration(args: TemplateArgsType) -> TemplateArgsType:
    """Rename an inherited `iteration` so the inner repeat's own counter can shadow it."""
    names = {name for _, name in args}
    renamed: TemplateArgsType = []
    for type_, name in args:
        if name == "iteration":
            depth = 1
            while f"iteration_{depth}" in names:
                depth += 1
            name = f"iteration_{depth}"
            names.add(name)
        renamed.append((type_, name))
    return renamed


@register_action(
    "repeat",
    RepeatAction,
    cv.Schema(
        {
            cv.Required(CONF_COUNT): cv.templatable(cv.positive_not_null_int),
            cv.Required(CONF_THEN): validate_action_list,
        }
    ),
    synchronous=True,
)
async def repeat_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    count_template = await cg.templatable(config[CONF_COUNT], args, cg.uint32)
    shadowed = _shadow_iteration(args)
    then_template = cg.TemplateArguments(cg.uint32, *template_arg.args)
    then_args = [(cg.uint32, "iteration"), *shadowed]
    build_list = _build_action_plan if _is_collecting(action_id) else build_action_list
    actions = await build_list(config[CONF_THEN], then_template, then_args)
    if _is_collecting(action_id) and actions and _plans_inline(actions):
        # The body reads an outer `iteration` under its new name, and the count is read
        # again for every iteration, outside the scope of the body's own `iteration`.
        aliases = [
            f"const auto &{new} = {old};"
            for (_, old), (_, new) in zip(args, shadowed, strict=True)
            if old != new
        ]
        count = immediate_lambda_call(count_template)
        loop_condition = f"esphome__iteration < {count}"
        return _collect_control_flow(
            action_id,
            [
                "{",
                *aliases,
                f"for (uint32_t esphome__iteration = 0; {loop_condition}; esphome__iteration++) {{",
                "const uint32_t iteration = esphome__iteration;",
                *_plan_statements(actions),
                _STOP_CHECK,
                "}",
                "}",
            ],
        )
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_count(count_template))
    for action in _emit_action_plan(actions, then_template, then_args):
        cg.add(var.add_then_action(action))
    cg.add(var.finish_then())
    return var


_validate_wait_until = cv.maybe_simple_value(
    {
        cv.Required(CONF_CONDITION): validate_potentially_and_condition,
        cv.Optional(CONF_TIMEOUT): cv.templatable(cv.positive_time_period_milliseconds),
    },
    key=CONF_CONDITION,
)


@register_action("wait_until", WaitUntilAction, _validate_wait_until, synchronous=False)
async def wait_until_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    build_cond, _ = _control_flow_builders(action_id)
    condition = await build_cond(config[CONF_CONDITION], template_arg, args)
    if not _is_collecting(action_id):
        # Declared before the timeout is built, so a lambda can refer to it by its type_id
        var = cg.new_Pvariable(action_id, template_arg, condition)
        if (timeout := config.get(CONF_TIMEOUT)) is not None:
            cg.add(
                var.set_timeout_value(await cg.templatable(timeout, args, cg.uint32))
            )
        await cg.register_component(var, {})
        return var
    timeout = None
    if (timeout_conf := config.get(CONF_TIMEOUT)) is not None:
        timeout = await cg.templatable(timeout_conf, args, cg.uint32)
    # Declared when the plan is emitted, but registered where it is in the YAML, as a plain wait_until is
    registration = cg.reserve_component_registration()

    def emit() -> MockObj:
        var = cg.new_Pvariable(action_id, template_arg, _condition_object(condition))
        cg.add_optional(var.set_timeout_value, timeout)
        registration.register(var)
        return var

    def emit_folded(id_: ID, fns: list[SafeExpType]) -> MockObj:
        id_.type = ApplyWaitUntilAction
        entry_type = ApplyWaitUntilEntry.template(template_arg)
        condition_fn = apply_static_function(
            id_,
            cg.bool_,
            _apply_params(args),
            [f"return {_condition_expression(condition, args)};"],
        )
        entry = async_fold_entry(
            entry_type,
            fns,
            condition_fn,
            cg.nullptr if timeout is None else timeout,
        )
        var = cg.new_Pvariable(id_, template_arg, entry)
        registration.register(var)
        return var

    return collect_async_action(action_id, emit, emit_folded)


# Lambda executes user C++ inline and returns — synchronous by execution model.
# User code could theoretically store the StringRef for deferred use, but StringRef
# is a view type and storing views beyond their scope is always unsafe regardless
# of this optimization.  Marking non-synchronous would disable StringRef for nearly
# all user services since most use lambda.
@register_action("lambda", LambdaAction, cv.lambda_, synchronous=True)
async def lambda_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    lambda_ = await cg.process_lambda(config, args, return_type=cg.void)
    return new_lambda_pvariable(action_id, lambda_, StatelessLambdaAction, template_arg)


_POLLING_COMPONENT_SCHEMA = maybe_simple_id(
    {cv.Required(CONF_ID): cv.use_id(cg.PollingComponent)}
)


async def _polling_component_action(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
    calls: list[str],
) -> MockObj:
    """Run ``calls`` on the component once it is ready, through ``PollingComponent``.

    An if block, not an early return, so actions merged after this one still run.
    """
    parent = await apply_parent(config)
    statements = [
        f"{cg.PollingComponent} &esphome__component = *{parent};",
        "if (esphome__component.is_ready()) {",
        *(f"  esphome__component.{call};" for call in calls),
        "}",
    ]
    return apply_statements_action(action_id, template_arg, args, statements)


for _name, _call in (
    ("component.update", "update()"),
    ("component.suspend", "stop_poller()"),
):
    register_action(_name, ApplyAction, _POLLING_COMPONENT_SCHEMA, synchronous=True)(
        partial(_polling_component_action, calls=[_call])
    )


@register_action(
    "component.resume",
    ApplyAction,
    maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(cg.PollingComponent),
            cv.Optional(CONF_UPDATE_INTERVAL): cv.templatable(cv.poll_interval),
        }
    ),
    synchronous=True,
)
async def component_resume_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    calls: list[str] = []
    if (interval := config.get(CONF_UPDATE_INTERVAL)) is not None:
        if isinstance(interval, Lambda):
            # Built with the trigger's own argument types and always called, so the body
            # may modify its by-value arguments
            lamb = await cg.process_lambda(interval, args, return_type=cg.uint32)
            interval = immediate_lambda_call(lamb)
        calls.append(f"set_update_interval({cg.safe_exp(interval)})")
    calls.append("start_poller()")
    return await _polling_component_action(config, action_id, template_arg, args, calls)


async def build_action(
    full_config: ConfigType, template_arg: cg.TemplateArguments, args: TemplateArgsType
) -> MockObj:
    registry_entry, config = cg.extract_registry_entry_config(
        ACTION_REGISTRY, full_config
    )
    action_id = full_config[CONF_TYPE_ID]
    builder = registry_entry.coroutine_fun
    return await builder(config, action_id, template_arg, args)


async def _build_action_or_inline(
    full_config: ConfigType, template_arg: cg.TemplateArguments, args: TemplateArgsType
) -> MockObj | _InlineAction | _InlineAsync:
    """Run the action's builder, and return what it collected if it emitted no object.

    An action with a manual ``type_id`` keeps its object: a lambda can reach it by that id.
    """
    action_id = full_config[CONF_TYPE_ID]
    if action_id.is_manual:
        return await build_action(full_config, template_arg, args)
    collector = _InlineCollector(action_id, _builder_name(full_config))
    token = _INLINE_COLLECTOR.set(collector)
    try:
        action = await build_action(full_config, template_arg, args)
    finally:
        _INLINE_COLLECTOR.reset(token)
    _check_collected(action, collector)
    return collector.action if action is _COLLECTED_ACTION else action


def _check_collected(result: MockObj, collector: _InlineCollector) -> None:
    """Returning anything else would silently drop the collected item from the firmware."""
    if (result is _COLLECTED_ACTION) != (collector.action is not None):
        raise EsphomeError(
            f"The builder of {collector.name} must return the result of "
            "its apply builder unchanged"
        )


def _builder_name(full_config: ConfigType) -> str:
    """For an error: the id is usually generated, so the registry key tells the author where to look."""
    name = next(key for key in full_config if key != CONF_TYPE_ID)
    return f"'{name}' ({full_config[CONF_TYPE_ID]})"


async def _build_condition_or_inline(
    full_config: ConfigType, template_arg: cg.TemplateArguments, args: TemplateArgsType
) -> MockObj | _InlineCondition:
    """Condition counterpart of ``_build_action_or_inline``."""
    condition_id = full_config[CONF_TYPE_ID]
    if condition_id.is_manual:
        return await build_condition(full_config, template_arg, args)
    collector = _InlineCollector(condition_id, _builder_name(full_config))
    token = _INLINE_COLLECTOR.set(collector)
    try:
        condition = await build_condition(full_config, template_arg, args)
    finally:
        _INLINE_COLLECTOR.reset(token)
    _check_collected(condition, collector)
    if condition is not _COLLECTED_ACTION:
        return condition
    collected = collector.action
    # ``return <check>;`` from a builder, or a lambda call with its ``;``
    if (
        len(collected.statements) != 1
        or not collected.statements[0].startswith(("return ", "["))
        or not collected.statements[0].endswith(";")
    ):
        raise EsphomeError(
            f"The condition {collector.name} must generate one "
            f"'return <expression>;' statement, not {collected.statements}"
        )
    expression = collected.statements[0].removeprefix("return ").removesuffix(";")
    return _InlineCondition(expression, collected.emit, collected.can_stop)


def _run_function(
    id_: ID,
    running_type: MockObj,
    args: TemplateArgsType,
    statements: list[str],
    add_global_: Callable[[Statement], object] | None = None,
) -> MockObj:
    """``void fn(const running_type &esphome__running, args...)``, which returns at a stop check once it reads 0.

    ``add_global_`` places its declaration."""
    return cg.new_static_function(
        _apply_function_name(id_),
        cg.void,
        [
            (running_type.operator("const").operator("ref"), _RUNNING_PARAM),
            *_apply_params(args),
        ],
        statements,
        add_global_,
    )


def _emit_inline_run(
    run: list[_InlineAction],
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    """Emit one object for adjacent inline actions.

    A single action is emitted as if never collected, unless it is control flow, which has no
    other form once collected.
    """
    if len(run) == 1 and run[0].emit is not None:
        return run[0].emit()
    id_ = run[0].id_.copy()
    id_.type = ApplyRunAction
    fn = _run_fn(run, cg.int_, args)
    return cg.new_Pvariable(id_, cg.TemplateArguments(fn, *template_arg))


def _run_fn(
    run: list[_InlineAction], running_type: MockObj, args: TemplateArgsType
) -> MockObj:
    """The function of a merged run, named after its first action."""
    return _run_function(run[0].id_, running_type, args, _run_statements(run))


async def _build_action_plan(
    config: list[ConfigType], templ: cg.TemplateArguments, arg_type: TemplateArgsType
) -> list[_PlanItem]:
    """Build the actions of ``config``; adjacent inline actions stay together, not yet emitted."""
    plan: list[_PlanItem] = []
    for conf in config:
        _plan_append(plan, await _build_action_or_inline(conf, templ, arg_type))
    return plan


def _plan_append(
    plan: list[_PlanItem], action: MockObj | _InlineAction | _InlineAsync
) -> None:
    """Add ``action`` to the plan; an async action takes the free run before it and every run after it."""
    last = plan[-1] if plan else None
    if isinstance(action, _InlineAsync):
        if isinstance(last, list):
            action.before = plan.pop()
        plan.append(action)
    elif not isinstance(action, _InlineAction):
        plan.append(action)
    elif isinstance(last, _InlineAsync):
        last.after.append(action)
    elif isinstance(last, list):
        last.append(action)
    else:
        plan.append([action])


def _emit_action_plan(
    plan: list[_PlanItem],
    templ: cg.TemplateArguments,
    arg_type: TemplateArgsType,
) -> list[MockObj]:
    return [_emit_plan_item(item, templ, arg_type) for item in plan]


def _emit_plan_item(
    item: _PlanItem, templ: cg.TemplateArguments, arg_type: TemplateArgsType
) -> MockObj:
    if isinstance(item, _InlineAsync):
        return _emit_async(item, arg_type)
    if isinstance(item, list):
        return _emit_inline_run(item, templ, arg_type)
    return item


def _emit_async(action: _InlineAsync, arg_type: TemplateArgsType) -> MockObj:
    """The fold of an async action and the runs it took (nullptr for a side without one), or the plain action."""
    if not action.before and not action.after:
        return action.emit()
    # uint8_t: the run's own stop flag, cleared by async_action_stop_runs
    functions = [
        _run_fn(run, cg.uint8, arg_type) if run else cg.nullptr
        for run in (action.before, action.after)
    ]
    return action.emit_folded(action.id_.copy(), functions)


async def build_action_list(
    config: list[ConfigType], templ: cg.TemplateArguments, arg_type: TemplateArgsType
) -> list[MockObj]:
    """Build the actions of ``config``, merging adjacent inline actions into one object.

    The result can therefore be shorter than ``config``.
    """
    plan = await _build_action_plan(config, templ, arg_type)
    return _emit_action_plan(plan, templ, arg_type)


async def build_condition(
    full_config: ConfigType, template_arg: cg.TemplateArguments, args: TemplateArgsType
) -> MockObj:
    registry_entry, config = cg.extract_registry_entry_config(
        CONDITION_REGISTRY, full_config
    )
    action_id = full_config[CONF_TYPE_ID]
    builder = registry_entry.coroutine_fun
    return await builder(config, action_id, template_arg, args)


async def build_condition_list(
    config: ConfigType, templ: cg.TemplateArguments, args: TemplateArgsType
) -> list[MockObj]:
    conditions: list[MockObj] = []
    for conf in config:
        condition = await build_condition(conf, templ, args)
        conditions.append(condition)
    return conditions


def has_non_synchronous_actions(actions: ConfigType) -> bool:
    """Check if a validated action list contains any non-synchronous actions.

    Non-synchronous actions (delay, wait_until, script.wait, etc.) store
    trigger args for later execution, making non-owning types like StringRef
    unsafe.

    Accepts an action list, a single action, or an automation. Only the keys of
    action entries are looked up as action names; the options of an action are
    only searched for nested action lists (``then:``, ``else:``, ...), so an
    option that shares a name with an action, such as the ``delay:`` option of
    ``speaker_source.set_playlist_delay``, is not mistaken for that action.
    """
    if isinstance(actions, list):
        return any(has_non_synchronous_actions(item) for item in actions)
    if isinstance(actions, dict):
        for key, options in actions.items():
            if key in ACTION_REGISTRY and not ACTION_REGISTRY[key].synchronous:
                return True
            if _options_have_non_synchronous_actions(options):
                return True
    return False


def _options_have_non_synchronous_actions(options: Any) -> bool:
    """Search an action's options for nested action lists, without treating option keys as actions."""
    if isinstance(options, list):
        return has_non_synchronous_actions(options)
    if isinstance(options, dict):
        return any(_options_have_non_synchronous_actions(v) for v in options.values())
    return False


def owning_args(args: TemplateArgsType, conf: ConfigType) -> TemplateArgsType:
    """Pass std::string instead of StringRef to an automation that defers, as it keeps its arguments."""
    if not has_non_synchronous_actions(conf):
        return args
    return [
        (cg.std_string if type_ is cg.StringRef else type_, name)
        for type_, name in args
    ]


def validate_no_deferring_actions(
    context: str, data: str = "the trigger data"
) -> Callable[[ConfigType], ConfigType]:
    """Return a validator that rejects deferring actions in a validated automation.

    Use it for triggers whose arguments only live while the callback runs (views into a reused
    buffer, a JSON document freed on return, ...): deferring actions keep the arguments for later.

    :param context: Where the automation is, for the error message, e.g. ``"on_json and on_data"``.
    :param data: What is only valid while the automation runs, for the error message.
    """

    def validator(value: ConfigType) -> ConfigType:
        if has_non_synchronous_actions(value):
            raise cv.Invalid(
                f"Deferring actions (delay, wait_until, script.wait, ...) are not allowed in "
                f"{context}: {data} is only valid while the automation runs. Copy what you need "
                "into globals first, then defer in a separate script or automation."
            )
        return value

    return validator


def validate_synchronous_automation(
    context: str,
    data: str = "the trigger data",
    extra_schema=None,
    extra_validators=None,
    single: bool = False,
) -> cv.All:
    """``validate_automation()`` that also rejects deferring actions.

    See ``validate_no_deferring_actions()`` for ``context`` and ``data``; the other parameters are
    passed to ``validate_automation()``.
    """
    return cv.All(
        validate_automation(
            extra_schema=extra_schema,
            extra_validators=extra_validators,
            single=single,
        ),
        validate_no_deferring_actions(context, data),
    )


async def new_automation(
    args: TemplateArgsType, config: ConfigType, *ctor_args: MockObj
) -> MockObj:
    """Create the ``Automation<args>`` for an ``on_*`` config with its actions.

    For a parent that stores and fires the automation itself; ``build_automation`` attaches it to a trigger.
    """
    plan = await _build_automation_plan(args, config)
    return _automation_from_plan(plan, args, config, *ctor_args)


async def _build_automation_plan(
    args: TemplateArgsType, config: ConfigType
) -> list[_PlanItem]:
    return await _build_action_plan(config[CONF_THEN], _args_templ(args), args)


def _automation_from_plan(
    plan: list[_PlanItem],
    args: TemplateArgsType,
    config: ConfigType,
    *ctor_args: MockObj,
) -> MockObj:
    templ = _args_templ(args)
    obj = cg.new_Pvariable(config[CONF_AUTOMATION_ID], templ, *ctor_args)
    for action in _emit_action_plan(plan, templ, args):
        cg.add(obj.add_action(action))
    return obj


def _is_direct(plan: list[_PlanItem], config: ConfigType) -> bool:
    """Whether an automation is all inline actions without a manual id, so it needs no objects.

    Callbacks drop its stop checks; a stoppable target keeps them.
    """
    return (
        not config[CONF_AUTOMATION_ID].is_manual
        and len(plan) == 1
        and isinstance(plan[0], list)
    )


def _direct_statements(plan: list[_PlanItem], config: ConfigType) -> list[str] | None:
    if not _is_direct(plan, config):
        return None
    return _statements_without_stop_checks(plan[0])


def _direct_function(
    plan: list[_PlanItem],
    args: TemplateArgsType,
    config: ConfigType,
) -> MockObj | None:
    """The function that runs ``plan`` if it is direct, named after its first action."""
    if (statements := _direct_statements(plan, config)) is None:
        return None
    return apply_static_function(
        plan[0][0].id_, cg.void, _apply_params(args), statements
    )


def _call_target(
    plan: list[_PlanItem],
    args: TemplateArgsType,
    config: ConfigType,
) -> MockObj:
    """What a generated callback calls: the direct function, else ``<automation>->trigger``."""
    if (target := _direct_function(plan, args, config)) is None:
        target = parent_ref(_automation_from_plan(plan, args, config)).trigger
    return target


def _args_templ(args: TemplateArgsType) -> cg.TemplateArguments:
    return cg.TemplateArguments(*(arg[0] for arg in args))


def _arg_names(args: TemplateArgsType) -> str:
    return ", ".join(name for _, name in args)


def _when_call(
    when: str | ApplyCall | None, parent: MockObj | None
) -> ApplyCall | None:
    if when is None:
        return None
    call = when if isinstance(when, ApplyCall) else ApplyCall(when)
    if parent is None and call.names_parent:
        raise ValueError(f"trigger filter {call.target!r} names {{parent}}")
    return call


async def build_automation(
    trigger: MockObj, args: TemplateArgsType, config: ConfigType
) -> MockObj:
    return await new_automation(args, config, trigger)


@dataclass(frozen=True)
class AutomationPlan:
    """The built actions of an automation, before they become an Automation or a function."""

    actions: list[_PlanItem]
    args: TemplateArgsType
    config: ConfigType

    @property
    def direct(self) -> bool:
        """Whether it can run as a function: every action inline and no manual id."""
        return _is_direct(self.actions, self.config)

    def run_function(
        self, trigger: MockObj, add_global_: Callable[[Statement], object]
    ) -> MockObj:
        """The function ``esphome__<trigger id>__fn`` running a direct plan; it takes the run count
        and returns as soon as a stop (``script.stop``) clears it."""
        if not self.direct:
            raise EsphomeError(
                "run_function() needs a direct plan; use build() for this one"
            )
        return _run_function(
            trigger.base,
            cg.int_,
            self.args,
            _run_statements(self.actions[0]),
            add_global_,
        )

    def build(self, trigger: MockObj) -> MockObj:
        """Build the actions on ``trigger`` as an Automation, like ``build_automation``."""
        return _automation_from_plan(self.actions, self.args, self.config, trigger)


async def plan_automation(args: TemplateArgsType, config: ConfigType) -> AutomationPlan:
    """Build the actions of ``config``, to emit later with ``run_function()`` or ``build()``."""
    return AutomationPlan(await _build_automation_plan(args, config), args, config)


async def build_component_automation(
    config: ConfigType,
    component_class: MockObjClass,
    priority: float | None = None,
    *,
    id_key: str = CONF_TRIGGER_ID,
    template_args: Sequence[SafeExpType] = (),
    args: Sequence[tuple[SafeExpType, str]] = (),
    ctor_args: Sequence[SafeExpType] = (),
) -> MockObj:
    """Create and register ``component_class<function[, priority bits], *template_args>(*ctor_args)``,
    whose function takes ``args`` and runs the automation's actions; ``config[id_key]`` names it.
    """
    name, build = declare_automation_function(list(args), config)
    id_ = config[id_key].copy()
    id_.type = component_class
    bits = [] if priority is None else [_float_bits(priority)]
    var = cg.new_Pvariable(
        id_, cg.TemplateArguments(name, *bits, *template_args), *ctor_args
    )
    # Registered before the actions are built, which can wait for other ids
    await cg.register_component(var, config)
    await build()
    return var


def _float_bits(value: float) -> HexInt:
    """``value`` as a C++ float's bit pattern, for a template argument.

    Out of float range becomes signed infinity, as the C++ conversion does.
    """
    try:
        packed = struct.pack("<f", value)
    except OverflowError:
        packed = struct.pack("<f", math.copysign(math.inf, value))
    (bits,) = struct.unpack("<I", packed)
    return HexInt(bits)


def declare_automation_function(
    args: TemplateArgsType, config: ConfigType, after: list[str] | None = None
) -> tuple[MockObj, Callable[[], Awaitable[None]]]:
    """Declare a ``static void`` function that runs ``config``; return its name and the coroutine that defines its body.

    Await it once the object naming the function exists; ``after`` runs after the last action unless stopped.
    """
    automation_id = config[CONF_AUTOMATION_ID]
    fn_id = cg.unique_global_id(_apply_function_name(automation_id), None)
    name = fn_id.id
    define = cg.declare_static_function(name, cg.void, _apply_params(args))
    CORE.register_variable(fn_id, cg.RawExpression(name))

    async def build() -> None:
        plan = await _build_automation_plan(args, config)
        if after:
            after_id = cg.unique_global_id(f"{automation_id.id}__after", ApplyAction)
            _plan_append(
                plan,
                _inline_action(after_id, cg.void, _args_templ(args), args, after),
            )
        if (body := _direct_statements(plan, config)) is None:
            automation = _automation_from_plan(plan, args, config)
            body = [f"{parent_ref(automation)}->trigger({_arg_names(args)});"]
        define(body)

    return cg.RawExpression(name), build


async def build_trigger_callback(
    args: TemplateArgsType,
    config: ConfigType,
    params: TemplateArgsType,
    forward: Sequence[str | Expression] | None = None,
    when: str | ApplyCall | None = None,
    parent: MockObj | None = None,
) -> MockObj:
    """Build ``config`` and return a static function to register as the callback.

    An automation that is all inline actions becomes a function with no Automation or action
    objects, registered itself when the callback passes its arguments unchanged; otherwise the
    function triggers an Automation. A function pointer, unlike a lambda per site, shares one
    ``Callback::create`` per signature, so ``setup()`` needs no stack slot per registration.

    ``params`` are the parent callback's parameters, ``forward`` the expressions passed to
    the actions (default: the parameter names; write the parent as ``parent_ref(var)``),
    ``when`` a filter the callback returns early on, skipped like any ``ApplyCall`` when none
    of its keys is set. ``when`` may name ``parent`` as ``{parent}``, e.g.
    ``"{parent}->is_fully_open()"``.
    """
    call = _when_call(when, parent)
    plan = await _build_automation_plan(args, config)
    return await _trigger_callback(plan, args, config, params, forward, call, parent)


async def _trigger_target_function(
    args: TemplateArgsType, config: ConfigType, stoppable: bool
) -> MockObj:
    """The ``TriggerTarget`` function for ``config``: one of the adapters in ``automation.h``."""
    plan = await _build_automation_plan(args, config)
    types = _args_templ(args)
    if (
        stoppable
        and _is_direct(plan, config)
        and _STOP_CHECK in (statements := _run_statements(plan[0]))
    ):
        body = _run_function(plan[0][0].id_, cg.uint8, args, statements)
        return _trigger_target_stoppable.template(body, *types)
    if (body := _direct_function(plan, args, config)) is not None:
        return _trigger_target_call.template(body, *types)
    automation = _automation_from_plan(plan, args, config)
    return _trigger_target_automation.template(
        UnaryOpExpression("&", automation), *types
    )


async def build_trigger_target(
    args: TemplateArgsType,
    config: ConfigType,
    *,
    stoppable: bool = False,
) -> MockObj:
    """Build ``config`` into a ``TriggerTarget<args>``, in place of a ``Trigger`` member.

    Pass it to a setter, not the parent's constructor:
    ``cg.add(var.set_turn_on_action(await build_trigger_target([], conf)))``.
    ``stoppable``: an action may stop it from inside, so an inline run ends early (one byte of RAM).
    """
    target = await _trigger_target_function(args, config, stoppable)
    return TriggerTarget.template(_args_templ(args))(target)


async def _trigger_callback(
    plan: list[_PlanItem],
    args: TemplateArgsType,
    config: ConfigType,
    params: TemplateArgsType,
    forward: Sequence[str | Expression] | None,
    call: ApplyCall | None,
    parent: MockObj | None,
) -> MockObj:
    target = _call_target(plan, args, config)
    statements: list[str] = []
    if call is not None:
        members = call.members
        values = _apply_values(config, members)
        if _apply_call_active(members, values):
            check = await _render_call(
                "trigger filter",
                call.target,
                members,
                values,
                config,
                None if parent is None else str(parent_ref(parent)),
                params,
                compare=True,
            )
            statements.append(f"if (!({check}))\n  return;")
    if forward is None:
        if _is_direct(plan, config) and not statements and _same_types(params, args):
            return target
        forward = [name for _, name in params]
    statements.append(f"{target}({', '.join(map(str, forward))});")
    return apply_static_function(
        config[CONF_AUTOMATION_ID], cg.void, _apply_params(params), statements
    )


def _same_types(params: TemplateArgsType, args: TemplateArgsType) -> bool:
    return [str(cg.safe_exp(t)) for t, _ in params] == [
        str(cg.safe_exp(t)) for t, _ in args
    ]


async def build_callback_automation(
    parent: MockObj,
    callback_method: str,
    args: TemplateArgsType,
    config: ConfigType,
    forwarder: MockObj | MockObjClass | None = None,
    params: TemplateArgsType | None = None,
    forward: Sequence[str | Expression] | None = None,
    when: str | ApplyCall | None = None,
) -> None:
    """Build an Automation and register it as a callback on the parent.

    Eliminates the need for a Trigger wrapper object by registering the
    automation's trigger() directly as a callback on the parent component.

    Uses template forwarder structs so the compiler deduplicates the operator()
    body across all call sites with the same signature. The forwarder must be
    pointer-sized (single Automation* field) to fit inline in Callback::ctx_
    and avoid heap allocation.

    With ``params``, ``forward`` or ``when`` the callback is instead the static function
    of ``build_trigger_callback``. An automation that is all inline actions needs no
    objects, so it also takes that function when no filter is given. A ``forwarder`` given
    with them is used when the automation does need objects; they must then describe the
    same filter. A ``forwarder`` alone keeps its objects.

    :param parent: The component object (e.g., button, sensor).
    :param callback_method: Name of the callback method (e.g., "add_on_press_callback").
    :param args: Automation template args as list of (type, name) tuples.
    :param config: The automation config dict.
    :param forwarder: Optional forwarder type to use instead of the default
        TriggerForwarder<Ts...>. Pass any struct type whose aggregate init takes
        a single Automation pointer (e.g., TriggerOnTrueForwarder).
    """
    custom = params is not None or forward is not None or when is not None
    if not custom and (
        forwarder is TriggerOnTrueForwarder or forwarder is TriggerOnFalseForwarder
    ):
        if args:
            raise ValueError(f"{forwarder} triggers an automation with no arguments")
        params, forward, custom = [(cg.bool_, "state")], [], True
        when = "state" if forwarder is TriggerOnTrueForwarder else "!state"
    call = _when_call(when, parent)
    plan = await _build_automation_plan(args, config)
    # A forwarder alone says nothing about what it filters, so it cannot be replaced
    if (custom and forwarder is None) or (
        (custom or forwarder is None) and _is_direct(plan, config)
    ):
        callback = await _trigger_callback(
            plan,
            args,
            config,
            args if params is None else params,
            forward,
            call,
            parent,
        )
        cg.add(getattr(parent, callback_method)(callback))
        return
    obj = _automation_from_plan(plan, args, config)
    # Use template forwarder structs for deduplication. The compiler generates
    # one operator() per forwarder type; different automation pointers are just
    # data in the struct.
    if forwarder is None:
        forwarder = TriggerForwarder.template(*(arg[0] for arg in args))
    # RawExpression for aggregate init — both forwarder and obj are codegen
    # MockObjs (not user input), and there's no Expression type for positional
    # aggregate initialization (StructInitializer uses named fields).
    cg.add(getattr(parent, callback_method)(cg.RawExpression(f"{forwarder}{{{obj}}}")))


async def build_parent_callback_automation(
    parent: MockObj, callback_method: str, arg: tuple[Any, str], config: ConfigType
) -> None:
    """Register an Automation that receives ``parent`` from a callback that carries nothing.

    ``arg`` is the automation's ``(type, name)``, e.g. ``(Fan.operator("ptr"), "x")``.
    """
    await build_callback_automation(
        parent, callback_method, [arg], config, params=[], forward=[parent_ref(parent)]
    )


async def build_trigger_automations(
    parent: MockObj | None,
    config: ConfigType,
    entries: tuple[tuple[str, TemplateArgsType], ...],
) -> None:
    """Instantiate each entry's Trigger class, with ``parent`` when given, and build its automations.

    ``entries`` are ``(conf_key, args)`` pairs; the class comes from the entry's ``CONF_TRIGGER_ID``.
    """
    ctor_args = () if parent is None else (parent,)
    for conf_key, args in entries:
        for conf in config.get(conf_key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], *ctor_args)
            await build_automation(trigger, args, conf)


@dataclass(frozen=True, slots=True)
class AutomationList:
    """Automations a parent keeps in an ``AutomationList<count_define, args...>`` and triggers itself.

    The parent adds each one with ``add_<conf_key>_automation()``. ``count_define`` is the most
    automations any one parent gets; it is absent when none do.
    """

    conf_key: str
    count_define: str
    args: TemplateArgsType


async def build_automation_lists(
    parent: MockObj, config: ConfigType, entries: tuple[AutomationList, ...]
) -> None:
    """Build each entry's automations and add them to the parent's slot-counted list."""
    for entry in entries:
        request_slot = cg.slot_counter(entry.count_define)
        for conf in config.get(entry.conf_key, []):
            request_slot(str(parent))
            obj = await new_automation(entry.args, conf)
            cg.add(getattr(parent, f"add_{entry.conf_key}_automation")(obj))


# The changed filter for GroupedAutomation: CHANGE_TRIGGER.changed.
# Fully qualified, under esphome::internal, so no YAML id can clash with it.
CHANGE_TRIGGER = (
    cg.global_ns.namespace("esphome").namespace("internal").namespace("change_trigger")
)


@dataclass(frozen=True, slots=True)
class Edge:
    """A GroupedAutomation filter: runs when the watched value becomes ``target``.

    The previous value starts at zero, so a target of zero does not run on the first publish.
    """

    target: SafeExpType


def enters(target: SafeExpType) -> Edge:
    """The filter running an automation when the watched value becomes ``target``."""
    return Edge(target)


# A bool watched value turning true, and false
ENTERED = Edge(True)
LEFT = Edge(False)


@dataclass(frozen=True, slots=True)
class GroupedAutomation:
    """An on_* key for build_grouped_callback_automations()."""

    conf_key: str
    # Reads the value from the parent; read again for args, so a plain read with no side effects
    watched: Callable[[MockObj], Expression] | None = None
    # (last, value) -> condition that updates last, or an Edge
    filter: Callable[[MockObj, Expression], Expression] | Edge | None = None
    # Type of last; defaults to the first arg's type, else bool
    last_type: SafeExpType | None = None
    args: TemplateArgsType = field(default_factory=list)
    # Tested after the filter; may name {parent}
    when: str | ApplyCall | None = None
    # A list other than the builder's
    callback_method: str | None = None

    def __post_init__(self) -> None:
        if (self.filter is not None or self.args) and self.watched is None:
            raise ValueError(f"{self.conf_key}: a filter or args need a watched value")
        if self.filter is None and (
            self.last_type is not None or (self.watched is not None and not self.args)
        ):
            raise ValueError(
                f"{self.conf_key}: a watched value without args, or last_type, needs a filter"
            )
        if len(self.args) > 1:
            raise ValueError(f"{self.conf_key}: only the watched value can be passed")
        # The automation gets a copy; references and raw pointers would alias the parent's value.
        # A view type such as StringRef passes, with the lifetime rule on changed() in automation.h
        if self.args and any(c in str(cg.safe_exp(self.args[0][0])) for c in "&*"):
            raise ValueError(f"{self.conf_key}: the arg type must be a value type")
        # A pointer copy would compare addresses, not the text
        if isinstance(self.filter, Edge) and "*" in str(
            cg.safe_exp(self.last_type or (self.args[0][0] if self.args else cg.bool_))
        ):
            raise ValueError(f"{self.conf_key}: enters needs a value type")
        # Without args or last_type the copy is a bool, which only suits ENTERED and LEFT
        if (
            self.filter is not None
            and not self.args
            and self.last_type is None
            and not (
                isinstance(self.filter, Edge) and isinstance(self.filter.target, bool)
            )
        ):
            raise ValueError(f"{self.conf_key}: this filter needs args or last_type")


@dataclass(slots=True)
class _CallbackGroup:
    """The automations registered on one callback list."""

    statics: list[Statement] = field(default_factory=list)
    # (filter or None, automation function), in run order
    calls: list[tuple[str | None, MockObj]] = field(default_factory=list)
    # (watched value, type) -> (last, was, now) of its edges
    edges: dict[tuple[str, str], tuple[MockObj, MockObj, MockObj]] = field(
        default_factory=dict
    )


def _variable(name: str, type_: SafeExpType) -> MockObj:
    # Unique, so it cannot hide an id the filter names
    var_id = cg.unique_global_id(name, type_)
    var = MockObj(var_id)
    CORE.register_variable(var_id, var)
    return var


def _condition(
    group: _CallbackGroup,
    parent: MockObj,
    entry: GroupedAutomation,
    value: Expression,
) -> str:
    """The test an automation runs behind; edges share one previous value per watched value, stored first."""
    if entry.last_type is not None:
        last_type = cg.safe_exp(entry.last_type)
    else:
        last_type = cg.safe_exp(entry.args[0][0] if entry.args else cg.bool_)
    if not isinstance(entry.filter, Edge):
        last = _variable(f"{parent}_{entry.conf_key}_last", last_type)
        group.statics.append(
            cg.statement(
                VariableDeclarationExpression(last_type, "", last, static=True)
            )
        )
        return str(entry.filter(last, value))
    key = (str(value), str(last_type))
    if (edge := group.edges.get(key)) is None:
        last = _variable(f"{parent}_last", last_type)
        was = _variable(f"{parent}_was", last_type)
        now = _variable(f"{parent}_now", last_type)
        edge = group.edges[key] = (last, was, now)
        group.statics += [
            cg.statement(
                VariableDeclarationExpression(last_type, "", last, static=True)
            ),
            cg.statement(AssignmentExpression(last_type, "", was, last)),
            cg.statement(AssignmentExpression(last_type, "", now, value)),
            cg.statement(AssignmentExpression(None, None, last, now)),
        ]
    last, was, now = edge
    target = entry.filter.target
    if target is True:
        edge_test = BinOpExpression(now, "&&", UnaryOpExpression("!", was))
    elif target is False:
        edge_test = BinOpExpression(UnaryOpExpression("!", now), "&&", was)
    else:
        edge_test = BinOpExpression(now == target, "&&", was != target)
    # Once a publish from inside an earlier automation moved the value, its own call runs the edges
    return str(BinOpExpression(last == now, "&&", edge_test))


def _group_callback(
    parent_id: ID, method: str, group: _CallbackGroup, params: TemplateArgsType
) -> MockObj:
    """A lone unfiltered automation on a void() list as is, else one function taking params running them in order."""
    if not params and len(group.calls) == 1 and group.calls[0][0] is None:
        return group.calls[0][1]
    body = list(group.statics)
    for condition, target in group.calls:
        run = cg.statement(MockObj(target)())
        # No statement builder for if
        body.append(
            run if condition is None else cg.RawStatement(f"if ({condition})\n  {run}")
        )
    return apply_static_function(
        parent_id,
        cg.void,
        _apply_params(params),
        body,
        suffix=method.removeprefix("add_"),
    )


async def build_grouped_callback_automations(
    parent: MockObj,
    config: ConfigType,
    callback_method: str,
    entries: tuple[GroupedAutomation, ...],
    params: TemplateArgsType = (),
) -> None:
    """Register each callback list's automations as one callback, in entry then config order.

    callback_method names the parent's add_*_callback method, whose callback takes ``params``; the automations do not
    get them. An entry's callback_method names another list, which must take a void() callback.
    """
    ref = parent_ref(parent)
    groups: dict[str, _CallbackGroup] = {}
    for entry in entries:
        group = groups.setdefault(
            entry.callback_method or callback_method, _CallbackGroup()
        )
        value = None if entry.watched is None else entry.watched(ref)
        # A copy, as actions take x by reference and may change the parent
        forward = (
            [StaticCastExpression(cg.safe_exp(entry.args[0][0]), value)]
            if entry.args
            else None
        )
        for conf in config.get(entry.conf_key, []):
            target = await build_trigger_callback(
                entry.args, conf, [], forward=forward, when=entry.when, parent=parent
            )
            condition = None
            if entry.filter is not None:
                condition = _condition(group, parent, entry, value)
            group.calls.append((condition, target))
    for method, group in groups.items():
        if group.calls:
            callback = _group_callback(
                config[CONF_ID],
                method,
                group,
                params if method == callback_method else (),
            )
            cg.add(getattr(parent, method)(callback))


@dataclass(frozen=True, slots=True)
class CallbackAutomation:
    """A single callback automation entry for build_callback_automations."""

    conf_key: str
    callback_method: str
    args: TemplateArgsType = field(default_factory=list)
    forwarder: MockObj | MockObjClass | None = None
    params: TemplateArgsType | None = None
    forward: Sequence[str | Expression] | None = None
    when: str | ApplyCall | None = None


async def build_callback_automations(
    parent: MockObj,
    config: ConfigType,
    entries: tuple[CallbackAutomation, ...],
) -> None:
    """Build multiple callback automations from a tuple of entries.

    :param parent: The component object (e.g., button, sensor).
    :param config: The full component config dict.
    :param entries: Tuple of CallbackAutomation entries to process.
    """
    for entry in entries:
        for conf in config.get(entry.conf_key, []):
            await build_callback_automation(
                parent,
                entry.callback_method,
                entry.args,
                conf,
                forwarder=entry.forwarder,
                params=entry.params,
                forward=entry.forward,
                when=entry.when,
            )
