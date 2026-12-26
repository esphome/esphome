import abc
from collections.abc import Callable, Iterable, Sequence
from dataclasses import dataclass, field
import functools
import inspect
import math
import re
from typing import Any

from esphome import lambda_shorthand
from esphome.core import (
    CORE,
    ID,
    LINE_DIRECTIVE_RESET,
    Define,
    EnumValue,
    EsphomeError,
    HexInt,
    Lambda,
    Library,
    TimePeriodMicroseconds,
    TimePeriodMilliseconds,
    TimePeriodMinutes,
    TimePeriodNanoseconds,
    TimePeriodSeconds,
    coroutine_with_priority,
)
from esphome.helpers import (
    cpp_string_escape,
    indent,
    indent_all_but_first_and_last,
    unique_name,
)
from esphome.types import Expression, SafeExpType, TemplateArgsType
from esphome.util import OrderedDict
from esphome.yaml_util import ESPHomeDataBase, fmt_mark


class RawExpression(Expression):
    __slots__ = ("text",)

    def __init__(self, text: str):
        self.text = text

    def __str__(self):
        return self.text


class AssignmentExpression(Expression):
    __slots__ = ("type", "modifier", "name", "rhs")

    def __init__(self, type_, modifier, name, rhs):
        self.type = type_
        self.modifier = modifier
        self.name = name
        self.rhs = safe_exp(rhs)

    def __str__(self):
        if self.type is None:
            return f"{self.name} = {self.rhs}"
        return f"{self.type} {self.modifier}{self.name} = {self.rhs}"


class VariableDeclarationExpression(Expression):
    __slots__ = ("type", "modifier", "name", "static")

    def __init__(
        self, type_: "MockObj", modifier: str, name: ID, *, static: bool = False
    ) -> None:
        self.type = type_
        self.modifier = modifier
        self.name = name
        self.static = static

    def __str__(self) -> str:
        prefix = "static " if self.static else ""
        return f"{prefix}{self.type} {self.modifier}{self.name}"


class ExpressionList(Expression):
    __slots__ = ("args",)

    def __init__(self, *args: SafeExpType | None):
        # Remove every None on end
        args = list(args)
        while args and args[-1] is None:
            args.pop()
        self.args = [safe_exp(arg) for arg in args]

    def __str__(self):
        text = ", ".join(str(x) for x in self.args)
        return indent_all_but_first_and_last(text)

    def __iter__(self):
        return iter(self.args)


class TemplateArguments(Expression):
    __slots__ = ("args",)

    def __init__(self, *args: SafeExpType):
        self.args = ExpressionList(*args)

    def __str__(self):
        return f"<{self.args}>"

    def __iter__(self):
        return iter(self.args)


class CallExpression(Expression):
    __slots__ = ("base", "template_args", "args")

    def __init__(self, base: Expression, *args: SafeExpType):
        self.base = base
        if args and isinstance(args[0], TemplateArguments):
            self.template_args = args[0]
            args = args[1:]
        else:
            self.template_args = None
        self.args = ExpressionList(*args)

    def __str__(self):
        if self.template_args is not None:
            return f"{self.base}{self.template_args}({self.args})"
        return f"{self.base}({self.args})"


class StructInitializer(Expression):
    __slots__ = ("base", "args")

    def __init__(self, base: Expression, *args: tuple[str, SafeExpType | None]):
        self.base = base
        # TODO: args is always a Tuple, is this check required?
        if not isinstance(args, OrderedDict):
            args = OrderedDict(args)
        self.args = OrderedDict()
        for key, value in args.items():
            if value is None:
                continue
            exp = safe_exp(value)
            self.args[key] = exp

    def __str__(self):
        cpp = f"{self.base}{{\n"
        for key, value in self.args.items():
            cpp += f"  .{key} = {value},\n"
        cpp += "}"
        return cpp


class ArrayInitializer(Expression):
    __slots__ = ("multiline", "args")

    def __init__(self, *args: Any, multiline: bool = False):
        self.multiline = multiline
        self.args = []
        for arg in args:
            if arg is None:
                continue
            exp = safe_exp(arg)
            self.args.append(exp)

    def __str__(self):
        if not self.args:
            return "{}"
        if self.multiline:
            cpp = "{\n  "
            cpp += ",\n  ".join(str(arg) for arg in self.args)
            cpp += ",\n}"
        else:
            cpp = f"{{{', '.join(str(arg) for arg in self.args)}}}"
        return cpp


class ParameterExpression(Expression):
    __slots__ = ("type", "id")

    def __init__(self, type_, id_):
        self.type = safe_exp(type_)
        self.id = id_

    def __str__(self):
        return f"{self.type} {self.id}"


class ParameterListExpression(Expression):
    __slots__ = ("parameters",)

    def __init__(self, *parameters: ParameterExpression | tuple[SafeExpType, str]):
        self.parameters = []
        for parameter in parameters:
            if not isinstance(parameter, ParameterExpression):
                parameter = ParameterExpression(*parameter)
            self.parameters.append(parameter)

    def __str__(self):
        return ", ".join(str(x) for x in self.parameters)


class LambdaExpression(Expression):
    __slots__ = ("parts", "parameters", "capture", "return_type", "source")

    def __init__(
        self, parts, parameters, capture: str = "=", return_type=None, source=None
    ):
        self.parts = parts
        if not isinstance(parameters, ParameterListExpression):
            parameters = ParameterListExpression(*parameters)
        self.parameters = parameters
        self.source = source
        self.capture = capture
        self.return_type = safe_exp(return_type) if return_type is not None else None

    def __str__(self):
        # Stateless lambdas (empty capture) implicitly convert to function pointers
        # when assigned to function pointer types - no unary + needed
        cpp = f"[{self.capture}]({self.parameters})"
        if self.return_type is not None:
            cpp += f" -> {self.return_type}"
        cpp += " {\n"
        cpp += "".join(f"{line}\n" for line in self.body_lines)
        cpp += "}"
        return indent_all_but_first_and_last(cpp)

    @property
    def content(self):
        return "".join(str(part) for part in self.parts)

    @property
    def body_lines(self) -> list[str]:
        """The body with its source line mark, as the statements of a function."""
        lines = [self.content]
        if self.source is not None:
            lines.insert(0, self.source.as_line_directive)
        # A #line in the body, the source's or lvgl's own marks, needs the reset after it
        if any("#line " in line for line in lines):
            lines.append(LINE_DIRECTIVE_RESET)
        return lines


# pylint: disable=abstract-method
class Literal(Expression, metaclass=abc.ABCMeta):
    __slots__ = ()


class StringLiteral(Literal):
    __slots__ = ("string",)

    def __init__(self, string: str):
        super().__init__()
        self.string = string

    def __str__(self):
        return cpp_string_escape(self.string)


class LogStringLiteral(Literal):
    """A string literal that uses LOG_STR() macro for flash storage on ESP8266."""

    __slots__ = ("string",)

    def __init__(self, string: str) -> None:
        super().__init__()
        self.string = string

    def __str__(self) -> str:
        return f"LOG_STR({cpp_string_escape(self.string)})"


class FlashStringLiteral(Literal):
    """A string literal wrapped in ESPHOME_F() for PROGMEM storage on ESP8266.

    On ESP8266, ESPHOME_F(s) expands to F(s) which stores the string in flash (PROGMEM).
    On other platforms, ESPHOME_F(s) expands to plain s (no-op).
    """

    __slots__ = ("string",)

    def __init__(self, string: str) -> None:
        super().__init__()
        self.string = string

    def __str__(self) -> str:
        return f"ESPHOME_F({cpp_string_escape(self.string)})"


def progmem_string(value: str) -> Expression:
    """A ``std::string`` argument from a literal that stays in flash on ESP8266."""
    if CORE.is_esp8266:
        return RawExpression(f"progmem_string({FlashStringLiteral(value)})")
    return safe_exp(value)


class IntLiteral(Literal):
    __slots__ = ("i",)

    def __init__(self, i: int):
        super().__init__()
        self.i = i

    def __str__(self):
        if self.i > 4294967295:
            return f"{self.i}ULL"
        if self.i > 2147483647:
            return f"{self.i}UL"
        if self.i < -2147483648:
            return f"{self.i}LL"
        return str(self.i)


class BoolLiteral(Literal):
    __slots__ = ("binary",)

    def __init__(self, binary: bool):
        super().__init__()
        self.binary = binary

    def __str__(self):
        return "true" if self.binary else "false"


class HexIntLiteral(Literal):
    __slots__ = ("i",)

    def __init__(self, i: int):
        super().__init__()
        self.i = HexInt(i)

    def __str__(self):
        return str(self.i)


class FloatLiteral(Literal):
    __slots__ = ("f",)

    def __init__(self, value: float):
        super().__init__()
        self.f = value

    def __str__(self):
        if math.isnan(self.f):
            return "NAN"
        if math.isinf(self.f):
            return "INFINITY" if self.f > 0 else "-INFINITY"
        return f"{self.f}f"


class BinOpExpression(Expression):
    __slots__ = ("op", "lhs", "rhs")

    def __init__(self, lhs: SafeExpType, op: str, rhs: SafeExpType):
        self.lhs = safe_exp(lhs)
        self.op = op
        self.rhs = safe_exp(rhs)

    def __str__(self):
        # Surround with parentheses to ensure generated code has same
        # order as python one
        return f"({self.lhs} {self.op} {self.rhs})"


class UnaryOpExpression(Expression):
    __slots__ = ("op", "exp")

    def __init__(self, op: str, exp: SafeExpType):
        self.op = op
        self.exp = safe_exp(exp)

    def __str__(self):
        return f"({self.op}{self.exp})"


def safe_exp(obj: SafeExpType) -> Expression:
    """Try to convert obj to an expression by automatically converting native python types to
    expressions/literals.
    """
    from esphome.cpp_types import bool_, float_, int32

    if isinstance(obj, Expression):
        return obj
    if isinstance(obj, EnumValue):
        return safe_exp(obj.enum_value)
    if isinstance(obj, bool):
        return BoolLiteral(obj)
    if isinstance(obj, str):
        return StringLiteral(obj)
    if isinstance(obj, HexInt):
        return HexIntLiteral(obj)
    if isinstance(obj, int):
        return IntLiteral(obj)
    if isinstance(obj, float):
        return FloatLiteral(obj)
    if isinstance(obj, TimePeriodNanoseconds):
        return IntLiteral(int(obj.total_nanoseconds))
    if isinstance(obj, TimePeriodMicroseconds):
        return IntLiteral(int(obj.total_microseconds))
    if isinstance(obj, TimePeriodMilliseconds):
        return IntLiteral(int(obj.total_milliseconds))
    if isinstance(obj, TimePeriodSeconds):
        return IntLiteral(int(obj.total_seconds))
    if isinstance(obj, TimePeriodMinutes):
        return IntLiteral(int(obj.total_minutes))
    if isinstance(obj, (tuple, list)):
        return ArrayInitializer(*[safe_exp(o) for o in obj])
    if obj is bool:
        return bool_
    if obj is int:
        return int32
    if obj is float:
        return float_
    if isinstance(obj, ID):
        raise ValueError(
            f"Object {obj} is an ID. Did you forget to register the variable?"
        )
    if inspect.isgenerator(obj):
        raise ValueError(
            f"Object {obj} is a coroutine. Did you forget to await the expression with 'await'?"
        )
    raise ValueError("Object is not an expression", obj)


class Statement(abc.ABC):
    __slots__ = ()

    @abc.abstractmethod
    def __str__(self):
        """
        Convert statement into C++ code
        """


class RawStatement(Statement):
    __slots__ = ("text",)

    def __init__(self, text: str):
        self.text = text

    def __str__(self):
        return self.text


class ExpressionStatement(Statement):
    __slots__ = ("expression",)

    def __init__(self, expression):
        self.expression = safe_exp(expression)

    def __str__(self):
        return f"{self.expression};"


class LineComment(Statement):
    __slots__ = ("value",)

    def __init__(self, value: str):
        self.value = value

    def __str__(self):
        parts = re.sub(r"\\\s*\n", r"<cont>\n", self.value, flags=re.MULTILINE).split(
            "\n"
        )
        parts = [f"// {x}" for x in parts]
        return "\n".join(parts)


class ProgmemAssignmentExpression(AssignmentExpression):
    __slots__ = ("constexpr", "align")

    def __init__(
        self, type_, name, rhs, constexpr: bool = True, align: int | None = None
    ):
        super().__init__(type_, "", name, rhs)
        self.constexpr = constexpr
        self.align = align

    def __str__(self):
        prefix = "" if self.align is None else f"alignas({self.align}) "
        if self.constexpr:
            return f"{prefix}static constexpr {self.type} {self.name}[] PROGMEM = {self.rhs}"
        return f"{prefix}ESPHOME_FLASH_CONSTINIT static {self.type} const {self.name}[] PROGMEM = {self.rhs}"


class StaticConstAssignmentExpression(AssignmentExpression):
    __slots__ = ()

    def __init__(self, type_, name, rhs):
        super().__init__(type_, "", name, rhs)

    def __str__(self):
        return f"static const {self.type} {self.name}[] = {self.rhs}"


def progmem_array(id_, rhs, *, align: int | None = None) -> "MockObj":
    """Emit a ``static constexpr`` PROGMEM array and return a reference to it.

    ``align`` prefixes the declaration with ``alignas(align)``. Without it the array
    only gets its element type's alignment (1 byte for a byte array), so data read
    through a cast, such as a flatbuffer model buffer, needs this to stay aligned.
    """
    rhs = safe_exp(rhs)
    obj = MockObj(id_, ".")
    assignment = ProgmemAssignmentExpression(id_.type, id_, rhs, align=align)
    CORE.add(assignment)
    CORE.register_variable(id_, obj)
    return obj


_CONFIG_ID_NAMES = "config_id_names"


def unique_global_id(name: str, type_: "MockObjClass") -> ID:
    """A declaration ID for a generated global, unique against config ids, variables and reserved names."""
    from esphome.config import iter_ids
    from esphome.config_validation import RESERVED_IDS_SET

    # The config is final during code generation, so its ids are collected once per run.
    if (config_ids := CORE.data.get(_CONFIG_ID_NAMES)) is None:
        config_ids = CORE.data[_CONFIG_ID_NAMES] = {
            str(i) for i, _ in iter_ids(CORE.config)
        }
    unique = unique_name(
        name,
        lambda c: (
            c in config_ids
            or c in RESERVED_IDS_SET
            or c in CORE.loaded_integrations
            or ID(c) in CORE.variables
        ),
    )
    return ID(unique, is_declaration=True, type=type_)


class ExternProgmemAssignmentExpression(ProgmemAssignmentExpression):
    __slots__ = ()

    def __str__(self):
        return f"const {self.type} {self.name}[] PROGMEM = {self.rhs}"


def extern_progmem_array(
    qualified_name: str, type_: "MockObjClass", rhs: SafeExpType
) -> "MockObj":
    """Emit an externally linked PROGMEM table that a component declares extern and reads itself."""
    CORE.add_global(
        ExternProgmemAssignmentExpression(type_, qualified_name, safe_exp(rhs))
    )
    return MockObj(qualified_name, ".")


class ExternTableDefinitionExpression(Expression):
    __slots__ = ("name", "rhs", "constinit")

    def __init__(self, name: str, rhs: Expression, constinit: bool) -> None:
        self.name = name
        self.rhs = rhs
        self.constinit = constinit

    def __str__(self) -> str:
        prefix = "ESPHOME_FLASH_CONSTINIT " if self.constinit else ""
        return f"{prefix}decltype({self.name}) {self.name} PROGMEM = {self.rhs}"


def _check_static_pointers(args: Iterable[SafeExpType]) -> None:
    # Lazy: esphome.cpp_types imports this module
    from esphome.cpp_types import nullptr

    for arg in args:
        # A null pointer is a constant initializer too
        if (
            isinstance(arg, MockObj)
            and arg is not nullptr
            and not is_static_pointer(arg)
        ):
            raise EsphomeError(
                f"'{arg}' must be created with cg.new_Pvariable so its address is known "
                "at compile time"
            )


@functools.lru_cache(maxsize=16)
def _lex_define_flags(flags: tuple[str, ...]) -> tuple[tuple[str, str], ...]:
    """(name, value) of each -D flag; cached so a malformed flag warns once, not once per table."""
    # Lazy: esphome.platformio imports codegen
    from esphome.platformio.library import lex_build_flags

    return tuple(
        (name, value)
        for flag in lex_build_flags(list(flags), "build_flags")
        if flag.startswith("-D")
        for name, _, value in (flag[2:].partition("="),)
    )


def _define_flags() -> tuple[tuple[str, str], ...]:
    return _lex_define_flags(tuple(sorted(CORE.build_flags)))


def defined_values() -> dict[str, set[str]]:
    """Every value each define has so far, from add_define and from -D build flags."""
    values: dict[str, set[str]] = {}
    for define in CORE.defines:
        values.setdefault(define.name, set()).add(str(define.value))
    for name, value in _define_flags():
        values.setdefault(name, set()).add(value)
    return values


def add_count_define(name: str, value: int, *, reason: str) -> None:
    """``add_define(name, value)`` for a count codegen sizes, failing with ``reason`` if
    ``name`` is already defined as anything else by add_define or a -D build flag."""
    defined = {str(define.value) for define in CORE.defines if define.name == name}
    defined.update(
        flag_value for flag_name, flag_value in _define_flags() if flag_name == name
    )
    if others := sorted(defined - {str(value)}):
        raise EsphomeError(
            f"{name} is defined as {', '.join(others)} elsewhere, but codegen sizes it as "
            f"{value}. Remove that define; {reason}."
        )
    add_define(name, value)


def extern_progmem_table(
    qualified_name: str,
    items: Sequence[SafeExpType],
    *,
    count_define: str,
    reason: str,
    std_array: bool = False,
) -> "MockObj":
    """Define a PROGMEM table declared extern and sized by ``count_define``; see extern_progmem_array.

    Sets ``count_define`` to ``len(items)`` with add_count_define and static_asserts it. Without
    ``std_array`` the declaration is an unsized pointer array, given a nullptr when empty.
    ``std_array`` is for ``extern const std::array<T, COUNT>``: the table is ESPHOME_FLASH_CONSTINIT
    and goes after the user includes, so it follows the shared PROGMEM strings it may point to.
    """
    from esphome.cpp_types import nullptr

    add_count_define(count_define, len(items), reason=reason)
    rhs = ArrayInitializer(*items)
    if std_array:
        rhs = ArrayInitializer(rhs)
    elif not items:
        # Never read, but an unsized array needs an element
        rhs = ArrayInitializer(nullptr)
    add_to = add_global_after_includes if std_array else add_global
    add_to(ExternTableDefinitionExpression(qualified_name, rhs, std_array))
    # Also catches a count defined after the check above
    add_to(
        CallExpression(
            RawExpression("static_assert"),
            # Raw, not BinOpExpression, which would wrap the comparison in parentheses
            RawExpression(f"{count_define} == {len(items)}"),
            StringLiteral(f"{count_define} must match {qualified_name}"),
        )
    )
    return MockObj(qualified_name, ".")


def shared_progmem_array(
    name: str,
    type_: "MockObjClass",
    rhs: SafeExpType,
    *,
    share: bool = True,
    constexpr: bool = True,
) -> "MockObj":
    """Emit a global PROGMEM array once per distinct type and contents; later calls reuse it.

    The array is ``static constexpr`` by default, so elements must be constant expressions and
    lambdas must be captureless. Its name is made unique against every config id and variable.
    ``share=False`` always emits a new array, e.g. for lambdas that may keep static state.
    ``constexpr=False`` is for tables of generated object pointers: each top level variable
    element must pass ``is_static_pointer`` or ``EsphomeError`` is raised.
    """
    arrays: dict[str, MockObj] = CORE.data.setdefault("shared_progmem_array", {})
    rhs = safe_exp(rhs)
    if not constexpr and isinstance(rhs, ArrayInitializer):
        _check_static_pointers(rhs.args)
    key = f"{type_} {rhs} {constexpr}"
    if share and (array := arrays.get(key)) is not None:
        return array
    id_ = unique_global_id(name, type_)
    # After the user includes, so a lambda in the table can use what their headers declare.
    CORE.add_global_after_includes(
        ProgmemAssignmentExpression(type_, id_, rhs, constexpr)
    )
    array = MockObj(id_, ".")
    CORE.register_variable(id_, array)
    if share:
        arrays[key] = array
    return array


def shared_progmem_string(value: str) -> Expression:
    """Return a string that stays in flash: one shared PROGMEM array per text on ESP8266.

    Other platforms keep string literals in flash already, so they get the plain literal.
    """
    from esphome.cpp_types import char

    text = StringLiteral(value)
    if CORE.is_esp8266:
        return shared_progmem_array("progmem_str", char, text)
    return text


def register_indexed_string(
    value: str,
    table: dict[str, int],
    max_count: int,
    name: str,
    *,
    max_len: int | None = None,
    overflow: Callable[[str], int] | None = None,
) -> int:
    """Return ``value``'s 1-based index in ``table``, adding it if new; 0 for an empty value.

    A full table raises ``ValueError`` unless ``overflow`` handles it and returns the index to use.
    """
    if not value:
        return 0
    if max_len is not None and (byte_len := len(value.encode("utf-8"))) > max_len:
        raise ValueError(
            f"{name.replace('_', ' ').capitalize()} string too long ({byte_len} bytes, "
            f"max {max_len}): '{value}'"
        )
    if (idx := table.get(value)) is not None:
        return idx
    idx = len(table) + 1
    if idx > max_count:
        if overflow is not None:
            return overflow(value)
        raise ValueError(
            f"Too many unique {name} values (max {max_count}), got {idx}: '{value}'"
        )
    table[value] = idx
    return idx


def progmem_lookup_table(
    table_var: str,
    lookup_fn: str,
    strings: dict[str, int],
    *,
    return_type: str = "const char *",
    fallback: str | None = None,
    progmem_strings: bool = False,
) -> str:
    """C++ for a PROGMEM table of ``strings`` by 1-based index and its ``lookup_fn(uint8_t)``.

    ``progmem_strings`` puts each string in its own PROGMEM array, so the text is in flash on
    ESP8266 too. Index 0 or past the end returns ``fallback`` (an empty string by default).
    Any return type other than ``const char *`` is reached with a ``reinterpret_cast``.
    """
    if not strings:
        return ""
    texts = [s for s, _ in sorted(strings.items(), key=lambda x: x[1])]
    count = len(texts)
    lines: list[str] = []
    if progmem_strings:
        names = [f"{table_var}_STR_{i}" for i in range(count)]
        lines.extend(
            f"static const char {n}[] PROGMEM = {cpp_string_escape(s)};"
            for n, s in zip(names, texts, strict=True)
        )
        entries = ", ".join(names)
        if fallback is None:
            # Callers may strncpy_P the result on ESP8266, so the empty string is PROGMEM too
            fallback = f"{table_var}_EMPTY"
            lines.append(f'static const char {fallback}[] PROGMEM = "";')
    else:
        entries = ", ".join(cpp_string_escape(s) for s in texts)
    if fallback is None:
        fallback = '""'
    lines.append(f"static const char *const {table_var}[] PROGMEM = {{{entries}}};")
    lines.append(f"{return_type}{lookup_fn}(uint8_t index) {{")
    # A uint8_t index cannot pass a full 255-entry table
    cond = "index == 0" if count >= 255 else f"index == 0 || index > {count}"
    lines.append(f"  if ({cond}) return {fallback};")
    read = f"progmem_read_ptr(&{table_var}[index - 1])"
    if return_type == "const char *":
        lines.append(f"  return {read};")
    else:
        lines.append(f"  return reinterpret_cast<{return_type}>(")
        lines.append(f"    {read});")
    lines.append("}")
    return "\n".join(lines) + "\n"


def _check_buffer_owner(owner: ID) -> None:
    if not isinstance(owner, ID) or owner.type is None:
        raise EsphomeError(f"Buffer owner '{owner}' must be the owning component's ID")


def _owned_static_name(owner: ID, suffix: str, type_: "MockObjClass") -> tuple[ID, str]:
    _check_buffer_owner(owner)
    base = unique_global_id(f"{owner.id}_{suffix}", type_)
    return base, _pstorage_name(owner.type, base)


def _psram_enabled() -> bool:
    # Same condition as the USE_PSRAM define: psram is configured and not disabled
    return not CORE.config.get("psram", {"disabled": True}).get("disabled")


def word_only_heap_used(*, psram: bool = False) -> bool:
    """Whether ``word_only_buffer(..., psram=psram)`` allocates from the word-only heap."""
    if psram and _psram_enabled():
        return False
    if not CORE.is_esp32:
        return False
    from esphome.components.esp32 import VARIANT_ESP32, get_esp32_variant

    return get_esp32_variant() == VARIANT_ESP32


def word_only_buffer(owner: ID, words: int, *, psram: bool = False) -> "MockObj":
    """A ``uint32_t`` buffer of ``words`` words that is only ever accessed a whole word at a time.

    On the original ESP32 it is ``esphome::word_only_alloc<uint32_t>(words)``, which takes the 32-bit-only
    IRAM heap when it has room and internal DRAM otherwise; it is nullptr if both are full, which callers
    must check. It counts as ``word_only_reserve()`` once, so emit the returned expression once (pass it to one
    setter): every copy in the generated code allocates again. Elsewhere, or for a PSRAM buffer, it is
    ``static_buffer(owner, uint32_t, words, psram=psram)``. ``words`` is an int, worked out in Python, so the
    memory it takes can be counted.
    """
    _check_buffer_owner(owner)
    if not isinstance(words, int):
        raise TypeError(
            f"word_only_buffer() takes the size in words as an int, got {words!r}"
        )
    # Checked before the path is chosen, so every target rejects it the same way
    if words < 1:
        raise ValueError(f"word_only_buffer() needs at least one word, got {words}")
    uint32 = MockObj("uint32_t", "::")
    if word_only_heap_used(psram=psram):
        word_only_reserve(words * 4, psram=psram)
        # Qualified: generated IDs share the global namespace
        return MockObj("esphome::word_only_alloc", "::").template(uint32)(words)
    return static_buffer(owner, uint32, words, psram=psram)


def _word_only_features_apply(nbytes: int, count: int, psram: bool) -> bool:
    # Checked on every platform, so a bad size fails at codegen, not after the link
    for name, value in (("nbytes", nbytes), ("count", count)):
        if not isinstance(value, int) or isinstance(value, bool) or value < 0:
            raise TypeError(f"{name} must be a non-negative int, got {value!r}")
    return CORE.using_toolchain_esp_idf and word_only_heap_used(psram=psram)


def word_only_feature(
    define: str, nbytes: int, *, count: int = 1, psram: bool = False
) -> None:
    """Set ``define`` only when the IRAM left after the code holds ``count`` more ``word_only_alloc()`` blocks of
    ``nbytes`` bytes each, after every ``word_only_reserve()`` and the features requested before it.

    Native ESP-IDF builds on the original ESP32 only (not with ``psram=True`` when PSRAM is on), and always on in
    testing mode there; never set elsewhere. The build decides from the linked firmware and rebuilds once if the
    answer changed. Repeated calls for one define add up. C++ includes ``esphome/core/word_only_features.h``.

    The code and data ``define`` gates must not change the linked IRAM use (no ``IRAM_ATTR`` code, no static IRAM
    data): the decision is measured with the previous answer compiled in. A rebuild that breaks this only warns.
    """
    # The define goes through the generated header and is read back from it
    if not isinstance(define, str) or not re.fullmatch(
        r"[A-Za-z_][A-Za-z0-9_]*", define
    ):
        raise TypeError(f"define must be a C identifier, got {define!r}")
    from esphome import word_only_features

    if not _word_only_features_apply(nbytes, count, psram):
        if CORE.using_toolchain_esp_idf and word_only_heap_used():
            # Left out only for PSRAM: the define must stay off, whatever other requests for it say
            word_only_features.exclude(define)
        return
    word_only_features.add_feature(define, nbytes, count)


def word_only_reserve(nbytes: int, *, count: int = 1, psram: bool = False) -> None:
    """Count ``count`` ``word_only_alloc()`` blocks of ``nbytes`` bytes each that are always allocated; they come
    ahead of every ``word_only_feature()``. ``word_only_buffer()`` does this itself.
    """
    if not _word_only_features_apply(nbytes, count, psram):
        return
    from esphome import word_only_features

    word_only_features.add_reserved(nbytes, count)


def static_buffer(
    owner: ID,
    type_: "MockObjClass",
    size: "int | str | Expression",
    *,
    psram: bool = False,
    align: int | None = None,
) -> "MockObj":
    """Emit a zeroed file-scope ``static type_ <component>__<owner>_buffer__pstorage[size];``.

    Named like placement new storage, so ``esphome analyze-memory`` counts it under the owner.
    ``size`` may be a C++ constant expression. With ``psram=True`` a build with PSRAM enabled
    gets a ``psram_buffer<type_>(size)`` call instead, which allocates each time it is
    evaluated, so pass the result once; it is nullptr if the allocation fails.
    ``align`` prefixes the declaration with ``alignas(align)``.
    """
    if psram and align is not None and align > 4:
        raise EsphomeError(
            "A PSRAM buffer can only be aligned to 4 bytes, the heap alignment"
        )
    base, name = _owned_static_name(owner, "buffer", type_)
    if psram and _psram_enabled():
        return MockObj(f"psram_buffer<{type_}>({size})", ".")
    prefix = "" if align is None else f"alignas({align}) "
    CORE.add_global(RawStatement(f"{prefix}static {type_} {name}[{size}];"))
    buffer = MockObj(name, ".")
    CORE.register_variable(base, buffer)
    return buffer


def static_storage(
    owner: ID, type_: "MockObjClass", count: "int | str | Expression"
) -> "MockObj":
    """Emit raw aligned file-scope storage for ``count`` ``type_`` objects and return a ``std::span<type_>``.

    For ``StaticFixedVector::init()``, which constructs the elements in place and never frees it.
    """
    if isinstance(count, int) and count == 0:
        return MockObj(f"std::span<{type_}>()", ".")
    base, name = _owned_static_name(owner, "storage", type_)
    CORE.add_global(
        RawStatement(
            f"alignas({type_}) static unsigned char {name}[sizeof({type_}) * ({count})];"
        )
    )
    storage = MockObj(
        f"std::span<{type_}>(reinterpret_cast<{type_} *>({name}), {count})", "."
    )
    CORE.register_variable(base, storage)
    return storage


def static_const_array(id_, rhs) -> "MockObj":
    rhs = safe_exp(rhs)
    obj = MockObj(id_, ".")
    assignment = StaticConstAssignmentExpression(id_.type, id_, rhs)
    CORE.add(assignment)
    CORE.register_variable(id_, obj)
    return obj


def statement(expression: Expression | Statement) -> Statement:
    """Convert expression into a statement unless is already a statement."""
    if isinstance(expression, Statement):
        return expression
    return ExpressionStatement(expression)


def literal(name: str) -> "MockObj":
    """Create a literal name that will appear in the generated code
    not surrounded by quotes.

    :param name: The name of the literal.
    :return: The literal as a MockObj.
    """
    return MockObj(name, "")


def variable(
    id_: ID, rhs: SafeExpType, type_: "MockObj" = None, register=True
) -> "MockObj":
    """Declare a new variable, not pointer type, in the code generation.

    :param id_: The ID used to declare the variable.
    :param rhs: The expression to place on the right hand side of the assignment.
    :param type_: Manually define a type for the variable, only use this when it's not possible
      to do so during config validation phase (for example because of template arguments).
    :param register: If true register the variable with the core

    :return: The new variable as a MockObj.
    """
    assert isinstance(id_, ID)
    rhs = safe_exp(rhs)
    obj = MockObj(id_, ".")
    if type_ is not None:
        id_.type = type_
    assignment = AssignmentExpression(id_.type, "", id_, rhs)
    CORE.add(assignment)
    if register:
        CORE.register_variable(id_, obj)
    return obj


def with_local_variable(id_: ID, rhs: SafeExpType, callback: Callable, *args) -> None:
    """Declare a new variable, not pointer type, in the code generation, within a scoped block
    The variable is only usable within the callback
    The callback cannot be async.

    :param id_: The ID used to declare the variable.
    :param rhs: The expression to place on the right hand side of the assignment.
    :param callback: The function to invoke that will receive the temporary variable
    :param args: args to pass to the callback in addition to the temporary variable

    """

    # throw if the callback is async:
    assert not inspect.iscoroutinefunction(callback), (
        "with_local_variable() callback cannot be async!"
    )

    CORE.add(RawStatement("{"))  # output opening curly brace
    obj = variable(id_, rhs, None, True)
    # invoke user-provided callback to generate code with this local variable
    callback(obj, *args)
    CORE.add(RawStatement("}"))  # output closing curly brace


def new_variable(
    id_: ID, rhs: SafeExpType, type_: "MockObj" = None, *, static: bool = True
) -> "MockObj":
    """Declare and define a new variable, not pointer type, in the code generation.

    :param id_: The ID used to declare the variable.
    :param rhs: The expression to place on the right hand side of the assignment.
    :param type_: Manually define a type for the variable, only use this when it's not possible
      to do so during config validation phase (for example because of template arguments).
    :param static: If True (default), declare with static storage class for optimization.
      Set to False when the variable must have external linkage (e.g., to match library declarations).

    :return: The new variable as a MockObj.
    """
    assert isinstance(id_, ID)
    rhs = safe_exp(rhs)
    obj = MockObj(id_, ".")
    if type_ is not None:
        id_.type = type_
    decl = VariableDeclarationExpression(id_.type, "", id_, static=static)
    CORE.add_global(decl)
    assignment = AssignmentExpression(None, "", id_, rhs)
    CORE.add(assignment)
    CORE.register_variable(id_, obj)
    return obj


def _pstorage_name(type_: Any, name: Any) -> str:
    """``<component>__<name>__pstorage``, the static storage name ``esphome analyze-memory`` attributes."""
    return f"{_extract_component_ns(str(type_))}__{name}__pstorage"


def _extract_component_ns(type_str: str) -> str:
    """Extract the component namespace from a fully-qualified C++ type string.

    Strips leading ``esphome::`` and template arguments, then returns
    the first namespace segment.  Falls back to ``"esphome"`` when the
    type has no namespace qualifier (after stripping templates).

    Examples::

        esphome::dsmr::Dsmr                                        -> dsmr
        esphome::logger::Logger                                     -> logger
        esphome::Automation<std::optional<bool>, std::optional<bool>> -> esphome
        Logger                                                      -> esphome
    """
    bare = type_str.removeprefix("esphome::")
    # Strip template arguments before namespace extraction to avoid
    # matching :: inside template params (e.g. Automation<std::optional<bool>>)
    bare_no_template = bare.split("<", maxsplit=1)[0]
    if "::" in bare_no_template:
        return bare_no_template.split("::", maxsplit=1)[0].rstrip("_")
    return "esphome"


def Pvariable(id_: ID, rhs: SafeExpType, type_: "MockObj" = None) -> "MockObj":
    """Declare a new pointer variable in the code generation.

    :param id_: The ID used to declare the variable.
    :param rhs: The expression to place on the right hand side of the assignment.
    :param type_: Manually define a type for the variable, only use this when it's not possible
      to do so during config validation phase (for example because of template arguments).

    :return: The new variable as a MockObj.
    """
    rhs = safe_exp(rhs)
    obj = MockObj(id_, "->")
    if type_ is not None:
        id_.type = type_

    _emit_pvariable(id_, rhs, CORE.add_global, CORE.add)
    CORE.register_variable(id_, obj)
    return obj


def _emit_pvariable(
    id_: ID,
    rhs: SafeExpType,
    add_global_: Callable[[Expression | Statement], object],
    add_: Callable[[Expression | Statement], object],
) -> None:
    """Emit the storage, declaration and construction of the pointer variable ``id_``."""
    if isinstance(rhs, MockObj) and rhs.is_new_expr:
        # For 'new' allocations, use placement new into static storage
        # to avoid heap fragmentation on embedded devices.
        #
        # Storage must be sized and aligned for the actual instantiated class,
        # which may be a subclass of id_.type (e.g. `cv.declare_id(BaseClass)`
        # combined with `SubClass.new()` — used by ili9xxx, waveshare_epaper,
        # etc. to select a model-specific constructor). Using id_.type would
        # run the base-class default constructor instead, silently losing any
        # subclass initialization. Template args live on the CallExpression
        # and are re-emitted below.
        call_expr = rhs.base
        assert isinstance(call_expr, CallExpression), (
            f"Expected CallExpression for placement new, got {type(call_expr)}"
        )
        actual_type = rhs.new_type if rhs.new_type is not None else id_.type
        if call_expr.template_args is not None:
            actual_type = f"{actual_type}{call_expr.template_args}"
        pointer_type = id_.type
        storage_name = _pstorage_name(actual_type, id_.id)

        address = f"reinterpret_cast<{pointer_type} *>({storage_name})"
        # Declare aligned byte array for the object storage
        add_global_(
            RawStatement(
                f"alignas({actual_type}) static unsigned char {storage_name}[sizeof({actual_type})];"
            )
        )
        # Pointer declaration uses id_.type to preserve the declared base-class
        # pointer type for downstream callers (polymorphism through base ptr).
        add_global_(
            AssignmentExpression(
                f"static {pointer_type}",
                "*const ",
                id_,
                MockObj(address),
            )
        )
        placement_new = CallExpression(f"new({id_.id}) {actual_type}", *call_expr.args)
        add_(ExpressionStatement(placement_new))
        CORE.data.setdefault(_STATIC_POINTER_IDS, set()).add(id_.id)
        CORE.data.setdefault(_STATIC_POINTER_ADDRESSES, {})[id_.id] = address
    else:
        decl = VariableDeclarationExpression(id_.type, "*", id_, static=True)
        add_global_(decl)
        add_(AssignmentExpression(None, None, id_, rhs))
        if (address := static_pointer_address(rhs)) is not None:
            CORE.data[_STATIC_POINTER_ADDRESSES][id_.id] = address


class _StatementSlot(Statement):
    """A place for statements that are added later."""

    __slots__ = ("statements",)

    def __init__(self) -> None:
        self.statements: list[Statement] = []

    def add(self, expression: Expression | Statement) -> None:
        self.statements.append(statement(expression))

    def __str__(self) -> str:
        return "\n".join(str(item).rstrip() for item in self.statements)


class LatePvariable:
    """A pointer variable registered now, so other code can refer to ``var``, and created by
    ``define()`` in the place it was declared, once its class is known."""

    def __init__(self, id_: ID) -> None:
        self.id = id_
        self.var = MockObj(id_, "->")
        # Global declarations that must come before the variable can be added here
        self.global_slot = _StatementSlot()
        self._main_slot = _StatementSlot()
        CORE.add_global(self.global_slot)
        CORE.add(self._main_slot)
        CORE.register_variable(id_, self.var)
        # define() always places it in static storage; until then it has no address
        CORE.data.setdefault(_STATIC_POINTER_IDS, set()).add(id_.id)
        CORE.add_job(_require_late_defined, self)

    def define(self, type_: "MockObjClass", *args: SafeExpType) -> None:
        """Create the variable as ``type_`` with the constructor arguments ``args``."""
        if static_pointer_address(self.var) is not None:
            raise EsphomeError(f"{self.id} was already defined")
        self.id.type = type_
        _emit_pvariable(
            self.id, type_.new(*args), self.global_slot.add, self._main_slot.add
        )


# Below every finite priority, so the job runs only once every other job,
# including FINAL ones and to_code tasks pushed down by waiting, is done.
AFTER_ALL_JOBS = float("-inf")


@coroutine_with_priority(AFTER_ALL_JOBS)
async def _require_late_defined(late: LatePvariable) -> None:
    if static_pointer_address(late.var) is None:
        raise no_static_address_error(late.var)


def no_static_address_error(var: SafeExpType) -> EsphomeError:
    """The error for a variable whose static address is still unknown when it is emitted."""
    return EsphomeError(
        f"{var} has no static address: it was declared with LatePvariable but never defined"
    )


_STATIC_POINTER_IDS = "static_pointer_ids"
_STATIC_POINTER_ADDRESSES = "static_pointer_addresses"


def is_static_pointer(obj: SafeExpType) -> bool:
    """True if ``obj`` is a Pvariable whose object was placement constructed in static storage.

    Its pointer is then an address known at compile time and may appear in a ``constexpr=False``
    PROGMEM table; a pointer assigned in ``setup()`` may not.
    """
    return isinstance(obj, MockObj) and str(obj.base) in CORE.data.get(
        _STATIC_POINTER_IDS, ()
    )


def static_pointer_address(obj: SafeExpType) -> str | None:
    """Constant address expression of a static Pvariable or an alias of one, else None."""
    if not isinstance(obj, MockObj):
        return None
    return CORE.data.get(_STATIC_POINTER_ADDRESSES, {}).get(str(obj.base))


def require_static_address(var: SafeExpType, what: str) -> str:
    """``static_pointer_address`` of ``var``; ``what`` ends the error raised when it has none."""
    if (address := static_pointer_address(var)) is None:
        raise EsphomeError(f"{var} must be created with cg.new_Pvariable {what}")
    return address


def new_Pvariable(id_: ID, *args: SafeExpType) -> "MockObj":
    """Declare a new pointer variable in the code generation by calling it's constructor
    with the given arguments.

    :param id_: The ID used to declare the variable (also specifies the type).
    :param args: The values to pass to the constructor.

    :return: The new variable as a MockObj.
    """
    if args and isinstance(args[0], TemplateArguments):
        id_ = id_.copy()
        id_.type = id_.type.template(args[0])
        args = args[1:]
    rhs = id_.type.new(*args)
    return Pvariable(id_, rhs)


def _function_signature(
    name: str, return_type: SafeExpType, parameters: TemplateArgsType
) -> str:
    return f"{safe_exp(return_type)} {name}({ParameterListExpression(*parameters)})"


def _add_function_body(signature: str, body: list[str | Statement]) -> None:
    lines = indent("\n".join(map(str, body)))
    add_global_after_includes(RawStatement(f"{signature} {{\n{lines}\n}}"))


def define_function(
    name: str,
    return_type: SafeExpType,
    parameters: TemplateArgsType,
    body: list[str | Statement],
) -> None:
    """Define the declared function ``name`` after the user includes, where every id is in scope.

    A name in a namespace (``my_ns::publish``) must match a header's declaration or the build fails.
    """
    _add_function_body(_function_signature(name, return_type, parameters), body)


def declare_static_function(
    name: str,
    return_type: SafeExpType,
    parameters: TemplateArgsType,
    add_global_: Callable[[Statement], object] | None = None,
) -> Callable[[list[str | Statement]], RawExpression]:
    """Declare ``static <return_type> <name>(parameters)`` now; return the function that emits the body later.

    The body goes after the user includes, where every id is in scope.
    """
    signature = f"static {_function_signature(name, return_type, parameters)}"
    (add_global_ or add_global)(RawStatement(f"{signature};"))

    def define(body: list[str | Statement]) -> RawExpression:
        _add_function_body(signature, body)
        return RawExpression(name)

    return define


def static_function(
    name: str,
    return_type: SafeExpType,
    parameters: TemplateArgsType,
    body: list[str | Statement],
    add_global_: Callable[[Statement], object] | None = None,
) -> RawExpression:
    """Emit ``static <return_type> <name>(parameters) { body }`` at global scope and return an
    expression naming it, for use as a template argument or a function pointer.

    The declaration goes with the other globals, or to ``add_global_`` (e.g. a ``LatePvariable``'s
    place), so a template argument can name the function at once; the body goes after the user
    includes, where every id and everything those headers declare is in scope.
    """
    return declare_static_function(name, return_type, parameters, add_global_)(body)


@dataclass
class SharedStaticFunctions:
    """Functions emitted by ``shared_static_function``, by signature and body."""

    functions: dict[tuple[str, str, str], RawExpression] = field(default_factory=dict)


def shared_static_function(
    name: str,
    return_type: SafeExpType,
    parameters: TemplateArgsType,
    body: list[str | Statement],
    *,
    share: bool = True,
) -> RawExpression:
    """Emit ``static_function`` once per signature and body, so templates on it (``ApplyAction<fn>``) fold too.

    ``share=False`` always emits a new function, for user lambda code that may keep ``static`` state.
    """
    if not share:
        return new_static_function(name, return_type, parameters, body)
    data: SharedStaticFunctions = CORE.data.setdefault(
        "shared_static_function", SharedStaticFunctions()
    )
    key = (
        str(safe_exp(return_type)),
        str(ParameterListExpression(*parameters)),
        "\n".join(map(str, body)),
    )
    if (fn := data.functions.get(key)) is None:
        fn = data.functions[key] = new_static_function(
            name, return_type, parameters, body
        )
    return fn


def new_static_function(
    name: str,
    return_type: SafeExpType,
    parameters: TemplateArgsType,
    body: list[str | Statement],
    add_global_: Callable[[Statement], object] | None = None,
) -> RawExpression:
    """``static_function`` under a name made unique against every registered id."""
    id_ = unique_global_id(name, None)
    fn = static_function(id_.id, return_type, parameters, body, add_global_)
    CORE.register_variable(id_, fn)
    return fn


def add(expression: Expression | Statement, prepend: bool = False):
    """Add an expression to the codegen section.

    After this is called, the given given expression will
    show up in the setup() function after this has been called.
    """
    CORE.add(expression, prepend)


def add_global(expression: SafeExpType | Statement, prepend: bool = False):
    """Add an expression to the codegen global storage (above setup())."""
    CORE.add_global(expression, prepend)


def add_global_after_includes(expression: SafeExpType | Statement):
    """Add a global after the user's ``includes:`` headers, for generated code whose
    lambdas may use what those headers declare.
    """
    CORE.add_global_after_includes(expression)


def add_library(name: str, version: str | None, repository: str | None = None):
    """Add a library to the codegen library storage.

    :param name: The name of the library (for example 'AsyncTCP')
    :param version: The version of the library, may be None.
    :param repository: The repository for the library
    """
    CORE.add_library(Library(name, version, repository))


def add_build_flag(build_flag: str):
    """Add a global build flag to the compiler flags."""
    CORE.add_build_flag(build_flag)


def add_cmake_arg(name: str, value: str) -> None:
    """Add a CMake arg for CMake-based toolchains; see ``EsphomeCore.add_cmake_arg``."""
    CORE.add_cmake_arg(name, value)


def add_cxx_build_flag(build_flag: str) -> None:
    """Add a global build flag that applies to C++ compiles only.

    Use for flags GCC rejects or warns about when passed on C compiles
    (e.g. ``-Wno-volatile``).
    """
    CORE.add_cxx_build_flag(build_flag)


def add_build_unflag(build_unflag: str) -> None:
    """Add a global build unflag to the compiler flags."""
    CORE.add_build_unflag(build_unflag)


def set_cpp_standard(standard: str) -> None:
    """Set the C++ language standard for the build (e.g. ``gnu++20``)."""
    CORE.cpp_standard = standard


def add_define(name: str, value: SafeExpType = None):
    """Add a global define to the auto-generated defines.h file.

    Optionally define a value to set this define to.
    """
    if value is None:
        CORE.add_define(Define(name))
    else:
        CORE.add_define(Define(name, safe_exp(value)))


def add_platformio_option(key: str, value: str | list[str]):
    CORE.add_platformio_option(key, value)


async def get_variable(id_: ID) -> "MockObj":
    """
    Wait for the given ID to be defined in the code generation and
    return it as a MockObj.

    This is a coroutine, you need to await it with an 'await' expression!

    :param id_: The ID to retrieve
    :return: The variable as a MockObj.
    """
    return await CORE.get_variable(id_)


async def get_variable_with_full_id(id_: ID) -> tuple[ID, "MockObj"]:
    """
    Wait for the given ID to be defined in the code generation and
    return it as a MockObj.

    This is a coroutine, you need to await it with an 'await' expression!

    :param id_: The ID to retrieve
    :return: The variable as a MockObj.
    """
    return await CORE.get_variable_with_full_id(id_)


def _lambda_location(value: Lambda) -> str:
    """`' at <file> <line>:<col>'`, or `''` if `value` has no YAML location."""
    if isinstance(value, ESPHomeDataBase) and value.esp_range is not None:
        return f" at {fmt_mark(value.esp_range.start_mark)}"
    return ""


def _check_argument_shorthand(
    value: Lambda, parameters: TemplateArgsType, return_type: SafeExpType
) -> None:
    """Check an `argument:` shorthand name against the parameters available here."""
    name = value.argument_name
    if name is None:
        return
    location = _lambda_location(value)
    match = next((t for t, pname in parameters if pname == name), None)
    if match is None:
        available = ", ".join(f"'{pname}'" for _, pname in parameters)
        raise EsphomeError(
            f"'argument: {name}' does not match any available parameter "
            f"({available or 'none available here'}){location}."
        )
    if return_type is None:
        # Without a return type a mismatch is left to the C++ compiler
        return
    param_kind = lambda_shorthand.arg_kind(match)
    return_kind = lambda_shorthand.arg_kind(return_type)
    if (
        param_kind is not None
        and return_kind is not None
        and not lambda_shorthand.kinds_compatible(param_kind, return_kind)
    ):
        raise EsphomeError(
            f"'argument: {name}' has type '{match}', which is not compatible with the "
            f"expected type '{return_type}'{location}."
        )


def _check_entity_state_shorthand(
    value: Lambda, id: ID, full_id: ID | None, return_type: SafeExpType
) -> None:
    """Check that an `entity_state:` id's state kind suits the field's return type,
    e.g. reject a `TextSensor` (string state) feeding a float field.

    The id pass only checks that the id has some `.state`; the field's C++ return
    type, needed to compare kinds, is only known here.
    """
    if not isinstance(id.type, tuple) or full_id is None or return_type is None:
        return
    if not isinstance(full_id.type, MockObjClass):
        return
    entity_kind = next(
        (
            kind
            for entity_type, kind in lambda_shorthand.state_bearing_types()
            if full_id.type.inherits_from(entity_type)
        ),
        None,
    )
    if entity_kind is None:
        return
    return_kind = lambda_shorthand.arg_kind(return_type)
    if return_kind is not None and not lambda_shorthand.kinds_compatible(
        entity_kind, return_kind
    ):
        raise EsphomeError(
            f"'entity_state: {id.id}' resolves to type '{full_id.type}', whose state "
            f"is not compatible with the expected type '{return_type}'"
            f"{_lambda_location(value)}."
        )


async def process_lambda(
    value: Lambda | Expression,
    parameters: TemplateArgsType,
    capture: str = "",
    return_type: SafeExpType = None,
) -> LambdaExpression | None:
    """Process the given lambda value into a LambdaExpression.

    This is a coroutine because lambdas can depend on other IDs,
    you need to await it with 'await'!

    :param value: The lambda to process.
    :param parameters: The parameters to pass to the Lambda, list of tuples
    :param capture: The capture expression for the lambda, usually ''.
    :param return_type: The return type of the lambda.
    :return: The generated lambda expression.
    """
    from esphome.components.globals import (
        GlobalsComponent,
        RestoringGlobalsComponent,
        RestoringGlobalStringComponent,
    )

    if value is None:
        return None
    # Inadvertently passing a malformed parameters value will lead to the build process mysteriously hanging at the
    # "Generating C++ source..." stage, so check here to save the developer's hair.
    assert isinstance(parameters, list) and all(
        isinstance(p, tuple) and len(p) == 2 for p in parameters
    )
    if isinstance(value, Expression):
        value = Lambda(value)
    _check_argument_shorthand(value, parameters, return_type)

    parts = value.parts[:]
    for i, id in enumerate(value.requires_ids):
        full_id, var = await get_variable_with_full_id(id)
        _check_entity_state_shorthand(value, id, full_id, return_type)
        if (
            full_id is not None
            and isinstance(full_id.type, MockObjClass)
            and (
                full_id.type.inherits_from(GlobalsComponent)
                or full_id.type.inherits_from(RestoringGlobalsComponent)
                or full_id.type.inherits_from(RestoringGlobalStringComponent)
            )
        ):
            parts[i * 3 + 1] = var.value()
            continue

        if parts[i * 3 + 2] == ".":
            parts[i * 3 + 1] = var._
        else:
            parts[i * 3 + 1] = var
        parts[i * 3 + 2] = ""

    if isinstance(value, ESPHomeDataBase) and value.esp_range is not None:
        location = value.content_start
    else:
        location = None
    return LambdaExpression(parts, parameters, capture, return_type, location)


def is_template(value):
    """Return if value is a lambda expression."""
    return isinstance(value, Lambda)


async def templatable(
    value: Any,
    args: list[tuple[SafeExpType, str]],
    output_type: SafeExpType | None,
    to_exp: Callable | dict = None,
    *,
    wrap_constant: bool = False,
):
    """Generate code for a templatable config option.

    If `value` is a templated value, the lambda expression is returned.
    For std::string output, constants are returned as-is (with PROGMEM wrapping),
    using the std::string-specific TemplatableValue specialization.
    For all other output types, constants are wrapped in stateless lambdas
    so that TemplatableFn-backed macro-generated fields can store them as
    function pointers.

    :param value: The value to process.
    :param args: The arguments for the lambda expression.
    :param output_type: The output type of the lambda expression.
    :param to_exp: An optional callable to use for converting non-templated values.
    :return: The potentially templated value.
    """
    if is_template(value):
        return await process_lambda(value, args, return_type=output_type)
    # Late import to avoid circular dependency (cpp_generator <-> cpp_types).
    from esphome.cpp_types import std_string

    if to_exp is not None:
        value = to_exp[value] if isinstance(to_exp, dict) else to_exp(value)
    elif (
        isinstance(value, str) and output_type is not None and output_type is std_string
    ):
        # Automatically wrap static strings in ESPHOME_F() for PROGMEM storage on ESP8266.
        # On other platforms ESPHOME_F() is a no-op returning const char*.
        return FlashStringLiteral(value)
    # Wrap non-string constants in stateless lambdas so that TemplatableFn
    # (used by TEMPLATABLE_VALUE macro) stores them as function pointers.
    # wrap_constant=True forces wrapping even with output_type=None (compiler deduces type).
    if (output_type is not None or wrap_constant) and output_type is not std_string:
        return LambdaExpression(
            f"return {safe_exp(value)};",
            args,
            capture="",
            return_type=output_type,
        )
    return value


class MockObj(Expression):
    """A general expression that can be used to represent any value.

    Mostly consists of magic methods that allow ESPHome's codegen syntax.
    """

    __slots__ = ("base", "op", "is_new_expr", "new_type")

    def __init__(self, base, op=".", is_new_expr=False, new_type=None) -> None:
        self.base = base
        self.op = op
        self.is_new_expr = is_new_expr
        # For `is_new_expr=True` objects, `new_type` holds the class name being
        # constructed (e.g. "ili9xxx::ILI9XXXST7789V"). Needed by Pvariable so
        # placement new uses the actual subclass rather than id_.type.
        self.new_type = new_type

    def __getattr__(self, attr: str) -> "MockObj":
        # prevent python dunder methods being replaced by mock objects
        if attr.startswith("__"):
            raise AttributeError
        next_op = "."
        if attr.startswith("P") and self.op not in ["::", ""]:
            attr = attr[1:]
            next_op = "->"
        attr = attr.removeprefix("_")
        return MockObj(f"{self.base}{self.op}{attr}", next_op)

    def __call__(self, *args: SafeExpType) -> "MockObj":
        call = CallExpression(self.base, *args)
        return MockObj(
            call, self.op, is_new_expr=self.is_new_expr, new_type=self.new_type
        )

    def __str__(self):
        return str(self.base)

    def __repr__(self):
        return f"MockObj<{str(self.base)}>"

    @property
    def _(self) -> "MockObj":
        return MockObj(f"{self.base}{self.op}")

    @property
    def new(self) -> "MockObj":
        return MockObj(f"new {self.base}", "->", is_new_expr=True, new_type=self.base)

    def template(self, *args: SafeExpType) -> "MockObj":
        """Apply template parameters to this object."""
        if len(args) != 1 or not isinstance(args[0], TemplateArguments):
            args = TemplateArguments(*args)
        else:
            args = args[0]
        return MockObj(f"{self.base}{args}")

    def namespace(self, name: str) -> "MockObj":
        return MockObj(f"{self._}{name}", "::")

    def class_(self, name: str, *parents: "MockObjClass") -> "MockObjClass":
        op = "" if self.op == "" else "::"
        result = MockObjClass(f"{self.base}{op}{name}", ".", parents=parents)
        CORE.id_classes[str(result)] = result
        return result

    def struct(self, name: str) -> "MockObjClass":
        return self.class_(name)

    def enum(self, name: str, is_class: bool = False) -> "MockObj":
        result = MockObjEnum(enum=name, is_class=is_class, base=self.base, op=self.op)
        CORE.id_classes[str(result)] = result
        return result

    def operator(self, name: str) -> "MockObj":
        """Various other operations.

        Named operator because it's a C++ keyword and can't occur in valid code.
        """
        if name == "ref":
            return MockObj(f"{self.base} &", "")
        if name == "ptr":
            return MockObj(f"{self.base} *", "")
        if name == "const_ptr":
            return MockObj(f"{self.base} *const", "")
        if name == "const":
            return MockObj(f"const {self.base}", "")
        raise ValueError("Expected one of ref, ptr, const_ptr, const.")

    @property
    def using(self) -> "MockObj":
        assert self.op == "::"
        return MockObj(f"using namespace {self.base}")

    def __getitem__(self, item: str | Expression) -> "MockObj":
        next_op = "."
        if isinstance(item, str) and item.startswith("P"):
            item = item[1:]
            next_op = "->"
        return MockObj(f"{self.base}[{item}]", next_op)

    def __lt__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "<", other)
        return MockObj(op)

    def __le__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "<=", other)
        return MockObj(op)

    def __eq__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "==", other)
        return MockObj(op)

    def __ne__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "!=", other)
        return MockObj(op)

    def __gt__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, ">", other)
        return MockObj(op)

    def __ge__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, ">=", other)
        return MockObj(op)

    def __add__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "+", other)
        return MockObj(op)

    def __sub__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "-", other)
        return MockObj(op)

    def __mul__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "*", other)
        return MockObj(op)

    def __truediv__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "/", other)
        return MockObj(op)

    def __mod__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "%", other)
        return MockObj(op)

    def __lshift__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "<<", other)
        return MockObj(op)

    def __rshift__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, ">>", other)
        return MockObj(op)

    def __and__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "&", other)
        return MockObj(op)

    def __xor__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "^", other)
        return MockObj(op)

    def __or__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(self, "|", other)
        return MockObj(op)

    def __radd__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "+", self)
        return MockObj(op)

    def __rsub__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "-", self)
        return MockObj(op)

    def __rmul__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "*", self)
        return MockObj(op)

    def __rtruediv__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "/", self)
        return MockObj(op)

    def __rmod__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "%", self)
        return MockObj(op)

    def __rlshift__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "<<", self)
        return MockObj(op)

    def __rrshift__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, ">>", self)
        return MockObj(op)

    def __rand__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "&", self)
        return MockObj(op)

    def __rxor__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "^", self)
        return MockObj(op)

    def __ror__(self, other: SafeExpType) -> "MockObj":
        op = BinOpExpression(other, "|", self)
        return MockObj(op)

    # MockObj operator overloads build a new C++ expression rather than mutating self,
    # so the PYI034 "augmented assignment returns self" assumption does not apply.
    def __iadd__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "+=", other)
        return MockObj(op)

    def __isub__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "-=", other)
        return MockObj(op)

    def __imul__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "*=", other)
        return MockObj(op)

    def __itruediv__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "/=", other)
        return MockObj(op)

    def __imod__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "%=", other)
        return MockObj(op)

    def __ilshift__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "<<=", other)
        return MockObj(op)

    def __irshift__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, ">>=", other)
        return MockObj(op)

    def __iand__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "&=", other)
        return MockObj(op)

    def __ixor__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "^=", other)
        return MockObj(op)

    def __ior__(self, other: SafeExpType) -> "MockObj":  # noqa: PYI034
        op = BinOpExpression(self, "|=", other)
        return MockObj(op)

    def __neg__(self) -> "MockObj":
        op = UnaryOpExpression("-", self)
        return MockObj(op)

    def __pos__(self) -> "MockObj":
        op = UnaryOpExpression("+", self)
        return MockObj(op)

    def __invert__(self) -> "MockObj":
        op = UnaryOpExpression("~", self)
        return MockObj(op)


_ENUM_NON_ALNUM = re.compile(r"[^A-Za-z0-9]")


class MockObjEnum(MockObj):
    def __init__(self, *args, **kwargs):
        self._enum = kwargs.pop("enum")
        self._is_class = kwargs.pop("is_class")
        base = kwargs.pop("base")
        if self._is_class:
            base = f"{base}::{self._enum}"
        kwargs["op"] = "::"
        kwargs["base"] = base
        MockObj.__init__(self, *args, **kwargs)

    def __str__(self):
        if self._is_class:
            return super().__str__()
        return f"{self.base}{self.op}{self._enum}"

    def __repr__(self):
        return f"MockObj<{str(self.base)}>"

    def options(self, *names: str, prefix: str = "") -> dict[str, "MockObj"]:
        """Map option names to prefix + NAME enumerators (non-alphanumerics become "_"), for cv.enum."""
        enumerators = {
            name: prefix + _ENUM_NON_ALNUM.sub("_", name).upper() for name in names
        }
        if len(set(enumerators.values())) != len(names):
            raise ValueError(f"Option names must map to distinct enumerators: {names}")
        return {
            name: getattr(self, enumerator) for name, enumerator in enumerators.items()
        }


class MockObjClass(MockObj):
    def __init__(self, *args, **kwargs):
        parens = kwargs.pop("parents")
        MockObj.__init__(self, *args, **kwargs)
        self._parents = []
        for paren in parens:
            if not isinstance(paren, MockObjClass):
                raise ValueError
            self._parents.append(paren)
            # pylint: disable=protected-access
            self._parents += paren._parents

    @property
    def parents(self) -> list["MockObjClass"]:
        """Every ancestor class: each direct parent followed by its own parents."""
        return self._parents

    def inherits_from(self, other: "MockObjClass") -> bool:
        other_name = str(other)
        if str(self) == other_name:
            return True
        return any(str(parent) == other_name for parent in self._parents)

    def const_ref(self) -> MockObj:
        """``const T &``, for a parameter that takes this type by reference."""
        return self.operator("const").operator("ref")

    def static_(self, name: str) -> MockObj:
        """The static member ``Class::name``; call it for ``Class::name(args)``."""
        return MockObj(f"{self.base}::{name}", "::")

    def template(self, *args: SafeExpType) -> "MockObjClass":
        if len(args) != 1 or not isinstance(args[0], TemplateArguments):
            args = TemplateArguments(*args)
        else:
            args = args[0]
        new_parents = self._parents[:]
        new_parents.append(self)
        return MockObjClass(f"{self.base}{args}", parents=new_parents)

    def __repr__(self):
        return f"MockObjClass<{str(self.base)}, parents={self._parents}>"


class StaticCastExpression(Expression):
    __slots__ = ("type", "exp")

    def __init__(self, type: Any, exp: SafeExpType):
        self.type = str(type)
        self.exp = safe_exp(exp)

    def __str__(self):
        return f"static_cast<{self.type}>({self.exp})"


def call_lambda(lamb: LambdaExpression) -> Expression:
    """
    Given a lambda, either reduce to a simple expression or call it, possibly with parameters
    from the surrounding context.
    This is for use where the lambda call is used as an expression (a value, or a void call).
    Use only where the surrounding scope declares the lambda's parameters with the same types.
    :param lamb: The LambdaExpression to call or reduce
    :return: An Expression representing the result of calling the lambda or reducing it to a simple expression
    """
    # Developer error if this is called with a lambda that doesn't have a return type
    assert lamb.return_type is not None, "Lambda must have a return type to be called"
    expr = lamb.content.strip()
    # A lone `return <expr>;` reduces to the expression; a longer body, a braced (`return {};`)
    # or a bare (`return;`) return is called.
    body = expr[6:-1].strip()
    if (
        re.match(r"^return\b", expr)
        and expr.endswith(";")
        and expr.count(";") == 1
        and body
        and not body.startswith("{")
    ):
        expr = RawExpression(body)
        # Don't cast if the return type is a class
        if isinstance(lamb.return_type, MockObjClass):
            return expr
        return StaticCastExpression(lamb.return_type, expr)
    # If lambda has parameters, call it with their names
    # Parameter names come from hardcoded component code (like "x", "it", "event")
    # not from user input, so they're safe to use directly
    if lamb.parameters and lamb.parameters.parameters:
        return CallExpression(
            lamb, *[MockObj(x.id) for x in lamb.parameters.parameters]
        )
    return CallExpression(lamb)
