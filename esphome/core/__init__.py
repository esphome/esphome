from collections import defaultdict
from collections.abc import Callable
from contextlib import contextmanager
from dataclasses import dataclass, field
import logging
import math
import os
from pathlib import Path
import re
from typing import TYPE_CHECKING, Any, NamedTuple

from esphome.const import (
    CONF_BUILD_PATH,
    CONF_COMMENT,
    CONF_ESPHOME,
    CONF_ETHERNET,
    CONF_OPENTHREAD,
    CONF_PORT,
    CONF_PRIORITY,
    CONF_USE_ADDRESS,
    CONF_WEB_SERVER,
    CONF_WIFI,
    KEY_CORE,
    KEY_FRAMEWORK_VERSION,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    NATIVE_TOOLCHAINS,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
    PLATFORM_LN882X,
    PLATFORM_NRF52,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
    PLATFORM_STM32,
    ErrorFormat,
    Toolchain,
)

# pylint: disable=unused-import
from esphome.coroutine import (  # noqa: F401
    CoroPriority,
    FakeAwaitable as _FakeAwaitable,
    FakeEventLoop as _FakeEventLoop,
    coroutine,
    coroutine_with_priority,
)
from esphome.helpers import get_str_env, is_ha_addon, unique_name
from esphome.util import OrderedDict

if TYPE_CHECKING:
    from esphome.address_cache import AddressCache

    from ..cpp_generator import MockObj, MockObjClass, Statement
    from ..types import ConfigType, EntityMetadata

_LOGGER = logging.getLogger(__name__)

# Key for the controllers (APIServer, WebServer) that receive entity state updates
KEY_CONTROLLER_REGISTRY_CONTROLLERS = "controller_registry_controllers"

# CORE.data key for the "is_rp2040 deprecation warning already fired this
# run" flag. Mirrors the ``cv.only_on_rp2040`` dedupe pattern; cleared
# between runs so each fresh invocation warns once.
_IS_RP2040_DEPRECATED_KEY = "_core_is_rp2040_deprecated_warned"


class EsphomeError(Exception):
    """General ESPHome exception occurred."""


class HexInt(int):
    def __str__(self):
        value = self
        sign = "-" if value < 0 else ""
        value = abs(value)
        if 0 <= value <= 255:
            return f"{sign}0x{value:02X}"
        return f"{sign}0x{value:X}"


class MACAddress:
    def __init__(self, *parts):
        if len(parts) != 6:
            raise ValueError("MAC Address must consist of 6 items")
        self.parts = parts

    def __str__(self):
        return ":".join(f"{part:02X}" for part in self.parts)

    @property
    def as_hex(self):
        from esphome.cpp_generator import RawExpression

        num = "".join(f"{part:02X}" for part in self.parts)
        return RawExpression(f"0x{num}ULL")


def is_approximately_integer(value):
    if isinstance(value, int):
        return True
    return abs(value - round(value)) < 0.001


class TemperatureWithUnit(NamedTuple):
    """A temperature as written: the number and the unit it came with, None without one."""

    value: float
    unit: str | None

    def __str__(self) -> str:
        return f"{self.value}{self.unit or ''}"


class TimePeriod:
    def __init__(
        self,
        nanoseconds=None,
        microseconds=None,
        milliseconds=None,
        seconds=None,
        minutes=None,
        hours=None,
        days=None,
    ):
        if days is not None:
            if not is_approximately_integer(days):
                frac_days, days = math.modf(days)
                hours = (hours or 0) + frac_days * 24
            self.days = int(round(days))
        else:
            self.days = None

        if hours is not None:
            if not is_approximately_integer(hours):
                frac_hours, hours = math.modf(hours)
                minutes = (minutes or 0) + frac_hours * 60
            self.hours = int(round(hours))
        else:
            self.hours = None

        if minutes is not None:
            if not is_approximately_integer(minutes):
                frac_minutes, minutes = math.modf(minutes)
                seconds = (seconds or 0) + frac_minutes * 60
            self.minutes = int(round(minutes))
        else:
            self.minutes = None

        if seconds is not None:
            if not is_approximately_integer(seconds):
                frac_seconds, seconds = math.modf(seconds)
                milliseconds = (milliseconds or 0) + frac_seconds * 1000
            self.seconds = int(round(seconds))
        else:
            self.seconds = None

        if milliseconds is not None:
            if not is_approximately_integer(milliseconds):
                frac_milliseconds, milliseconds = math.modf(milliseconds)
                microseconds = (microseconds or 0) + frac_milliseconds * 1000
            self.milliseconds = int(round(milliseconds))
        else:
            self.milliseconds = None

        if microseconds is not None:
            if not is_approximately_integer(microseconds):
                frac_microseconds, microseconds = math.modf(microseconds)
                nanoseconds = (nanoseconds or 0) + frac_microseconds * 1000
            self.microseconds = int(round(microseconds))
        else:
            self.microseconds = None

        if nanoseconds is not None:
            if not is_approximately_integer(nanoseconds):
                raise ValueError("Maximum precision is nanoseconds")
            self.nanoseconds = int(round(nanoseconds))
        else:
            self.nanoseconds = None

    def as_dict(self):
        out = OrderedDict()
        if self.nanoseconds is not None:
            out["nanoseconds"] = self.nanoseconds
        if self.microseconds is not None:
            out["microseconds"] = self.microseconds
        if self.milliseconds is not None:
            out["milliseconds"] = self.milliseconds
        if self.seconds is not None:
            out["seconds"] = self.seconds
        if self.minutes is not None:
            out["minutes"] = self.minutes
        if self.hours is not None:
            out["hours"] = self.hours
        if self.days is not None:
            out["days"] = self.days
        return out

    def __str__(self):
        if self.nanoseconds is not None:
            return f"{self.total_nanoseconds}ns"
        if self.microseconds is not None:
            return f"{self.total_microseconds}us"
        if self.milliseconds is not None:
            return f"{self.total_milliseconds}ms"
        if self.seconds is not None:
            return f"{self.total_seconds}s"
        if self.minutes is not None:
            return f"{self.total_minutes}min"
        if self.hours is not None:
            return f"{self.total_hours}h"
        if self.days is not None:
            return f"{self.total_days}d"
        return "0s"

    def __repr__(self):
        return f"TimePeriod<{self.total_nanoseconds}ns>"

    @property
    def total_nanoseconds(self):
        return self.total_microseconds * 1000 + (self.nanoseconds or 0)

    @property
    def total_microseconds(self):
        return self.total_milliseconds * 1000 + (self.microseconds or 0)

    @property
    def total_milliseconds(self):
        return self.total_seconds * 1000 + (self.milliseconds or 0)

    @property
    def total_seconds(self):
        return self.total_minutes * 60 + (self.seconds or 0)

    @property
    def total_minutes(self):
        return self.total_hours * 60 + (self.minutes or 0)

    @property
    def total_hours(self):
        return self.total_days * 24 + (self.hours or 0)

    @property
    def total_days(self):
        return self.days or 0

    def __eq__(self, other):
        if isinstance(other, TimePeriod):
            return self.total_nanoseconds == other.total_nanoseconds
        return NotImplemented

    def __ne__(self, other):
        if isinstance(other, TimePeriod):
            return self.total_nanoseconds != other.total_nanoseconds
        return NotImplemented

    def __lt__(self, other):
        if isinstance(other, TimePeriod):
            return self.total_nanoseconds < other.total_nanoseconds
        return NotImplemented

    def __gt__(self, other):
        if isinstance(other, TimePeriod):
            return self.total_nanoseconds > other.total_nanoseconds
        return NotImplemented

    def __le__(self, other):
        if isinstance(other, TimePeriod):
            return self.total_nanoseconds <= other.total_nanoseconds
        return NotImplemented

    def __ge__(self, other):
        if isinstance(other, TimePeriod):
            return self.total_nanoseconds >= other.total_nanoseconds
        return NotImplemented


class TimePeriodNanoseconds(TimePeriod):
    pass


class TimePeriodMicroseconds(TimePeriod):
    pass


class TimePeriodMilliseconds(TimePeriod):
    pass


class TimePeriodSeconds(TimePeriod):
    pass


class TimePeriodMinutes(TimePeriod):
    pass


@dataclass(frozen=True, order=True)
class Version:
    major: int
    minor: int
    patch: int
    extra: str = ""

    def __str__(self):
        if self.extra:
            return f"{self.major}.{self.minor}.{self.patch}-{self.extra}"
        return f"{self.major}.{self.minor}.{self.patch}"

    @classmethod
    def parse(cls, value: str) -> "Version":
        # The patch component is optional and defaults to 0, so "6.0" and
        # "6.0-rc1" parse as 6.0.0 and 6.0.0-rc1.
        match = re.match(r"^(\d+)\.(\d+)(?:\.(\d+))?[-.]?(\w*)$", value)
        if match is None:
            raise ValueError(f"Not a valid version number {value}")
        major = int(match[1])
        minor = int(match[2])
        patch = int(match[3] or 0)
        extra = match[4] or ""
        return Version(major=major, minor=minor, patch=patch, extra=extra)

    @property
    def is_beta(self) -> bool:
        """Check if this version is a beta version."""
        return self.extra.startswith("b")

    @property
    def is_dev(self) -> bool:
        """Check if this version is a development version."""
        return self.extra.startswith("dev")


LAMBDA_PROG = re.compile(r"\bid\(\s*([a-zA-Z_][a-zA-Z0-9_]*)\s*\)(\.?)")


class Lambda:
    def __init__(self, value):
        # pylint: disable=protected-access
        if isinstance(value, Lambda):
            self._value = value._value
        elif isinstance(value, str):
            # The validated-config cache revives Lambdas from strings on the
            # upload/logs fast path; keep codegen off that path.
            self._value = value
        else:
            from esphome.cpp_generator import Expression, statement

            if isinstance(value, Expression):
                value = str(statement(value))
            self._value = value
        self._parts = None
        self._requires_ids = None

    # https://stackoverflow.com/a/241506/229052
    @staticmethod
    def comment_remover(text):
        def replacer(match):
            s = match.group(0)
            if s.startswith("/"):
                return " "  # note: a space and not an empty string
            return s

        pattern = re.compile(
            r'//.*?$|/\*.*?\*/|\'(?:\\.|[^\\\'])*\'|"(?:\\.|[^\\"])*"',
            re.DOTALL | re.MULTILINE,
        )
        return re.sub(pattern, replacer, text)

    @property
    def parts(self):
        if self._parts is None:
            self._parts = re.split(LAMBDA_PROG, self.comment_remover(self._value))
        return self._parts

    @property
    def requires_ids(self):
        if self._requires_ids is None:
            self._requires_ids = [
                ID(self.parts[i]) for i in range(1, len(self.parts), 3)
            ]
        return self._requires_ids

    @property
    def value(self):
        return self._value

    @value.setter
    def value(self, value):
        self._value = value
        self._parts = None
        self._requires_ids = None

    def __str__(self):
        return self.value

    def __repr__(self):
        return f"Lambda<{self.value}>"


class ID:
    def __init__(
        self, id, is_declaration=False, type=None, is_manual=None, match_config=None
    ):
        self.id = id
        if is_manual is None:
            self.is_manual = id is not None
        else:
            self.is_manual = is_manual
        self.is_declaration = is_declaration
        self.type: MockObjClass | None = type
        # When set, an unnamed (id=None) searching ID is disambiguated among same-type
        # candidates by matching these key/value pairs against each candidate's own
        # declared config, instead of requiring exactly one candidate to exist.
        self.match_config: dict | None = match_config

    def resolve(self, registered_ids):
        """Give an unnamed ID a unique generated name.

        ``registered_ids`` is any collection of names in use; pass a set when
        resolving many IDs so each name check is a hash lookup.
        """
        if self.id is None:
            from esphome.config_validation import RESERVED_IDS_SET

            base = str(self.type).replace("::", "_").lower()
            if base == self.type:
                base = base + "_id"
            name = "".join(c for c in base if c.isalnum() or c == "_")
            loaded = CORE.loaded_integrations
            self.id = unique_name(
                name,
                lambda c: c in registered_ids or c in RESERVED_IDS_SET or c in loaded,
            )
        return self.id

    def __str__(self):
        if self.id is None:
            return ""
        return self.id

    def __repr__(self):
        return (
            f"ID<{self.id} declaration={self.is_declaration}, "
            f"type={self.type}, manual={self.is_manual}>"
        )

    def __eq__(self, other):
        if isinstance(other, ID):
            return self.id == other.id
        return NotImplemented

    def __hash__(self):
        return hash(self.id)

    def copy(self):
        return ID(
            self.id,
            is_declaration=self.is_declaration,
            type=self.type,
            is_manual=self.is_manual,
            match_config=self.match_config,
        )


# Replaced by write_cpp with a #line back into main.cpp
LINE_DIRECTIVE_RESET = "// ESPHOME_LINE_DIRECTIVE_RESET"


def line_directive(document: str, line: int) -> str:
    """A #line directive naming the 1-based ``line`` of ``document``."""
    escaped = document.replace("\\", "\\\\")
    return f'#line {line} "{escaped}"'


class DocumentLocation:
    def __init__(self, document: str, line: int, column: int):
        self.document: str = document
        self.line: int = line
        self.column: int = column

    @classmethod
    def from_mark(cls, mark):
        return cls(str(mark.name), mark.line, mark.column)

    def __str__(self):
        return f"{self.document} {self.line}:{self.column}"

    @property
    def as_line_directive(self):
        return line_directive(str(self.document), self.line + 1)


class DocumentRange:
    def __init__(self, start_mark: DocumentLocation, end_mark: DocumentLocation):
        self.start_mark: DocumentLocation = start_mark
        self.end_mark: DocumentLocation = end_mark

    @classmethod
    def from_marks(cls, start_mark, end_mark):
        return cls(
            DocumentLocation.from_mark(start_mark), DocumentLocation.from_mark(end_mark)
        )

    def __str__(self):
        return f"[{self.start_mark} - {self.end_mark}]"


class Define:
    def __init__(self, name, value=None):
        self.name = name
        self.value = value

    @property
    def as_build_flag(self):
        if self.value is None:
            return f"-D{self.name}"
        return f"-D{self.name}={self.value}"

    @property
    def as_macro(self):
        if self.value is None:
            return f"#define {self.name}"
        return f"#define {self.name} {self.value}"

    @property
    def as_tuple(self):
        return self.name, self.value

    def __hash__(self):
        return hash(self.as_tuple)

    def __eq__(self, other):
        if isinstance(other, Define):
            return self.as_tuple == other.as_tuple
        return NotImplemented

    def __str__(self):
        return f"{self.name}={self.value}"


class Library:
    def __init__(self, name, version, repository=None):
        self.name = name
        self.version = version
        self.repository = repository

    def __str__(self):
        return self.as_lib_dep

    @property
    def as_lib_dep(self):
        if self.repository is not None:
            if self.name is not None:
                return f"{self.name}={self.repository}"
            return self.repository

        if self.version is None:
            return self.name
        return f"{self.name}@{self.version}"

    @property
    def as_tuple(self):
        return self.name, self.version, self.repository

    def __hash__(self):
        return hash(self.as_tuple)

    def __eq__(self, other):
        if isinstance(other, Library):
            return self.as_tuple == other.as_tuple
        return NotImplemented

    def reconcile_with(self, other):
        """Merge two libraries, reconciling any conflicts."""

        if self.name != other.name:
            # Different libraries, no reconciliation possible
            raise ValueError(
                f"Cannot reconcile libraries with different names: {self.name} and {other.name}"
            )

        # repository specificity takes precedence over version specificity
        if self.repository is None and other.repository is None:
            pass  # No repositories, no conflict, continue on

        elif self.repository is None:
            # incoming library has a repository, use it
            self.repository = other.repository
            self.version = other.version
            return self

        elif other.repository is None:
            return self  # use the repository/version already present

        elif self.repository != other.repository:
            raise ValueError(
                f"Reconciliation failed! Libraries {self} and {other} requested with conflicting repositories!"
            )

        if self.version is None and other.version is None:
            return self  # Arduino library reconciled against another Arduino library, current is acceptable

        if self.version is None:
            # incoming library has a version, use it
            self.version = other.version
            return self

        if other.version is None:
            return self  # incoming library has no version, current is acceptable

            # Same versions, current library is acceptable
        if self.version != other.version:
            raise ValueError(
                f"Version pinning failed! Libraries {other} and {self} "
                "requested with conflicting versions!"
            )
        return self


# Cap on the number of statements in a single IIFE chunk when a
# component's to_code body is sub-split. Picks a frame-size sweet spot
# on esp32-s3 — large enough that most components fit in one chunk and
# small enough that heavy sensor platforms (many filter registrations)
# don't produce a chunk with a very large spill frame.
IIFE_MAX_STATEMENTS = 50


@dataclass
class _ComponentGroup:
    """A contiguous run of statements emitted by one component's to_code."""

    lines: list[str] = field(default_factory=list)
    # True when the group contains a statement that must affect setup()'s
    # own control flow (e.g. safe_mode's `return`). Emit the group flat,
    # bypassing IIFE wrapping entirely.
    unsafe: bool = False
    # True when the group contains a statement that may declare a
    # function-local whose lifetime extends past the current statement
    # (scope-brace RawStatement, direct RawExpression, typed
    # AssignmentExpression). Wrap the group in a single IIFE without
    # sub-splitting so the declaration and any later references stay
    # in the same lambda.
    no_split: bool = False


def _emits_bare_local(exp: "Statement") -> bool:
    """True if ``exp`` emits a scope brace or bare-raw construct that may
    declare a function-local whose lifetime extends past the current
    statement. Components that emit any such statement must not be
    sub-split — later references within the same ``to_code`` would land
    in a different IIFE and fail to compile.

    The detection is intentionally safety-biased: false negatives cause
    silent broken C++, false positives just keep a component in one
    slightly larger IIFE. Any ``cg.add(RawExpression(...))`` disables
    sub-splitting for its group regardless of whether the raw text
    actually references a local, because the chunker can't introspect
    arbitrary raw text."""
    from esphome.cpp_generator import (
        AssignmentExpression,
        ExpressionStatement,
        RawExpression,
        RawStatement,
    )

    # Scope braces from cg.with_local_variable() or inline scope blocks
    # (e.g. time's tz pattern). Content-aware so RawStatements emitted
    # for "call();  // comment" (entity_helpers) don't false-positive.
    if isinstance(exp, RawStatement) and str(exp).strip() in ("{", "}"):
        return True
    # cg.add(RawExpression(...)) — bare raw text, e.g.
    # `time::ParsedTimezone tz{}` or `tz.field = ...`. CORE.add wraps
    # a passed Expression in an ExpressionStatement; when the inner is
    # a RawExpression the author is emitting uninterpreted text that
    # may reference a local declared elsewhere in the same block. A
    # RawExpression passed as a CallExpression argument does NOT land
    # here (its ExpressionStatement's .expression is the CallExpression),
    # so value-pass patterns like `var.set_program(RawExpression("&foo"))`
    # continue to sub-split normally.
    if isinstance(exp, ExpressionStatement) and isinstance(
        exp.expression, RawExpression
    ):
        return True
    # cg.variable(id, rhs) — emits ``Type id = rhs;`` as a function-local.
    return (
        isinstance(exp, ExpressionStatement)
        and isinstance(exp.expression, AssignmentExpression)
        and exp.expression.type is not None
    )


def _wrap_in_iifes(lines: list[str], max_statements: int | None) -> list[str]:
    """Wrap ``lines`` in ``[]() {...}();`` IIFEs of up to ``max_statements``
    each, or in a single IIFE when ``max_statements`` is ``None``. Never
    splits inside a brace-balanced block (e.g. the ``{`` / ``}`` pair from
    ``cg.with_local_variable()``), so an IIFE may exceed the cap when a
    block straddles it. Comment-only chunks pass through verbatim.

    No ``noinline`` attribute — GCC's inliner re-folds small chunks freely,
    keeping flash small without regressing peak stack."""
    out: list[str] = []
    chunk: list[str] = []
    depth: int = 0
    # Once depth goes negative we stop trusting the brace count and
    # keep everything remaining in one final IIFE. A later ``{`` could
    # arithmetically bring depth back to 0, but by that point the brace
    # tracking is already unreliable — re-enabling mid-stream splits
    # could land between a declaration and its use.
    poisoned: bool = False

    def flush() -> None:
        if not chunk:
            return
        if all(line.lstrip().startswith("//") for line in chunk):
            out.extend(chunk)
        else:
            out.append("[]() {")
            out.extend(chunk)
            out.append("}();")
        chunk.clear()

    for line in lines:
        chunk.append(line)
        # Count { and } per line so inline control flow (e.g. `if (cond) {`)
        # and balanced inline lambdas are tracked correctly.
        depth += line.count("{") - line.count("}")
        if depth < 0:
            poisoned = True
        if (
            not poisoned
            and max_statements is not None
            and depth == 0
            and len(chunk) >= max_statements
        ):
            flush()
    flush()
    return out


# pylint: disable=too-many-public-methods
class EsphomeCore:
    # Set by _reset_build_state(); declared here because other methods assign them too
    current_component: str | None
    _config_hash: int | None

    def __init__(self):
        # True if command is run from vscode api
        self.vscode = False
        # True if running in testing mode (disables validation checks for grouped testing)
        self.testing_mode = False
        # Whether ESPHome was started in verbose mode
        self.verbose = False
        # Whether ESPHome was started in quiet mode
        self.quiet = False
        # A list of all known ID classes
        self.id_classes = {}
        # Not reset(): esphome.pins imports this module, so it can't load while CORE is built
        self._reset_build_state()

    def reset(self):
        from esphome.pins import PIN_SCHEMA_REGISTRY

        self._reset_build_state()
        PIN_SCHEMA_REGISTRY.reset()

    def _reset_build_state(self) -> None:
        """Set every per-build field to its starting value; called by __init__ and reset()."""
        # True if command is run from dashboard
        self.dashboard = False
        # True if this build skips the bootloader and factory image (OTA only)
        self.skip_bootloader = False
        # The name of the node
        self.name: str | None = None
        # The friendly name of the node
        self.friendly_name: str | None = None
        # The area / zone of the node
        self.area: str | None = None
        # Additional data components can store temporary data in.
        # This dict is cleared between compilation runs.
        #
        # Usage pattern (use @dataclass for type safety):
        #   DOMAIN = "my_component"
        #
        #   @dataclass
        #   class MyComponentData:
        #       feature_enabled: bool = False
        #
        #   _get_data = core_data_accessor(DOMAIN, MyComponentData)
        #
        # The first key should always be the component domain name (DOMAIN constant).
        self.data = {}
        # The relative path to the configuration YAML
        self.config_path: Path | None = None
        # The relative path to where all build files are stored
        self.build_path: Path | None = None
        # The validated configuration, this is None until the config has been validated
        self.config: ConfigType | None = None
        # The raw configuration as read from YAML (after packages/substitutions),
        # available during validation before the config is fully validated
        self.raw_config: ConfigType | None = None
        # YAML frontmatter loaded from user YAML files. Frontmatter is a leading
        # YAML document separated by `---` from the actual configuration. It is
        # ignored by config validation and code generation, but kept here so it
        # can be inspected by callers (tooling, future features). Keyed by the
        # resolved Path of the source file.
        self.frontmatter: dict[Path, Any] = {}
        # The pending tasks in the task queue (mostly for C++ generation)
        # This is a priority queue (with heapq)
        # Each item is a tuple of form: (-priority, unique number, task)
        self.event_loop = _FakeEventLoop()
        # Task counter for pending tasks
        self.task_counter = 0
        # The variable cache, for each ID this holds a MockObj of the variable obj
        self.variables: dict[str, MockObj] = {}
        # Registered ID keyed by its name, so the full ID is found without scanning variables
        self.variable_ids: dict[str, ID] = {}
        # A list of statements that go in the main setup() block
        self.main_statements: list[Statement] = []
        # A list of statements to insert in the global block (includes and global variables)
        self.global_statements: list[Statement] = []
        # Generated code emitted after the user includes, so it can use what they declare
        self.global_statements_after_includes: list[Statement] = []
        # A map of platformio libraries to add to the project (shortname: (name, version, repository))
        self.platformio_libraries: dict[str, Library] = {}
        # A set of build flags to set in the platformio project
        self.build_flags: set[str] = set()
        # A map of CMake args to apply to build systems that use CMake.
        self.cmake_args: dict[str, str] = {}
        # A set of build flags that apply to C++ compiles only (CXXFLAGS /
        # CXX_COMPILE_OPTIONS), for flags GCC rejects or warns about on C
        self.cxx_build_flags: set[str] = set()
        # A set of build unflags to set in the platformio project
        self.build_unflags: set[str] = set()
        # The C++ language standard for the build (e.g. "gnu++20"), set via cg.set_cpp_standard()
        self.cpp_standard: str | None = None
        # A set of defines to set for the compile process in esphome/core/defines.h
        self.defines: set[Define] = set()
        # A map of all platformio options to apply
        self.platformio_options: dict[str, str | list[str]] = {}
        # A set of strings of names of loaded integrations, used to find namespace ID conflicts
        self.loaded_integrations = set()
        # A set of strings for platform/integration combos
        self.loaded_platforms: set[str] = set()
        # A set of component IDs to track what Component subclasses are declared
        self.component_ids = set()
        # Dict to track platform entity counts for pre-allocation
        # Key: platform name (e.g. "sensor", "binary_sensor"), Value: count
        self.platform_counts: defaultdict[str, int] = defaultdict(int)
        # Track entity unique IDs to handle duplicates
        # Dict mapping (device_id, platform, name_hash) -> entity metadata
        self.unique_ids: dict[tuple[str, str, int], EntityMetadata] = {}
        # How configuration errors are printed
        self.error_format: ErrorFormat = ErrorFormat.YAML
        # The current component being processed during validation
        self.current_component = None
        # Address cache for DNS and mDNS lookups from command line arguments
        self.address_cache: AddressCache | None = None
        # Cached config hash (computed lazily)
        self._config_hash = None
        # When True, skip network freshness checks for cached external files
        # (e.g. for `esphome logs`, where remote downloads aren't needed)
        self.skip_external_update: bool = False
        # Toolchain used for building the configuration. None until resolved
        # by CLI (--toolchain) or by `esphome.toolchain:` in YAML during
        # preload_core_config; defaults to PLATFORMIO if neither sets it.
        self.toolchain: Toolchain | None = None

    @contextmanager
    def component_context(self, component: str):
        """Context manager to set the current component being processed."""
        old_component = self.current_component
        self.current_component = component
        try:
            yield
        finally:
            self.current_component = old_component

    @property
    def address(self) -> str | None:
        if self.config is None:
            raise ValueError("Config has not been loaded yet")

        # Matches network::get_use_address_to(), with modem and ethernet never both present
        # (CONFLICTS_WITH); a wifi-first priority list lifts wifi, the rule that emits
        # USE_NETWORK_PRIMARY_INTERFACE_WIFI in network/__init__.py
        priority = self.config.get("network", {}).get(CONF_PRIORITY, [])
        wifi_first = bool(priority) and priority[0]["interface"] == CONF_WIFI
        first = (CONF_WIFI, "modem") if wifi_first else ("modem", CONF_WIFI)
        for network_type in (*first, CONF_ETHERNET, CONF_OPENTHREAD):
            if network_type in self.config:
                return self.config[network_type][CONF_USE_ADDRESS]

        if CONF_OPENTHREAD in self.config:
            return f"{self.name}.local"

        if PLATFORM_HOST in self.config:
            return self.config[PLATFORM_HOST].get(
                CONF_USE_ADDRESS, f"{self.name}.local"
            )

        return None

    @property
    def web_port(self) -> int | None:
        if self.config is None:
            raise ValueError("Config has not been loaded yet")

        if CONF_WEB_SERVER in self.config:
            try:
                return self.config[CONF_WEB_SERVER][CONF_PORT]
            except KeyError:
                return 80

        return None

    @property
    def comment(self) -> str | None:
        if self.config is None:
            raise ValueError("Config has not been loaded yet")

        if CONF_COMMENT in self.config[CONF_ESPHOME]:
            return self.config[CONF_ESPHOME][CONF_COMMENT]

        return None

    @property
    def config_hash(self) -> int:
        """Get the FNV-1a 32-bit hash of the config.

        The hash is computed lazily and cached for performance.
        Uses sort_keys=True to ensure deterministic ordering.

        The hash must be reproducible across machines so the device builder
        can compare a locally computed hash against the one a device
        advertises. Machine-local data is kept out of the input: build_path
        (which embeds ESPHOME_BUILD_PATH and OS path separators) is excluded,
        and Path values are dumped relative to the config directory, with
        the data directory always at its default ``.esphome`` location.
        """
        if self._config_hash is None:
            from esphome import yaml_util
            from esphome.helpers import fnv1a_32bit_hash

            config = dict(self.config)
            if (esphome_conf := config.get(CONF_ESPHOME)) is not None:
                esphome_conf = dict(esphome_conf)
                esphome_conf.pop(CONF_BUILD_PATH, None)
                config[CONF_ESPHOME] = esphome_conf
            relative_to = data_dir = None
            if self.config_path is not None:
                relative_to, data_dir = self.config_dir, self.data_dir
            config_str = yaml_util.dump(
                config,
                show_secrets=True,
                sort_keys=True,
                relative_to=relative_to,
                data_dir=data_dir,
            )
            self._config_hash = fnv1a_32bit_hash(config_str)
        return self._config_hash

    @property
    def config_dir(self) -> Path:
        if self.config_path.is_dir():
            return self.config_path.absolute()
        return self.config_path.absolute().parent

    @property
    def data_dir(self) -> Path:
        if is_ha_addon():
            return Path("/data")
        if "ESPHOME_DATA_DIR" in os.environ:
            return Path(get_str_env("ESPHOME_DATA_DIR", None))
        return self.relative_config_path(".esphome")

    @property
    def config_filename(self) -> str:
        return self.config_path.name

    def has_at_least_one_component(self, *components: str) -> bool:
        """
        Are any of the given components configured?
        :param components: component names
        :return: true if so
        """
        if self.config is None:
            raise ValueError("Config has not been loaded yet")

        return any(component in self.config for component in components)

    @property
    def has_networking(self) -> bool:
        """
        Is a network component configured?
        :return: true if so
        """
        return self.has_at_least_one_component("wifi", "ethernet", "openthread")

    def relative_config_path(self, *path: str | Path) -> Path:
        path_ = Path(*path).expanduser()
        return self.config_dir / path_

    def relative_internal_path(self, *path: str | Path) -> Path:
        path_ = Path(*path).expanduser()
        return self.data_dir / path_

    def relative_build_path(self, *path: str | Path) -> Path:
        path_ = Path(*path).expanduser()
        return self.build_path / path_

    def relative_src_path(self, *path: str | Path) -> Path:
        return self.relative_build_path("src", *path)

    def relative_pioenvs_path(self, *path: str | Path) -> Path:
        return self.relative_build_path(".pioenvs", *path)

    def relative_piolibdeps_path(self, *path: str | Path) -> Path:
        return self.relative_build_path(".piolibdeps", *path)

    @property
    def firmware_bin(self) -> Path:
        # Check if using ESP-IDF toolchain
        if self.using_toolchain_esp_idf:
            return self.relative_build_path("build", f"{self.name}.bin")
        if self.is_libretiny:
            return self.relative_pioenvs_path(self.name, "firmware.uf2")
        if self.is_host:
            # Host builds produce a native ELF/Mach-O named `program`.
            return self.relative_pioenvs_path(self.name, "program")
        return self.relative_pioenvs_path(self.name, "firmware.bin")

    @property
    def partition_table_bin(self) -> Path:
        # Native ESP-IDF (--toolchain esp-idf): the partition table image is emitted under
        # build/partition_table/partition-table.bin alongside firmware.bin. PlatformIO writes the
        # equivalent file as partitions.bin in the env-specific .pioenvs directory.
        if self.using_toolchain_esp_idf:
            return self.relative_build_path(
                "build", "partition_table", "partition-table.bin"
            )
        return self.relative_pioenvs_path(self.name, "partitions.bin")

    @property
    def bootloader_bin(self) -> Path:
        if self.using_toolchain_esp_idf:
            return self.relative_build_path("build", "bootloader", "bootloader.bin")
        return self.relative_pioenvs_path(self.name, "bootloader.bin")

    @property
    def is_configured(self) -> bool:
        """Whether anything has set this CORE up for a target."""
        return KEY_CORE in self.data

    @property
    def target_platform(self):
        return self.data[KEY_CORE][KEY_TARGET_PLATFORM]

    @property
    def is_esp8266(self):
        return self.target_platform == PLATFORM_ESP8266

    @property
    def is_esp32(self):
        return self.target_platform == PLATFORM_ESP32

    @property
    def is_rp2(self):
        """Return True if the target platform is the RP2 chip family.

        Canonical umbrella check covering RP2040, RP2350, and any future
        RP2-series chip. Mirrors :attr:`is_esp32` for the ESP32 family.
        For variant-specific gating (RP2040 vs RP2350), use
        ``rp2.get_rp2040_variant()`` or ``rp2.only_on_variant(...)`` from
        the rp2 component — variant detection doesn't belong on ``CORE``.
        """
        return self.target_platform == PLATFORM_RP2

    @property
    def is_rp2040(self):
        """Deprecated: use :attr:`is_rp2` for the family check, or
        ``rp2.get_rp2040_variant() == rp2.VARIANT_RP2040`` for the
        variant-specific check. Kept as an alias since pre-RP2350
        callers used it as a family check, identical to ``is_rp2``.

        Scheduled for removal in 2027.7.0. Logs a one-shot deprecation
        warning per run (deduped via ``self.data`` so repeated reads in
        the same invocation don't spam) to match the parallel
        ``cv.only_on_rp2040`` shim.
        """
        if not self.data.get(_IS_RP2040_DEPRECATED_KEY):
            _LOGGER.warning(
                "CORE.is_rp2040 is deprecated; use CORE.is_rp2 for the family "
                "gate, or rp2.get_rp2040_variant() == rp2.VARIANT_RP2040 for "
                "the variant-specific check. Removed in 2027.7.0."
            )
            self.data[_IS_RP2040_DEPRECATED_KEY] = True
        return self.is_rp2

    @property
    def is_bk72xx(self):
        return self.target_platform == PLATFORM_BK72XX

    @property
    def is_rtl87xx(self):
        return self.target_platform == PLATFORM_RTL87XX

    @property
    def is_ln882x(self):
        return self.target_platform == PLATFORM_LN882X

    @property
    def is_libretiny(self):
        return self.is_bk72xx or self.is_rtl87xx or self.is_ln882x

    @property
    def is_nrf52(self):
        return self.target_platform == PLATFORM_NRF52

    @property
    def is_stm32(self) -> bool:
        return self.target_platform == PLATFORM_STM32

    @property
    def is_host(self):
        return self.target_platform == PLATFORM_HOST

    @property
    def target_framework(self):
        return self.data[KEY_CORE][KEY_TARGET_FRAMEWORK]

    @property
    def framework_version(self) -> Version:
        """The version of the target platform's framework, set by the platform component."""
        return self.data[KEY_CORE][KEY_FRAMEWORK_VERSION]

    @property
    def using_arduino(self):
        return self.target_framework == "arduino"

    @property
    def using_toolchain_esp_idf(self):
        return self.toolchain == Toolchain.ESP_IDF

    @property
    def using_toolchain_platformio(self):
        return self.toolchain == Toolchain.PLATFORMIO

    @property
    def using_toolchain_sdk_nrf(self):
        return self.toolchain == Toolchain.SDK_NRF

    @property
    def using_toolchain_zephyr(self) -> bool:
        return self.toolchain == Toolchain.ZEPHYR

    @property
    def using_toolchain_arduino(self):
        """The native ESP8266 Arduino build toolchain (unlike
        ``using_arduino``, which is the target framework)."""
        return self.toolchain == Toolchain.ARDUINO

    @property
    def using_toolchain_host(self):
        """The native host build toolchain: the system compiler driven by
        ninja (the only toolchain the host platform serves)."""
        return self.toolchain == Toolchain.HOST

    @property
    def using_native_toolchain(self):
        """Whether the selected toolchain builds natively, without reading
        ``platformio.ini`` (see ``NATIVE_TOOLCHAINS`` in ``esphome.const``;
        keep its membership in sync with ``write_cpp_file``'s dispatch)."""
        return self.toolchain in NATIVE_TOOLCHAINS

    @property
    def using_zephyr(self):
        return self.target_framework == "zephyr"

    def add_job(self, func, *args, **kwargs) -> None:
        self.event_loop.add_job(func, *args, **kwargs)

    def flush_tasks(self) -> None:
        try:
            self.event_loop.flush_tasks()
        except RuntimeError as e:
            raise EsphomeError(str(e)) from e

    @staticmethod
    def _as_statement(expression) -> "Statement":
        from esphome.cpp_generator import Expression, Statement, statement

        if isinstance(expression, Expression):
            expression = statement(expression)
        if not isinstance(expression, Statement):
            raise ValueError(
                f"Add '{expression}' must be expression or statement, not {type(expression)}"
            )
        return expression

    def add(self, expression, prepend=False) -> "Statement":
        """Add an expression or statement to the main setup() block."""
        expression = self._as_statement(expression)
        if prepend:
            self.main_statements.insert(0, expression)
        else:
            self.main_statements.append(expression)
        _LOGGER.debug("Adding: %s", expression)
        return expression

    def add_global(self, expression, prepend=False) -> "Statement":
        expression = self._as_statement(expression)
        if prepend:
            self.global_statements.insert(0, expression)
        else:
            self.global_statements.append(expression)
        _LOGGER.debug("Adding global: %s", expression)
        return expression

    def add_global_after_includes(self, expression) -> "Statement":
        """Add a global after the user includes, for generated code that may use them."""
        expression = self._as_statement(expression)
        self.global_statements_after_includes.append(expression)
        _LOGGER.debug("Adding global after includes: %s", expression)
        return expression

    def add_library(self, library: Library):
        if not isinstance(library, Library):
            raise TypeError(
                f"Library {library} must be instance of Library, not {type(library)}"
            )

        if not library.name:
            raise ValueError(f"The library for {library.repository} must have a name")

        short_name = (
            library.name if "/" not in library.name else library.name.split("/")[-1]
        )

        if short_name not in self.platformio_libraries:
            _LOGGER.debug("Adding library: %s", library)
            self.platformio_libraries[short_name] = library
            return library

        self.platformio_libraries[short_name].reconcile_with(library)
        return self.platformio_libraries[short_name]

    def add_build_flag(self, build_flag: str) -> str:
        self.build_flags.add(build_flag)
        _LOGGER.debug("Adding build flag: %s", build_flag)
        return build_flag

    def add_cmake_arg(self, name: str, value: str) -> None:
        """Register a CMake variable for CMake-based toolchains.

        The value must not contain whitespace or quotes (the PlatformIO
        backend passes all args to CMake as a single space-joined string
        of ``-DNAME=VALUE`` pairs) or ``$`` (expanded by CMake on the
        ESP-IDF path but interpolated differently or passed through by
        PlatformIO).
        """
        if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name):
            raise ValueError(f"Invalid CMake arg name: {name!r}")
        if re.search(r"[\s\"'$]", value):
            raise ValueError(
                f"CMake arg {name} value {value!r} must not contain "
                "whitespace, quotes, or '$'"
            )
        old = self.cmake_args.get(name)
        if old is not None and old != value:
            _LOGGER.warning(
                "CMake arg %s already set to %s; overwriting with %s", name, old, value
            )
        self.cmake_args[name] = value
        _LOGGER.debug("Adding CMake arg: %s=%s", name, value)

    def add_cxx_build_flag(self, build_flag: str) -> str:
        self.cxx_build_flags.add(build_flag)
        _LOGGER.debug("Adding C++ build flag: %s", build_flag)
        return build_flag

    def add_build_unflag(self, build_unflag: str) -> None:
        # No warning for using_toolchain_arduino: the native ESP8266 build
        # honors build_unflags (token-level, matching PlatformIO).
        if self.using_toolchain_esp_idf or self.using_toolchain_sdk_nrf:
            # The native ESP-IDF and nRF52 build generators do not consume
            # build_unflags
            _LOGGER.warning(
                "Build unflag %s is ignored when building with the native "
                "'%s' toolchain",
                build_unflag,
                self.toolchain.value,
            )
        self.build_unflags.add(build_unflag)
        _LOGGER.debug("Adding build unflag: %s", build_unflag)

    def add_define(self, define):
        if isinstance(define, str):
            define = Define(define)
        elif isinstance(define, Define):
            pass
        else:
            raise ValueError(
                f"Define {define} must be string or Define, not {type(define)}"
            )
        self.defines.add(define)
        _LOGGER.debug("Adding define: %s", define)
        return define

    def add_platformio_option(
        self, key: str, value: str | list[str], *, replace: bool = False
    ) -> None:
        """Set a platformio.ini option; list values append to an existing list
        unless ``replace`` is True, which overwrites any existing value."""
        new_val = value
        old_val = self.platformio_options.get(key)
        if not replace and isinstance(old_val, list):
            assert isinstance(value, list)
            new_val = old_val + value
        self.platformio_options[key] = new_val

    def _get_variable_generator(self, id):
        while True:
            try:
                return self.variables[id]
            except KeyError:
                _LOGGER.debug("Waiting for variable %s (%r)", id, id)
                yield

    async def get_variable(self, id) -> "MockObj":
        if not isinstance(id, ID):
            raise ValueError(f"ID {id!r} must be of type ID!")
        # Fast path, check if already registered without awaiting
        if id in self.variables:
            return self.variables[id]
        return await _FakeAwaitable(self._get_variable_generator(id))

    def _get_variable_with_full_id_generator(self, id):
        while True:
            if (full_id := self.variable_ids.get(id.id)) is not None:
                return (full_id, self.variables[full_id])
            _LOGGER.debug("Waiting for variable %s", id)
            yield

    async def get_variable_with_full_id(self, id: ID) -> tuple[ID, "MockObj"]:
        if not isinstance(id, ID):
            raise ValueError(f"ID {id!r} must be of type ID!")
        return await _FakeAwaitable(self._get_variable_with_full_id_generator(id))

    def register_variable(self, id, obj):
        if id in self.variables:
            raise EsphomeError(f"ID {id} is already registered")
        _LOGGER.debug("Registered variable %s of type %s", id.id, id.type)
        self.variables[id] = obj
        self.variable_ids[id.id] = id

    def has_id(self, id):
        return id in self.variables

    def register_platform_component(self, platform_name: str, var) -> None:
        """Register a component for a platform and track its count.

        :param platform_name: The name of the platform (e.g., 'sensor', 'binary_sensor')
        :param var: The variable (component) being registered (currently unused but kept for future use)
        """
        self.platform_counts[platform_name] += 1

    def testing_ensure_platform_registered(self, platform_name: str) -> None:
        """Ensure a platform has at least one entity registered for testing.

        Used during C++ test builds to guarantee USE_* defines are emitted
        without needing a real component variable.
        """
        if not self.platform_counts[platform_name]:
            self.platform_counts[platform_name] = 1

    def register_controller(self, controller: "MockObj") -> None:
        """Register a controller that receives every entity state update."""
        self.data.setdefault(KEY_CONTROLLER_REGISTRY_CONTROLLERS, []).append(controller)

    @property
    def cpp_main_section(self) -> str:
        from esphome.cpp_generator import (
            ComponentMarker,
            IIFEUnsafeStatement,
            statement,
        )

        # Split main_statements at ComponentMarker sentinels and wrap each
        # component's group in an IIFE, sub-splitting at 50 statements so
        # a single heavy component (e.g. a sensor platform with many
        # filter registrations) can't blow the peak chunk frame.
        #
        # Two escape hatches control whether a component's group is safe
        # to sub-split:
        #
        # - IIFEUnsafeStatement (e.g. safe_mode's setup-scope `return`):
        #   the whole group must stay at setup() scope so the statement
        #   affects setup()'s control flow, not the lambda's. Emit flat.
        #
        # - Any statement that may declare a function-local: a bare
        #   ``{`` / ``}`` RawStatement (from ``cg.with_local_variable``,
        #   time's inline tz block, etc.), a direct ``RawExpression``
        #   passed to ``cg.add`` (raw bare-local or field-assignment
        #   emission like ``time::ParsedTimezone tz`` followed by
        #   ``tz.field = ...``), or a typed ``AssignmentExpression``
        #   (``cg.variable`` emitting ``Type id = rhs;``). Each signals
        #   "this group's body may contain bare names whose scope is the
        #   enclosing IIFE"; wrap the whole group in one IIFE with no
        #   sub-split so the declaration and any later references stay
        #   together.
        prefix: list[str] = []
        components: list[_ComponentGroup] = []
        current: list[str] = prefix
        group: _ComponentGroup | None = None
        for exp in self.main_statements:
            if isinstance(exp, ComponentMarker):
                group = _ComponentGroup()
                components.append(group)
                current = group.lines
                continue
            if group is not None:
                if isinstance(exp, IIFEUnsafeStatement):
                    group.unsafe = True
                if _emits_bare_local(exp):
                    group.no_split = True
            current.append(str(statement(exp)).rstrip())

        if not components:
            return "\n".join(prefix) + "\n\n"

        pieces: list[str] = list(prefix)
        for g in components:
            if g.unsafe:
                pieces.extend(g.lines)
            else:
                cap = None if g.no_split else IIFE_MAX_STATEMENTS
                pieces.extend(_wrap_in_iifes(g.lines, max_statements=cap))
        return "\n".join(pieces) + "\n\n"

    @property
    def cpp_global_section(self):
        from esphome.cpp_generator import statement

        global_code = []
        for exp in (*self.global_statements, *self.global_statements_after_includes):
            text = str(statement(exp))
            text = text.rstrip()
            global_code.append(text)
        return "\n".join(global_code) + "\n"


class AutoLoad(OrderedDict):
    pass


class EnumValue:
    """Special type used by ESPHome to mark enum values for cv.enum."""

    @property
    def enum_value(self):
        return getattr(self, "_enum_value", None)

    @enum_value.setter
    def enum_value(self, value):
        self._enum_value = value


CORE = EsphomeCore()


def core_data_accessor[T](key: str, factory: Callable[[], T]) -> Callable[[], T]:
    """Return a function giving ``CORE.data[key]``, created with ``factory`` on first use."""

    def get() -> T:
        if (data := CORE.data.get(key)) is not None:
            return data
        # setdefault keeps a first use racing in worker threads to one entry
        return CORE.data.setdefault(key, factory())

    return get
