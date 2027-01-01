from __future__ import annotations

from collections.abc import Callable, Generator, Iterator
from contextlib import contextmanager, suppress
from dataclasses import dataclass, field
import functools
import inspect
from io import BytesIO, TextIOBase, TextIOWrapper
from ipaddress import _BaseAddress, _BaseNetwork
import logging
import math
import os
from pathlib import Path
import re
from typing import Any, NamedTuple
import uuid

import yaml
from yaml import SafeLoader as PurePythonLoader
import yaml.constructor

try:
    from yaml import CSafeLoader as FastestAvailableSafeLoader
except ImportError:
    FastestAvailableSafeLoader = PurePythonLoader

from esphome import core
from esphome.config_helpers import Extend, Remove
from esphome.const import CONF_DEFAULTS
from esphome.core import (
    CORE,
    DocumentLocation,
    DocumentRange,
    EsphomeError,
    Lambda,
    MACAddress,
    TemperatureWithUnit,
    TimePeriod,
)
from esphome.expression import has_substitution_or_expression
from esphome.helpers import FALSY_BOOL_STRINGS, TRUTHY_BOOL_STRINGS, add_class_to_obj
from esphome.util import OrderedDict, filter_yaml_files

_LOGGER = logging.getLogger(__name__)

# Mostly copied from Home Assistant because that code works fine and
# let's not reinvent the wheel here

SECRET_YAML = "secrets.yaml"
SECRETS_FILE_ENV = "ESPHOME_SECRETS_FILE"
_SECRET_CACHE = {}
_SECRET_VALUES = {}
# Every !secret name the loader resolved; _SECRET_VALUES is keyed by value, so
# names sharing a value collide there.
_LOADED_SECRET_NAMES: set[str] = set()
# Set while a secret_values_registered context is active; the dumper records
# every emitted `!secret` name into it.
_EMITTED_SECRET_NAMES: set[str] | None = None
# Called with every file the YAML loader opens.
# Used by device-builder (esphome/device-builder), whose listener filters by
# thread because the hook is process-global; keep the name and the per-file
# ``Path`` signature. Not otherwise a supported API: use at your own risk.
load_listeners: list[Callable[[Path], None]] = []

DocumentPath = list[str | int]

# Key under CORE.data used to accumulate keys that a `<<` merge silently
# dropped. The warning is emitted later (see esphome.config.validate_config),
# because the esphome: option that suppresses it isn't known while parsing.
_MERGE_WARNINGS_KEY = "yaml_dropped_merge_keys"


def _record_dropped_merge_key(parent_file: Path, key: Any) -> None:
    """Record a mapping key that a ``<<`` merge silently dropped.

    Merge keys follow the YAML spec's shallow, first-wins semantics: a key that
    already exists in the mapping (or came from an earlier merge) is discarded
    rather than deep-merged the way ``packages:`` would combine it. We collect
    these so a single warning can be emitted once the config is loaded.
    """
    esp_range = getattr(key, "esp_range", None)
    location = str(esp_range.start_mark) if esp_range is not None else str(parent_file)
    CORE.data.setdefault(_MERGE_WARNINGS_KEY, []).append((str(key), location))


def take_dropped_merge_keys() -> list[tuple[str, str]]:
    """Return and clear the keys dropped during ``<<`` merges so far."""
    return CORE.data.pop(_MERGE_WARNINGS_KEY, [])


def _raise_invalid(message: str) -> None:
    from voluptuous import Invalid

    raise Invalid(message)


class _SecretNameMixin:
    """The ``!secret`` name a value was loaded from, kept per field because
    secrets that share a value collide in the value-keyed ``_SECRET_VALUES``.
    """

    __slots__ = ()

    @property
    def secret_name(self) -> str | None:
        # Slot-backed on SensitiveStr/Float, __dict__ elsewhere; None when unset.
        return getattr(self, "_secret_name", None)

    @secret_name.setter
    def secret_name(self, value: str | None) -> None:
        # pylint: disable=attribute-defined-outside-init,assigning-non-slot
        self._secret_name = value


class Sensitive(_SecretNameMixin):
    """Marker base for validated values masked in user-visible YAML output."""

    __slots__ = ()


class SensitiveStr(Sensitive, str):
    """Marker subclass for validated strings that should be masked in
    user-visible YAML output. ``cv.sensitive`` wraps validated values in this
    type so ``dump()`` can render them with ANSI conceal codes without
    needing a post-process regex.
    """

    __slots__ = ("_secret_name",)
    _secret_name: str | None


class SensitiveInt(Sensitive, int):
    """Marker subclass for integer credentials masked in user-visible YAML."""

    # No __slots__: CPython rejects non-empty slots on int subclasses, so the
    # secret name lives in the instance __dict__ here.
    _secret_name: str | None = None


class SensitiveFloat(Sensitive, float):
    """Marker subclass for a float credential (a password written as ``1234.5``)."""

    __slots__ = ("_secret_name",)
    _secret_name: str | None


class SensitiveHexInt(core.HexInt, SensitiveInt):
    """Keep hexadecimal formatting and code generation for sensitive integers."""


class ESPHomeDataBase(_SecretNameMixin):
    @property
    def esp_range(self):
        return getattr(self, "_esp_range", None)

    @property
    def content_offset(self):
        return getattr(self, "_content_offset", 0)

    @property
    def content_start(self) -> DocumentLocation:
        """Where the value's own text starts: the line after the marker for a block scalar."""
        start = self._esp_range.start_mark
        return DocumentLocation(
            start.document, start.line + self.content_offset, start.column
        )

    def from_node(self, node):
        # pylint: disable=attribute-defined-outside-init
        self._esp_range = DocumentRange.from_marks(node.start_mark, node.end_mark)
        # Only block scalars (| and >) start their content on the next line. A plain
        # scalar's style is "", which `in "|>"` would also match.
        if isinstance(node, yaml.ScalarNode) and node.style in ("|", ">"):
            self._content_offset = 1

    def from_database(self, database):
        # pylint: disable=attribute-defined-outside-init
        self._esp_range = database.esp_range
        self._content_offset = database.content_offset


class ESPLiteralValue:
    pass


def make_data_base(
    value, from_database: ESPHomeDataBase = None
) -> ESPHomeDataBase | Any:
    """Wrap a value in a ESPHomeDataBase object."""
    try:
        value = add_class_to_obj(value, ESPHomeDataBase)
        if from_database is not None:
            value.from_database(from_database)
        return value
    except TypeError:
        # Adding class failed, ignore error
        return value


def make_literal(value: Any) -> ESPLiteralValue | Any:
    """Wrap a value in an ESPLiteralValue object."""
    try:
        return add_class_to_obj(value, ESPLiteralValue)
    except TypeError:
        # Adding class failed, ignore error
        return value


def add_context(value: Any, context_vars: dict[str, Any] | None) -> Any:
    """Tags a list/string/dict value with context vars that must be applied to it and its children
    during the substitution pass. If no vars are given, no tagging is done.
    If the value is already tagged, the new context vars are merged with existing ones,
    with new vars taking precedence. Returns the value tagged with ConfigContext. Returns
    the original value if value is not a list/string/dict.

    Raises EsphomeError if a `defaults:` key is present but is not a mapping.
    """
    if isinstance(value, dict) and CONF_DEFAULTS in value:
        defaults = value.pop(CONF_DEFAULTS)
        if defaults is None:
            raise EsphomeError(
                f"'{CONF_DEFAULTS}' is empty; "
                f"remove the key or give it at least one value"
            )
        if not isinstance(defaults, dict):
            raise EsphomeError(
                f"'{CONF_DEFAULTS}' must be a key to value mapping, "
                f"got {type(defaults)}"
            )
        context_vars = {
            **defaults,
            **(context_vars or {}),
        }

    if isinstance(value, ConfigContext):
        value.set_context({**value.vars, **(context_vars or {})})
        return value

    if context_vars and isinstance(value, (dict, list, str, Lambda)):
        value = add_class_to_obj(value, ConfigContext)
        value.set_context(context_vars)
    return value


class ConfigContext:
    """This is a mixin class that holds substitution vars that should be applied
    to the tagged node and its children. During configuration loading, context vars can
    be added to nodes using `add_context` function, which applies the mixin storing
    the captured values and unevaluated expressions.
    The substitution pass then recreates the effective context by merging the context vars
    from this node and parent nodes.
    """

    @property
    def vars(self) -> dict[str, Any]:
        return self._context_vars

    def set_context(self, vars: dict[str, Any]) -> None:
        # pylint: disable=attribute-defined-outside-init
        self._context_vars = vars

    def copy_context_to_children(self) -> None:
        """Propagate context to children.

        isinstance(self, dict/list) works because ConfigContext is dynamically
        mixed into dict/list subclasses via add_class_to_obj in add_context().
        """
        if isinstance(self, dict):
            # pylint: disable=no-member
            tagged = {
                add_context(k, self.vars): add_context(v, self.vars)
                for k, v in self.items()
            }
            self.clear()
            self.update(tagged)
        elif isinstance(self, list):
            for i, item in enumerate(self):
                # pylint: disable=unsupported-assignment-operation
                self[i] = add_context(item, self.vars)


_UNSET = object()


class IncludeFile:
    """Deferred !include that is resolved during the substitution pass.

    Created during YAML parsing instead of loading the file immediately,
    allowing substitution variables to appear in the filename path
    (e.g. ``!include device-${platform}.yaml``) and in an optional condition.
    The actual file is loaded on the first call to ``load()``, and the result
    is cached. The client is responsible for testing the condition if needed.
    """

    def __init__(
        self,
        parent_file: Path,
        file: str,
        yaml_loader: Callable[[Path], Any],
        vars: dict[str, Any] | None = None,
        condition: bool | str | None = None,
    ) -> None:
        self.parent_file = parent_file
        # The raw include text may be a substitution/Jinja expression, so it
        # must never round-trip through Path(): on Windows, WindowsPath str()
        # rewrites "/" to "\", which Jinja then decodes as escapes like
        # "\b" -> backspace (issue #18545).
        self.file = file
        self.yaml_loader = yaml_loader
        self.vars = vars
        self.condition = condition
        self._content: Any = _UNSET

    def __repr__(self) -> str:
        return f"IncludeFile({self.file})"

    def load(self) -> Any:
        """Load and cache the included file content.

        Note: returns the cached mutable object on subsequent calls.
        Callers that need to modify the result should copy it first.
        """
        if self._content is not _UNSET:
            return self._content
        if self.has_unresolved_file():
            _raise_invalid(
                f"Cannot load include with unresolved substitutions: {self.file}"
            )
        self._content = self.yaml_loader(self.parent_file.parent / self.file)
        self._content = add_context(self._content, self.vars)
        return self._content

    def has_unresolved_file(self) -> bool:
        """Check if the filename contains substitution variables or Jinja expressions."""
        return has_substitution_or_expression(self.file)

    def should_load(self) -> bool:
        """Evaluates the condition and returns True if the file should be loaded."""
        if self.condition is None:
            return True
        if isinstance(self.condition, bool):
            return self.condition
        if self.has_unresolved_condition():
            _raise_invalid(
                f"Cannot evaluate include condition for '{self.file}' with unresolved substitutions: {self.condition}"
            )
        value = self.condition.lower()
        if value in TRUTHY_BOOL_STRINGS:
            return True
        if value not in FALSY_BOOL_STRINGS:
            _raise_invalid(
                f"Cannot convert include condition for '{self.file}' to a boolean, please use 'true' or 'false': {self.condition}"
            )
        return False

    def has_unresolved_condition(self) -> bool:
        """Check if the condition contains substitution variables or Jinja expressions."""
        return isinstance(self.condition, str) and has_substitution_or_expression(
            self.condition
        )

    def with_file(self, file: str) -> IncludeFile:
        """Clone this include with *file* as the filename."""
        return IncludeFile(
            self.parent_file,
            file,
            self.yaml_loader,
            vars=self.vars,
            condition=self.condition,
        )

    def with_condition(self, condition: bool | str | None) -> IncludeFile:
        """Clone this include with *condition* as the condition."""
        return IncludeFile(
            self.parent_file,
            self.file,
            self.yaml_loader,
            vars=self.vars,
            condition=condition,
        )


def _is_visible_path(rel: Path) -> bool:
    """Report whether no component of *rel* is hidden (``..`` stays valid)."""
    return all(part == ".." or _is_file_valid(part) for part in rel.parts)


def _glob_include_candidates(parent_dir: Path, pattern: str) -> list[Path]:
    """
    Expand a candidate glob under *parent_dir*, keeping hidden files out.

    An un-globbable pattern (absolute, or one the filesystem rejects) is
    skipped instead of crashing discovery.
    """
    try:
        found_paths = parent_dir.glob(pattern)
        return [
            rel
            for found in found_paths
            if _is_visible_path(rel := found.relative_to(parent_dir))
        ]
    except (NotImplementedError, ValueError) as err:
        _LOGGER.debug("Cannot glob include pattern %r: %s", pattern, err)
        return []
    except OSError as err:
        _LOGGER.warning("I/O error globbing include pattern %r: %s", pattern, err)
        return []


def _candidate_include_paths(include: IncludeFile) -> list[Path]:
    """Enumerate resolved files an expression-templated ``!include`` could select.

    Wildcard patterns from ``substitutions.include_candidate_patterns`` glob
    under the including file's directory with hidden files excluded (like
    ``!include_dir_*``); literal branch patterns are tried verbatim. Matches
    still carrying expression markers or pointing back at the including file
    are skipped.
    """
    # Deferred import — the substitutions component imports this module.
    from esphome.components.substitutions import include_candidate_patterns

    parent_dir = include.parent_file.parent
    parent_resolved = include.parent_file.resolve()
    candidates: list[Path] = []
    for pattern in include_candidate_patterns(include.file):
        if "*" in pattern:
            matches = sorted(_glob_include_candidates(parent_dir, pattern))
        else:
            matches = [Path(pattern)]
        for match in matches:
            if has_substitution_or_expression(str(match)):
                continue
            candidate = parent_dir / match
            if not candidate.is_file():
                continue
            resolved = candidate.resolve()
            if resolved == parent_resolved:
                continue
            candidates.append(resolved)
    return candidates


def _load_include_candidates(
    include: IncludeFile,
    *,
    warn_on_unresolved: bool,
    warn_on_load_error: bool,
    seen: set[int],
    expanded_paths: set[Path],
    keepalive: list[Any],
    result: ForceLoadResult,
) -> None:
    """Load every filesystem candidate for an unresolved ``IncludeFile``."""
    from voluptuous import Invalid

    log = _LOGGER.warning if warn_on_unresolved else _LOGGER.debug
    candidates = _candidate_include_paths(include)
    if not candidates:
        log(
            "Cannot resolve !include %s (referenced from %s) with substitutions in path",
            include.file,
            include.parent_file,
        )
        result.unresolved.append(str(include.file))
        return
    _LOGGER.debug(
        "Expanding !include %s (referenced from %s) to %d candidate file(s)",
        include.file,
        include.parent_file,
        len(candidates),
    )
    for candidate in candidates:
        if candidate in expanded_paths:
            continue
        expanded_paths.add(candidate)
        try:
            loaded = include.with_file(candidate.as_posix()).load()
        except (EsphomeError, Invalid) as err:
            # A real user error. The file stays tracked (the listener fires
            # before parsing); only its nested includes are missed.
            (_LOGGER.warning if warn_on_load_error else _LOGGER.debug)(
                "Failed to load candidate %s for !include %s: %s",
                candidate,
                include.file,
                err,
            )
            result.errors.append(f"{candidate}: {err}")
            continue
        # The throwaway IncludeFile is this tree's only owner; keep the tree
        # alive so ids recorded in ``seen`` stay unique for the traversal.
        keepalive.append(loaded)
        _force_load_include_files(
            loaded,
            warn_on_unresolved=warn_on_unresolved,
            warn_on_load_error=warn_on_load_error,
            _seen=seen,
            _expanded_paths=expanded_paths,
            _keepalive=keepalive,
            _result=result,
        )


# `!secret key`, quoted or not, also inside flow collections. A text scan, not a
# YAML parse, so it can also match comments; that errs toward more secrets.
_SECRET_REFERENCE_RE = re.compile(r"""!secret\s+['"]?([^\s'",\]}]+)""")


def find_secret_references(text: str) -> set[str]:
    """Return the ``!secret <key>`` names referenced in a YAML document text."""
    return {match.group(1) for match in _SECRET_REFERENCE_RE.finditer(text)}


class ForceLoadResult(NamedTuple):
    """Templated includes that matched no file, and includes that failed to load.

    Either being non-empty means the walk was incomplete.
    """

    unresolved: list[str]
    errors: list[str]


def force_load_include_files(
    obj: Any, *, warn_on_unresolved: bool = True, warn_on_load_error: bool = True
) -> ForceLoadResult:
    """Recursively resolve any deferred ``IncludeFile`` instances in a YAML tree.

    Nested ``!include`` returns a deferred ``IncludeFile`` that is only resolved
    later (substitution / packages pass). Callers that need every referenced
    file to actually load — bundle discovery, on-device YAML recovery — invoke
    this while a ``load_listeners`` callback is active so the underlying
    loader fires and records every reachable file.

    ``IncludeFile`` instances whose path contains unresolved substitution
    variables or Jinja expressions are expanded against the filesystem and
    every existing candidate file is loaded, so bundles ship all branches the
    expression could select. By default a warning is logged when no candidate
    exists; pass ``warn_on_unresolved=False`` (used by discovery paths that
    run on a fresh re-parse where substitutions haven't been applied yet) to
    demote it to a debug log. Callers that report ``errors`` themselves pass
    ``warn_on_load_error=False`` so load failures are not logged twice.
    """
    result = ForceLoadResult([], [])
    _force_load_include_files(
        obj,
        warn_on_unresolved=warn_on_unresolved,
        warn_on_load_error=warn_on_load_error,
        _result=result,
    )
    return result


def include_enabled(include: IncludeFile) -> bool:
    """False only for a statically false condition; an unresolved or malformed one
    still loads."""
    from voluptuous import Invalid

    try:
        return include.should_load()
    except Invalid:
        return True


def _force_load_include_files(
    obj: Any,
    *,
    warn_on_unresolved: bool = True,
    warn_on_load_error: bool = True,
    _seen: set[int] | None = None,
    _expanded_paths: set[Path] | None = None,
    _keepalive: list[Any] | None = None,
    _result: ForceLoadResult,
) -> None:
    """Walk for :func:`force_load_include_files`, adding to ``result``."""
    from voluptuous import Invalid

    if _seen is None:
        _seen = set()
    if _expanded_paths is None:
        _expanded_paths = set()
    if _keepalive is None:
        # ``_seen`` tracks ids, which is only safe while every traversed
        # object stays alive; candidate trees are otherwise freed between
        # loop iterations and CPython recycles their addresses, making a
        # fresh tree look already seen. Discovery is a one-shot operation,
        # so holding the parsed trees costs nothing.
        _keepalive = []

    if isinstance(obj, IncludeFile):
        if id(obj) in _seen:
            return
        _seen.add(id(obj))
        if not include_enabled(obj):
            return
        if obj.has_unresolved_file():
            _load_include_candidates(
                obj,
                warn_on_unresolved=warn_on_unresolved,
                warn_on_load_error=warn_on_load_error,
                seen=_seen,
                expanded_paths=_expanded_paths,
                keepalive=_keepalive,
                result=_result,
            )
            return
        try:
            loaded = obj.load()
        except (EsphomeError, Invalid) as err:
            (_LOGGER.warning if warn_on_load_error else _LOGGER.debug)(
                "Failed to load !include %s (referenced from %s): %s",
                obj.file,
                obj.parent_file,
                err,
            )
            _result.errors.append(f"{obj.file}: {err}")
            return
        _force_load_include_files(
            loaded,
            warn_on_unresolved=warn_on_unresolved,
            warn_on_load_error=warn_on_load_error,
            _seen=_seen,
            _expanded_paths=_expanded_paths,
            _keepalive=_keepalive,
            _result=_result,
        )
    elif isinstance(obj, dict):
        if id(obj) in _seen:
            return
        _seen.add(id(obj))
        for value in obj.values():
            _force_load_include_files(
                value,
                warn_on_unresolved=warn_on_unresolved,
                warn_on_load_error=warn_on_load_error,
                _seen=_seen,
                _expanded_paths=_expanded_paths,
                _keepalive=_keepalive,
                _result=_result,
            )
    elif isinstance(obj, (list, tuple)):
        if id(obj) in _seen:
            return
        _seen.add(id(obj))
        for item in obj:
            _force_load_include_files(
                item,
                warn_on_unresolved=warn_on_unresolved,
                warn_on_load_error=warn_on_load_error,
                _seen=_seen,
                _expanded_paths=_expanded_paths,
                _keepalive=_keepalive,
                _result=_result,
            )


@dataclass(slots=True)
class DiscoveredYamlFiles:
    """Result of :func:`discover_user_yaml_files`.

    ``files`` contains every resolved path the YAML loader touched while we
    were re-parsing the user's config; ``secrets`` is the subset whose
    *un-resolved* filename matched :data:`esphome.const.SECRETS_FILES` (so
    a ``secrets.yaml`` symlinked to a differently-named target is still
    flagged as secrets). ``files`` is incomplete when ``unresolved`` (templated
    include paths) or ``load_errors`` is non-empty. ``aliases`` maps a resolved
    path to every :func:`named_path` the YAML reached it by; ``links`` maps each
    directory symlink a path went through to its target. Neither covers files a
    templated include matched, nor links on a path through ``..``.
    """

    files: list[Path] = field(default_factory=list)
    secrets: set[Path] = field(default_factory=set)
    unresolved: list[str] = field(default_factory=list)
    load_errors: list[str] = field(default_factory=list)
    aliases: dict[Path, list[Path]] = field(default_factory=dict)
    links: dict[Path, Path] = field(default_factory=dict)


def named_path(path: Path) -> Path:
    """``path`` with its directory resolved but its own name kept: a symlinked file
    keeps its name, and ``..`` after a symlinked directory goes where the OS does."""
    path = Path(path)
    if os.name == "nt":  # Windows collapses `..` before it follows a directory link
        path = Path(os.path.normpath(path))
    return path.parent.resolve() / path.name


def discover_user_yaml_files(
    config_path: Path, clear_secrets: bool = True
) -> DiscoveredYamlFiles:
    """Fresh-re-parse ``config_path`` and report every file the YAML loader
    pulled in, plus which of them came in under a secrets filename or as
    ``$ESPHOME_SECRETS_FILE``.
    ``clear_secrets`` is passed to the load; False keeps the redaction
    registry of a configuration loaded earlier in the run.

    Does NOT run schema validation, substitutions, or package resolution — so
    component-internal YAML loaded by validators (LVGL helpers, dashboard
    imports, etc.) is *not* captured. Deferred ``!include`` references whose
    paths don't depend on substitutions are force-loaded here so they're
    captured too.

    Must run on a fresh parse because :meth:`IncludeFile.load` caches its
    result; on an already-resolved tree :meth:`load` returns without invoking
    the loader and the listener would not fire for the referenced files.
    """
    from esphome.const import SECRETS_FILES

    root = Path(config_path).absolute().parent
    override = secrets_file_override()
    secrets_override = override.resolve() if override is not None else None
    secrets: set[Path] = set()
    # Insertion ordered, so its keys are the loaded files in first-seen order.
    aliases: dict[Path, list[Path]] = {}
    links: dict[Path, Path] = {}

    def _on_load(fname: Path) -> None:
        fname = Path(fname).absolute()
        resolved = fname.resolve()
        if fname.name in SECRETS_FILES or resolved == secrets_override:
            secrets.add(resolved)
        names = aliases.setdefault(resolved, [])
        if (alias := named_path(fname)) not in names:
            names.append(alias)
        # The outermost directory symlink below the config directory; `..` after
        # one is the OS's call.
        if ".." not in fname.parts:
            for directory in reversed((fname.parent, *fname.parent.parents)):
                if (
                    directory.is_relative_to(root)
                    and directory != root
                    and directory.is_symlink()
                ):
                    links[directory] = directory.resolve()
                    break

    unresolved: list[str] = []
    load_listeners.append(_on_load)
    try:
        try:
            data = load_yaml(config_path, clear_secrets=clear_secrets)
        except EsphomeError as err:
            load_errors = [f"{config_path}: {err}"]
        else:
            unresolved, load_errors = force_load_include_files(
                data, warn_on_unresolved=False, warn_on_load_error=False
            )
    finally:
        load_listeners.remove(_on_load)

    # A `!secret` probe beside the including file is reported even when absent.
    files = [path for path in aliases if path.is_file()]
    return DiscoveredYamlFiles(
        files,
        secrets & set(files),
        unresolved,
        load_errors,
        {path: aliases[path] for path in files},
        links,
    )


def _add_data_ref(fn):
    @functools.wraps(fn)
    def wrapped(loader, node):
        res = fn(loader, node)
        # newer PyYAML versions use generators, resolve them
        if inspect.isgenerator(res):
            generator = res
            res = next(generator)
            # Let generator finish
            for _ in generator:
                pass
        # Fast mode keeps this per-node attribute check instead of a second
        # constructor table: measured, fast mode already parses within ~8%
        # of a raw CSafeLoader, so a parallel table isn't worth the
        # duplication (and undecorated constructors return generators with
        # different resolution ordering).
        if not loader.track_document_range:
            return res
        res = make_data_base(res)
        if isinstance(res, ESPHomeDataBase):
            res.from_node(node)
        return res

    return wrapped


_MAX_MERGE_INCLUDE_DEPTH = 10


def _resolve_merge_include(value: Any, node: yaml.Node, value_node: yaml.Node) -> Any:
    """Resolve an IncludeFile (and chains) and propagate context for merge key handling."""
    for _ in range(_MAX_MERGE_INCLUDE_DEPTH):
        if not isinstance(value, IncludeFile):
            break
        if value.has_unresolved_file():
            raise yaml.constructor.ConstructorError(
                "While constructing a mapping",
                node.start_mark,
                "Substitution in include filename with merge keys is not supported yet.",
                value_node.start_mark,
            )
        if value.has_unresolved_condition():
            raise yaml.constructor.ConstructorError(
                "While constructing a mapping",
                node.start_mark,
                "Substitution in include condition with merge keys is not supported yet.",
                value_node.start_mark,
            )
        value = value.load() if value.should_load() else {}
    else:
        raise yaml.constructor.ConstructorError(
            "While constructing a mapping",
            node.start_mark,
            f"Maximum include chain depth ({_MAX_MERGE_INCLUDE_DEPTH}) exceeded in merge key",
            value_node.start_mark,
        )
    if isinstance(value, ConfigContext):
        # Since the parent dict/list will disappear, propagate
        # context to children now to retain context vars
        value.copy_context_to_children()
    return value


class ESPHomeLoaderMixin:
    """Loader that tracks line numbers unless track_document_range is off."""

    def __init__(
        self,
        name: Path,
        yaml_loader: Callable[[Path], dict[str, Any]],
        *,
        track_document_range: bool,
    ) -> None:
        """Initialize the loader. See load_yaml for track_document_range."""
        self.name = name
        self.yaml_loader = yaml_loader
        self.track_document_range = track_document_range

    @_add_data_ref
    def construct_yaml_int(self, node):
        return super().construct_yaml_int(node)

    @_add_data_ref
    def construct_yaml_float(self, node):
        return super().construct_yaml_float(node)

    @_add_data_ref
    def construct_yaml_binary(self, node):
        return super().construct_yaml_binary(node)

    @_add_data_ref
    def construct_yaml_omap(self, node):
        return super().construct_yaml_omap(node)

    @_add_data_ref
    def construct_yaml_str(self, node):
        return super().construct_yaml_str(node)

    @_add_data_ref
    def construct_yaml_seq(self, node):
        return super().construct_yaml_seq(node)

    @_add_data_ref
    def construct_yaml_map(self, node: yaml.MappingNode) -> OrderedDict[str, Any]:
        """Traverses the given mapping node and returns a list of constructed key-value pairs."""
        assert isinstance(node, yaml.MappingNode)
        # A list of key-value pairs we find in the current mapping
        pairs = []
        # A list of key-value pairs we find while resolving merges ('<<' key), will be
        # added to pairs in a second pass
        merge_pairs = []
        # A dict of seen keys so far, used to alert the user of duplicate keys and checking
        # which keys to merge.
        # Value of dict items is the start mark of the previous declaration.
        seen_keys = {}

        for key_node, value_node in node.value:
            # merge key is '<<'
            is_merge_key = key_node.tag == "tag:yaml.org,2002:merge"
            # key has no explicit tag set
            is_default_tag = key_node.tag == "tag:yaml.org,2002:value"

            if is_default_tag:
                # Default tag for mapping keys is string
                key_node.tag = "tag:yaml.org,2002:str"

            if not is_merge_key:
                # base case, this is a simple key-value pair
                key = self.construct_object(key_node)
                value = self.construct_object(value_node)

                # Check if key is hashable
                try:
                    hash(key)
                except TypeError:
                    raise yaml.constructor.ConstructorError(
                        f'Invalid key "{key}" (not hashable)', key_node.start_mark
                    ) from None

                key = str(key)
                if self.track_document_range:
                    key = make_data_base(key)
                    key.from_node(key_node)

                # Check if it is a duplicate key
                if key in seen_keys:
                    raise yaml.constructor.ConstructorError(
                        f'Duplicate key "{key}"',
                        key_node.start_mark,
                        "NOTE: Previous declaration here:",
                        seen_keys[key],
                    )
                seen_keys[key] = key_node.start_mark

                # Add to pairs
                pairs.append((key, value))
                continue

            # This is a merge key, resolve value and add to merge_pairs
            value = self.construct_object(value_node)

            value = _resolve_merge_include(value, node, value_node)

            if isinstance(value, dict):
                # base case, copy directly to merge_pairs
                # direct merge, like "<<: {some_key: some_value}"
                merge_pairs.extend(value.items())
            elif isinstance(value, list):
                # sequence merge, like "<<: [{some_key: some_value}, {other_key: some_value}]"
                for item in value:
                    item = _resolve_merge_include(item, node, value_node)
                    if not isinstance(item, dict):
                        raise yaml.constructor.ConstructorError(
                            "While constructing a mapping",
                            node.start_mark,
                            f"Expected a mapping for merging, but found {type(item)}",
                            value_node.start_mark,
                        )
                    merge_pairs.extend(item.items())
            else:
                raise yaml.constructor.ConstructorError(
                    "While constructing a mapping",
                    node.start_mark,
                    f"Expected a mapping or list of mappings for merging, but found {type(value)}",
                    value_node.start_mark,
                )

        if merge_pairs:
            # We found some merge keys along the way, merge them into base pairs
            # https://yaml.org/type/merge.html
            # Construct a new merge set with values overridden by current mapping or earlier
            # sequence entries removed
            for key, value in merge_pairs:
                if key in seen_keys:
                    # key already in the current map or from an earlier merge sequence entry,
                    # do not override
                    #
                    # "... each of its key/value pairs is inserted into the current mapping,
                    # unless the key already exists in it."
                    #
                    # "If the value associated with the merge key is a sequence, then this sequence
                    #  is expected to contain mapping nodes and each of these nodes is merged in
                    #  turn according to its order in the sequence. Keys in mapping nodes earlier
                    #  in the sequence override keys specified in later mapping nodes."
                    #
                    # This is a silent shallow drop (unlike `packages:`, which deep-merges).
                    # Record it so a warning can be emitted after the config loads.
                    _record_dropped_merge_key(self.name, key)
                    continue
                pairs.append((key, value))
                # Add key node to seen keys, for sequence merge values.
                seen_keys[key] = None

        return OrderedDict(pairs)

    @_add_data_ref
    def construct_env_var(self, node: yaml.Node) -> str:
        args = node.value.split()
        if not args:
            raise yaml.MarkedYAMLError(
                "Environment variable tag requires a variable name", node.start_mark
            )
        # Check for a default value
        if len(args) > 1:
            return os.getenv(args[0], " ".join(args[1:]))
        if args[0] in os.environ:
            return os.environ[args[0]]
        raise yaml.MarkedYAMLError(
            f"Environment variable '{node.value}' not defined", node.start_mark
        )

    def _rel_path(self, *args: str) -> Path:
        return self.name.parent / Path(*args)

    @_add_data_ref
    def construct_secret(self, node: yaml.Node) -> str:
        try:
            if self.name == CORE.config_path:
                secrets = self.yaml_loader(main_secrets_path())
            else:
                secrets = self.yaml_loader(self._rel_path(SECRET_YAML))
        except EsphomeError as e:
            if self.name == CORE.config_path:
                raise e
            try:
                secrets = self.yaml_loader(main_secrets_path())
            except EsphomeError as er:
                raise EsphomeError(f"{e}\n{er}") from er

        if node.value not in secrets:
            raise yaml.MarkedYAMLError(
                f"Secret '{node.value}' not defined", node.start_mark
            )
        val = secrets[node.value]
        _SECRET_VALUES[str(val)] = node.value
        _LOADED_SECRET_NAMES.add(node.value)
        # _SECRET_VALUES is keyed by resolved value, so two secrets that share a
        # value collide there and the last one loaded wins. Record the name on
        # this field's own object too, so the dumper can emit each field's
        # original !secret reference instead of whichever name was loaded last.
        val = make_data_base(val)
        if isinstance(val, ESPHomeDataBase):
            val.secret_name = node.value
        return val

    @_add_data_ref
    def construct_include(self, node: yaml.Node) -> Any:
        from esphome.const import CONF_CONDITION, CONF_FILE, CONF_VARS

        def extract_fields(node):
            fields = self.construct_yaml_map(node)
            file = fields.get(CONF_FILE)
            if file is None:
                raise yaml.MarkedYAMLError("Must include 'file'", node.start_mark)
            if not isinstance(file, str):
                raise yaml.MarkedYAMLError(
                    "Include 'file' must be a string", node.start_mark
                )
            vars = fields.get(CONF_VARS)
            condition = fields.get(CONF_CONDITION)
            if condition is not None and not isinstance(condition, (bool, str)):
                raise yaml.MarkedYAMLError(
                    "Include 'condition' must be a boolean or string", node.start_mark
                )
            return file, vars, condition

        if isinstance(node, yaml.nodes.MappingNode):
            file, vars, condition = extract_fields(node)
        else:
            file, vars, condition = node.value, None, None

        return IncludeFile(
            self.name, file, self.yaml_loader, vars=vars, condition=condition
        )

    # Directory includes (!include_dir_*) load eagerly during YAML parsing
    # because their paths are directory names, not individual files, and
    # substitutions in directory paths are not supported.

    @_add_data_ref
    def construct_include_dir_list(self, node: yaml.Node) -> list[dict[str, Any]]:
        files = filter_yaml_files(find_files(self._rel_path(node.value), "*.yaml"))
        return [self.yaml_loader(f) for f in files]

    @_add_data_ref
    def construct_include_dir_merge_list(self, node: yaml.Node) -> list[dict[str, Any]]:
        files = filter_yaml_files(find_files(self._rel_path(node.value), "*.yaml"))
        merged_list = []
        for fname in files:
            loaded_yaml = self.yaml_loader(fname)
            if isinstance(loaded_yaml, list):
                merged_list.extend(loaded_yaml)
        return merged_list

    @_add_data_ref
    def construct_include_dir_named(
        self, node: yaml.Node
    ) -> OrderedDict[str, dict[str, Any]]:
        files = filter_yaml_files(find_files(self._rel_path(node.value), "*.yaml"))
        mapping = OrderedDict()
        paths: dict[str, Path] = {}
        for fname in files:
            filename = fname.stem
            if (first := paths.setdefault(filename, fname)) != fname:
                raise yaml.MarkedYAMLError(
                    f"!include_dir_named: {first} and {fname} both use the key "
                    f"'{filename}'; rename one of them",
                    node.start_mark,
                )
            mapping[filename] = self.yaml_loader(fname)
        return mapping

    @_add_data_ref
    def construct_include_dir_merge_named(
        self, node: yaml.Node
    ) -> OrderedDict[str, dict[str, Any]]:
        files = filter_yaml_files(find_files(self._rel_path(node.value), "*.yaml"))
        mapping = OrderedDict()
        for fname in files:
            loaded_yaml = self.yaml_loader(fname)
            if isinstance(loaded_yaml, dict):
                mapping.update(loaded_yaml)
        return mapping

    @_add_data_ref
    def construct_lambda(self, node: yaml.Node) -> Lambda:
        return Lambda(str(node.value))

    @_add_data_ref
    def construct_literal(self, node: yaml.Node) -> ESPLiteralValue:
        obj = None
        if isinstance(node, yaml.ScalarNode):
            obj = self.construct_scalar(node)
        elif isinstance(node, yaml.SequenceNode):
            obj = self.construct_sequence(node)
        elif isinstance(node, yaml.MappingNode):
            obj = self.construct_mapping(node)
        return make_literal(obj)

    @_add_data_ref
    def construct_extend(self, node: yaml.Node) -> Extend:
        return Extend(str(node.value))

    @_add_data_ref
    def construct_remove(self, node: yaml.Node) -> Remove:
        return Remove(str(node.value))


class ESPHomeLoader(ESPHomeLoaderMixin, FastestAvailableSafeLoader):
    """C-accelerated loader; see ESPHomeLoaderMixin."""

    def __init__(
        self,
        stream: TextIOBase | BytesIO,
        name: Path,
        yaml_loader: Callable[[Path], dict[str, Any]],
        *,
        track_document_range: bool,
    ) -> None:
        FastestAvailableSafeLoader.__init__(self, stream)
        ESPHomeLoaderMixin.__init__(
            self, name, yaml_loader, track_document_range=track_document_range
        )


class ESPHomePurePythonLoader(ESPHomeLoaderMixin, PurePythonLoader):
    """Pure-Python loader with readable errors; see ESPHomeLoaderMixin."""

    def __init__(
        self,
        stream: TextIOBase | BytesIO,
        name: Path,
        yaml_loader: Callable[[Path], dict[str, Any]],
        *,
        track_document_range: bool,
    ) -> None:
        PurePythonLoader.__init__(self, stream)
        ESPHomeLoaderMixin.__init__(
            self, name, yaml_loader, track_document_range=track_document_range
        )


for _loader in (ESPHomeLoader, ESPHomePurePythonLoader):
    _loader.add_constructor("tag:yaml.org,2002:int", _loader.construct_yaml_int)
    _loader.add_constructor("tag:yaml.org,2002:float", _loader.construct_yaml_float)
    _loader.add_constructor("tag:yaml.org,2002:binary", _loader.construct_yaml_binary)
    _loader.add_constructor("tag:yaml.org,2002:omap", _loader.construct_yaml_omap)
    _loader.add_constructor("tag:yaml.org,2002:str", _loader.construct_yaml_str)
    _loader.add_constructor("tag:yaml.org,2002:seq", _loader.construct_yaml_seq)
    _loader.add_constructor("tag:yaml.org,2002:map", _loader.construct_yaml_map)
    _loader.add_constructor("!env_var", _loader.construct_env_var)
    _loader.add_constructor("!secret", _loader.construct_secret)
    _loader.add_constructor("!include", _loader.construct_include)
    _loader.add_constructor("!include_dir_list", _loader.construct_include_dir_list)
    _loader.add_constructor(
        "!include_dir_merge_list", _loader.construct_include_dir_merge_list
    )
    _loader.add_constructor("!include_dir_named", _loader.construct_include_dir_named)
    _loader.add_constructor(
        "!include_dir_merge_named", _loader.construct_include_dir_merge_named
    )
    _loader.add_constructor("!lambda", _loader.construct_lambda)
    _loader.add_constructor("!literal", _loader.construct_literal)
    _loader.add_constructor("!extend", _loader.construct_extend)
    _loader.add_constructor("!remove", _loader.construct_remove)


def load_yaml(
    fname: Path, clear_secrets: bool = True, *, track_document_range: bool = True
) -> Any:
    """Load a YAML file.

    track_document_range=False skips wrapping every node in an
    ESPHomeDataBase subclass carrying its source range. That metadata
    serves validation error messages and lambda source locations in
    generated code; callers that neither validate nor generate code (the
    upload/logs fast path re-reading the validated config cache) can skip
    it, roughly halving parse time.
    """
    if clear_secrets:
        _SECRET_VALUES.clear()
        _SECRET_CACHE.clear()
        _LOADED_SECRET_NAMES.clear()
    return _load_yaml_internal(fname, track_document_range=track_document_range)


def _load_yaml_internal(fname: Path, *, track_document_range: bool = True) -> Any:
    """Load a YAML file."""
    for listener in tuple(load_listeners):
        listener(fname)
    try:
        with fname.open(encoding="utf-8") as f_handle:
            res = parse_yaml(fname, f_handle, track_document_range=track_document_range)
    except (UnicodeDecodeError, OSError) as err:
        raise EsphomeError(f"Error reading file {fname}: {err}") from err
    return res


def _resolve_include(res: Any) -> Any:
    # A document that is just `!include` parses to a deferred IncludeFile; resolve it so
    # every parse_yaml caller, including the VS Code and ACE loaders, gets the final content.
    if isinstance(res, IncludeFile):
        res = res.load() if res.should_load() else {}
    return res


_FAST_YAML_LOADER = functools.partial(_load_yaml_internal, track_document_range=False)


def parse_yaml(
    file_name: Path,
    file_handle: TextIOWrapper,
    yaml_loader=None,
    *,
    track_document_range: bool = True,
    resolve_document_include: bool = True,
) -> Any:
    """Parse a YAML file.

    resolve_document_include=False keeps a document that is one ``!include``
    as the deferred IncludeFile, with its ``vars`` and ``condition``.
    """
    if yaml_loader is None:
        # Nested loads (!include, !secret, !include_dir_*) inherit the
        # same tracking mode.
        yaml_loader = _load_yaml_internal if track_document_range else _FAST_YAML_LOADER
    elif not track_document_range:
        # A caller-supplied loader would silently revert nested loads to
        # tracked mode; reject the combination instead of half-applying it.
        raise ValueError("track_document_range=False requires the default yaml_loader")
    try:
        res = _load_yaml_internal_with_type(
            ESPHomeLoader,
            file_name,
            file_handle,
            yaml_loader,
            track_document_range=track_document_range,
        )
    except EsphomeError:
        # Loading failed, so we now load with the Python loader which has more
        # readable exceptions
        # Rewind the stream so we can try again
        file_handle.seek(0, 0)
        res = _load_yaml_internal_with_type(
            ESPHomePurePythonLoader,
            file_name,
            file_handle,
            yaml_loader,
            track_document_range=track_document_range,
        )
    # Resolved after the fallback so a failed first parse never loads the include twice
    return _resolve_include(res) if resolve_document_include else res


def _load_yaml_internal_with_type(
    loader_type: type[ESPHomeLoader | ESPHomePurePythonLoader],
    fname: Path,
    content: TextIOWrapper,
    yaml_loader: Callable[[Path], dict[str, Any]],
    *,
    track_document_range: bool,
) -> Any:
    """Load a YAML file.

    Supports an optional leading YAML frontmatter document: when the file
    contains two YAML documents separated by ``---``, the first document is
    treated as metadata and stored in :attr:`CORE.frontmatter` keyed by the
    resolved file path, while the second document is returned as the actual
    configuration. Frontmatter is ignored by config validation and code
    generation.
    """
    loader = loader_type(
        content, fname, yaml_loader, track_document_range=track_document_range
    )
    try:
        documents: list[Any] = []
        while loader.check_data():
            documents.append(loader.get_data())
        if len(documents) > 2:
            raise EsphomeError(
                f"YAML file '{fname}' contains {len(documents)} documents but "
                f"at most two are supported (an optional frontmatter document "
                f"followed by the configuration)."
            )
        if len(documents) == 2:
            frontmatter = documents[0]
            config = documents[1]
            if frontmatter is not None:
                CORE.frontmatter[Path(fname).resolve()] = frontmatter
            return config if config is not None else OrderedDict()
        if len(documents) == 1:
            return documents[0] or OrderedDict()
        return OrderedDict()
    except yaml.YAMLError as exc:
        raise EsphomeError(exc) from exc
    finally:
        loader.dispose()


def registered_secret_names() -> set[str]:
    """Names of all ``!secret`` keys the loader has seen since the last clear."""
    return set(_LOADED_SECRET_NAMES)


def registered_secret_values() -> dict[str, str]:
    """Each registered secret value mapped to its ``!secret`` name."""
    return dict(_SECRET_VALUES)


@contextmanager
def secret_values_registered(values: dict[str, str]) -> Generator[set[str]]:
    """Make :func:`dump` write these values as ``!secret <name>`` while active.

    Real secrets already registered win. Yields the set of ``!secret`` names the
    dumper emits. A wrapped value (``!extend``, ``!remove``, ``!include``) loses its
    tag rather than leaking.
    """
    global _EMITTED_SECRET_NAMES  # noqa: PLW0603
    added = {v: n for v, n in values.items() if v not in _SECRET_VALUES}
    _SECRET_VALUES.update(added)
    outer = _EMITTED_SECRET_NAMES
    emitted: set[str] = set()
    _EMITTED_SECRET_NAMES = emitted
    try:
        yield emitted
    finally:
        _EMITTED_SECRET_NAMES = outer
        if outer is not None:
            outer |= emitted
        # Only drop mappings this context still owns; a real !secret loaded
        # meanwhile may have registered the same value under its own name.
        for value, name in added.items():
            if _SECRET_VALUES.get(value) == name:
                del _SECRET_VALUES[value]


def dump(
    dict_,
    show_secrets=False,
    sort_keys=False,
    relative_to: Path | None = None,
    data_dir: Path | None = None,
):
    """Dump YAML to a string and remove null.

    When ``relative_to`` is given, Path values are dumped relative to that
    directory (POSIX form) so the output is machine independent; Path values
    under ``data_dir`` are then dumped as ``.esphome/<rest>``. ``data_dir``
    has no effect unless ``relative_to`` is also given.
    """
    if show_secrets:
        _SECRET_VALUES.clear()
        _SECRET_CACHE.clear()
        _LOADED_SECRET_NAMES.clear()

    # Per-call subclass so the flags don't leak across calls.
    # (``_SECRET_VALUES`` / ``_SECRET_CACHE`` remain module globals; YAML
    # processing is single-threaded today, so this isolates only the flags.)
    class _Dumper(ESPHomeDumper):
        _redact_sensitive = not show_secrets
        _show_secrets = show_secrets
        _relative_to = relative_to
        _data_dir = data_dir

    return yaml.dump(
        dict_,
        default_flow_style=False,
        allow_unicode=True,
        Dumper=_Dumper,
        sort_keys=sort_keys,
    )


def _is_file_valid(name: str) -> bool:
    """Decide if a file is valid."""
    return not name.startswith(".")


def find_files(directory: Path, pattern: str) -> Iterator[Path]:
    """Recursively find files in a directory matching *pattern*, skipping hidden entries."""
    for root, dirs, files in os.walk(directory):
        dirs[:] = sorted(d for d in dirs if _is_file_valid(d))
        for f in sorted(files):
            filename = Path(f)
            if _is_file_valid(f) and filename.match(pattern):
                filename = Path(root) / filename
                yield filename


def secrets_file_override() -> Path | None:
    """The file ``$ESPHOME_SECRETS_FILE`` names, or None when it is unset.
    A relative path is taken from the working directory."""
    if value := os.environ.get(SECRETS_FILE_ENV):
        return Path(value).absolute()
    return None


def main_secrets_path() -> Path:
    """The main configuration's secrets file: ``$ESPHOME_SECRETS_FILE`` when
    set, else the secrets.yaml in the main configuration's folder."""
    return secrets_file_override() or CORE.config_path.parent / SECRET_YAML


def secrets_path_for(document: Path) -> Path:
    """The secrets file a ``!secret`` in ``document`` resolves against: the
    main one for the main config, else the secrets.yaml beside the document
    when it loads, else the main one, the way construct_secret falls back."""
    beside = document.parent / SECRET_YAML
    if document == CORE.config_path:
        return main_secrets_path()
    try:
        load_yaml(beside, clear_secrets=False, track_document_range=False)
    except EsphomeError:
        return main_secrets_path()
    return beside


def secret_name_of(value: Any) -> str | None:
    """The per-field ``!secret`` name recorded on *value*, if it has one.

    Duck-typed on purpose: re-imported yaml_util copies (test suite, add-ons)
    have their own class objects but the same ``secret_name`` accessor.
    """
    return getattr(value, "secret_name", None)


def is_secret(value):
    # A per-field name recorded by construct_secret (and preserved across
    # cv.sensitive re-wrapping) wins over the value-keyed _SECRET_VALUES,
    # which collides when two secrets share a value.
    name = secret_name_of(value)
    if name is not None:
        return name
    try:
        return _SECRET_VALUES[str(value)]
    except (KeyError, ValueError):
        return None


def _path_doc(item: Any) -> str | None:
    """Return the source document name if *item* carries location info."""
    if isinstance(item, ESPHomeDataBase) and (r := item.esp_range) is not None:
        return r.start_mark.document
    return None


def _fmt_mark(loc: Any) -> str:
    """Render a DocumentLocation as a 1-based 'file line:col' string."""
    return f"{loc.document} {loc.line + 1}:{loc.column + 1}"


def _obj_loc(obj: Any) -> str:
    """Return formatted source location for *obj*, or '' if it has none."""
    if isinstance(obj, ESPHomeDataBase) and (r := obj.esp_range) is not None:
        return _fmt_mark(r.start_mark)
    return ""


def _fmt_segment(seg: list, sep: str = "->") -> str:
    """Format a path segment, rendering integers as [n] subscripts."""
    parts: list[str] = []
    for item in seg:
        if isinstance(item, int):
            if parts:
                parts[-1] = f"{parts[-1]}[{item}]"
            else:
                parts.append(f"[{item}]")
        else:
            parts.append(str(item))
    return sep.join(parts)


def _split_into_frames(
    path: DocumentPath,
) -> list[tuple[list, str]]:
    """Group *path* into per-file frames at include boundaries.

    A "frame" is the slice of the path that belongs to one source document.
    Each path item is either:

      * a **located key** — has an ``ESPHomeDataBase`` source mark; this is
        what tells us which document owns the surrounding keys.
      * an **integer** — a list subscript; always attaches to the open frame
        (renders as ``foo[3]`` on the previous name).
      * an **unlocated string** — a key with no source mark (e.g. constants
        like ``CONF_PACKAGES``); it describes the parent of the *next* file,
        so it migrates to the next frame when the document changes.

    Returns a list of ``(items, "file line:col")`` tuples in walk order
    (outermost frame first).
    """
    frames: list[tuple[list, str]] = []
    open_frame: list = []
    next_frame_keys: list = []  # unlocated strings buffered for the next frame
    open_doc: str | None = None
    open_loc = ""

    for item in path:
        doc = _path_doc(item)
        if doc is None:
            # Ints subscript the open frame's last name; everything else
            # (strings, or leading ints with no open frame) is buffered for
            # the next frame.
            if isinstance(item, int) and open_doc is not None:
                open_frame.append(item)
            else:
                next_frame_keys.append(item)
            continue
        if open_doc is not None and doc != open_doc:
            # Crossed an include boundary: close the open frame.
            frames.append((open_frame, open_loc))
            open_frame = []
        open_frame.extend(next_frame_keys)
        next_frame_keys.clear()
        open_frame.append(item)
        open_doc = doc
        open_loc = _fmt_mark(item.esp_range.start_mark)

    if open_doc is not None:
        # Trailing buffered keys belong to the innermost (last) frame.
        open_frame.extend(next_frame_keys)
        frames.append((open_frame, open_loc))
    return frames


def format_path(path: DocumentPath, current_obj: Any) -> str:
    """Build a human-readable include stack from a config path.

    Each YAML key in *path* that carries an ``ESPHomeDataBase`` ``esp_range``
    reveals which file it came from.  When the source document changes between
    consecutive such keys, that is an include boundary.  The path is split
    into per-file frames and formatted innermost-first, e.g.::

        In: packages->roam in common/package/wifi.yaml 26:10
          Included from packages->net in common/hardware.yaml 44:2
          Included from packages->device in my_project.yaml 11:2

    The innermost ``In:`` line uses the location from *current_obj* when
    available (the value that triggered the error) for extra precision.
    """
    frames = _split_into_frames(path)
    obj_loc = _obj_loc(current_obj)

    if not frames:
        # No source info anywhere in the path: render as a flat path,
        # using current_obj's location if it happens to have one.
        suffix = f" in {obj_loc}" if obj_loc else ""
        return f"In: {_fmt_segment(path)}{suffix}"

    inner_seg, inner_loc = frames[-1]
    lines = [f"In: {_fmt_segment(inner_seg)} in {obj_loc or inner_loc}"]
    for seg, loc in reversed(frames[:-1]):
        lines.append(f"  Included from {_fmt_segment(seg)} in {loc}")
    return "\n".join(lines)


class ESPHomeDumper(yaml.SafeDumper):
    # Defaults for the base class; per-call subclass in ``dump()`` overrides.
    # When True, ``represent_sensitive`` wraps values in ANSI conceal codes.
    _redact_sensitive: bool = False
    # When True the dump shows resolved secret values; per-field secret
    # names must not re-introduce !secret references (CORE.config_hash
    # hashes the resolved content, not the references).
    _show_secrets: bool = False
    # When set, ``represent_path`` dumps Path values relative to this
    # directory (in POSIX form) so the output does not depend on where the
    # config lives on the machine that produced it.
    _relative_to: Path | None = None
    # Paths under this directory are dumped as ``.esphome/<rest>`` so the
    # add-on's ``/data`` mount matches the CLI layout.
    _data_dir: Path | None = None

    def _is_secret(self, value):
        if self._show_secrets:
            return None
        return is_secret(value)

    def represent_mapping(self, tag, mapping, flow_style=None):
        value = []
        node = yaml.MappingNode(tag, value, flow_style=flow_style)
        if self.alias_key is not None:
            self.represented_objects[self.alias_key] = node
        best_style = True
        if hasattr(mapping, "items"):
            mapping = list(mapping.items())
        if self.sort_keys:
            with suppress(TypeError):
                mapping = sorted(mapping)
        for item_key, item_value in mapping:
            node_key = self.represent_data(item_key)
            node_value = self.represent_data(item_value)
            if not (isinstance(node_key, yaml.ScalarNode) and not node_key.style):
                best_style = False
            if not (isinstance(node_value, yaml.ScalarNode) and not node_value.style):
                best_style = False
            value.append((node_key, node_value))
        if flow_style is None:
            if self.default_flow_style is not None:
                node.flow_style = self.default_flow_style
            else:
                node.flow_style = best_style
        return node

    def represent_secret(self, value):
        name = is_secret(value)
        if _EMITTED_SECRET_NAMES is not None:
            _EMITTED_SECRET_NAMES.add(name)
        return self.represent_scalar(tag="!secret", value=name)

    def represent_stringify(self, value):
        if self._is_secret(value):
            return self.represent_secret(value)
        return self.represent_scalar(tag="tag:yaml.org,2002:str", value=str(value))

    def represent_path(self, value: Path) -> yaml.ScalarNode:
        if self._relative_to is not None:
            # Normalize both sides lexically (no symlink resolution) so ".."
            # segments do not defeat the prefix match, and walk up so files
            # referenced outside the anchor directory stay relative too. A
            # path that still cannot be relativized (e.g. a different drive)
            # keeps its POSIX form so separators stay stable across OSes.
            path = Path(os.path.normpath(value))
            # Checked first: the default data dir sits inside the config dir.
            if self._data_dir is not None and path.is_relative_to(
                data_dir := os.path.normpath(self._data_dir)
            ):
                rel = Path(".esphome") / path.relative_to(data_dir)
                return self.represent_stringify(rel.as_posix())
            with suppress(ValueError):
                path = path.relative_to(
                    os.path.normpath(self._relative_to), walk_up=True
                )
            return self.represent_stringify(path.as_posix())
        return self.represent_stringify(value)

    def represent_sensitive(self, value: Sensitive) -> yaml.ScalarNode:
        # Only the redact-and-not-a-secret branch is unique to sensitive
        # values; otherwise use the plain string/integer representer to
        # preserve ``!secret`` references and scalar types. Conceal sequence
        # is emitted as literal ``\033`` text (not actual ESC bytes) so the
        # output matches the prior regex format and device-builder's
        # ``\033[8m...\033[28m`` parser keeps working.
        if self._redact_sensitive and not self._is_secret(value):
            return self.represent_scalar(
                tag="tag:yaml.org,2002:str",
                value=f"\\033[8m{value}\\033[28m",
            )
        # MRO dispatch picks this representer over represent_int, so
        # integers have to be forwarded explicitly.
        if isinstance(value, int):
            return self.represent_int(value)
        if isinstance(value, float):
            return self.represent_float(value)
        return self.represent_stringify(value)

    # pylint: disable=arguments-renamed
    def represent_bool(self, value):
        return self.represent_scalar(
            "tag:yaml.org,2002:bool", "true" if value else "false"
        )

    # pylint: disable=arguments-renamed
    def represent_int(self, value):
        if self._is_secret(value):
            return self.represent_secret(value)
        return self.represent_scalar(tag="tag:yaml.org,2002:int", value=str(value))

    # pylint: disable=arguments-renamed
    def represent_float(self, value):
        if self._is_secret(value):
            return self.represent_secret(value)
        if math.isnan(value):
            value = ".nan"
        elif math.isinf(value):
            value = ".inf" if value > 0 else "-.inf"
        else:
            value = str(repr(value)).lower()
            # Note that in some cases `repr(data)` represents a float number
            # without the decimal parts.  For instance:
            #   >>> repr(1e17)
            #   '1e17'
            # Unfortunately, this is not a valid float representation according
            # to the definition of the `!!float` tag.  We fix this by adding
            # '.0' before the 'e' symbol.
            if "." not in value and "e" in value:
                value = value.replace("e", ".0e", 1)
        return self.represent_scalar(tag="tag:yaml.org,2002:float", value=value)

    def represent_lambda(self, value):
        # The wrapper carries the per-field secret name; its str() is the lambda body
        if self._is_secret(value):
            return self.represent_secret(value)
        return self.represent_scalar(tag="!lambda", value=value.value, style="|")

    def represent_data(self, data):
        # str, dict and list precede the ESPLiteralValue mixin in the MRO.
        if isinstance(data, ESPLiteralValue):
            # Not aliased, so the enclosing container's alias entry stays its own
            self.alias_key = None
            return self.represent_literal(data)
        return super().represent_data(data)

    def represent_literal(self, value: ESPLiteralValue) -> yaml.Node:
        if isinstance(value, dict):
            return self.represent_mapping("!literal", value)
        if isinstance(value, list):
            return self.represent_sequence("!literal", value)
        if self._is_secret(value):
            return self._represent_tagged_secret("!literal", value)
        return self.represent_scalar(tag="!literal", value=str(value))

    def _represent_tagged_secret(self, tag: str, value: Any) -> yaml.ScalarNode:
        # Writing the secret beats leaking the value, but the tag is lost, so
        # the dumped config no longer means the same thing when loaded back.
        _LOGGER.warning(
            "%s value matches secret '%s'; written as !secret, dropping the %s tag",
            tag,
            is_secret(value),
            tag,
        )
        return self.represent_secret(value)

    def represent_extend(self, value):
        # Consult is_secret like the other scalar representers so a payload
        # equal to a registered secret is never written out in cleartext.
        if self._is_secret(value.value):
            return self._represent_tagged_secret("!extend", value.value)
        return self.represent_scalar(tag="!extend", value=value.value)

    def represent_remove(self, value):
        if self._is_secret(value.value):
            return self._represent_tagged_secret("!remove", value.value)
        return self.represent_scalar(tag="!remove", value=value.value)

    def represent_include_file(self, value):
        if value.vars or value.condition is not None:
            # The mapping values route through the regular representers,
            # which already consult is_secret.
            mapping = {"file": value.file}
            if value.vars:
                mapping["vars"] = value.vars
            if value.condition is not None:
                mapping["condition"] = value.condition
            return self.represent_mapping(
                tag="!include", mapping=mapping, flow_style=False
            )
        if self._is_secret(value.file):
            return self._represent_tagged_secret("!include", value.file)
        return self.represent_scalar(tag="!include", value=value.file)

    def represent_id(self, value):
        if self._is_secret(value.id):
            return self.represent_secret(value.id)
        return self.represent_stringify(value.id)

    # The below override configures this dumper to indent output YAML properly:
    def increase_indent(self, flow=False, indentless=False):
        return super().increase_indent(flow, False)


# Mirrored by compiled_config._json_default: a new representer that keeps a
# type round-trippable (like Lambda's) needs a sentinel there too.
ESPHomeDumper.add_multi_representer(
    dict, lambda dumper, value: dumper.represent_mapping("tag:yaml.org,2002:map", value)
)
ESPHomeDumper.add_multi_representer(
    list,
    lambda dumper, value: dumper.represent_sequence("tag:yaml.org,2002:seq", value),
)
ESPHomeDumper.add_multi_representer(bool, ESPHomeDumper.represent_bool)
ESPHomeDumper.add_multi_representer(str, ESPHomeDumper.represent_stringify)
# MRO-walked dispatch; Sensitive precedes str and int in every marker's MRO.
ESPHomeDumper.add_multi_representer(Sensitive, ESPHomeDumper.represent_sensitive)
ESPHomeDumper.add_multi_representer(int, ESPHomeDumper.represent_int)
ESPHomeDumper.add_multi_representer(float, ESPHomeDumper.represent_float)
ESPHomeDumper.add_multi_representer(_BaseAddress, ESPHomeDumper.represent_stringify)
ESPHomeDumper.add_multi_representer(_BaseNetwork, ESPHomeDumper.represent_stringify)
ESPHomeDumper.add_multi_representer(MACAddress, ESPHomeDumper.represent_stringify)
ESPHomeDumper.add_multi_representer(TimePeriod, ESPHomeDumper.represent_stringify)
# Dumped as written, unit included, so `esphome config` output validates again
ESPHomeDumper.add_multi_representer(
    TemperatureWithUnit, ESPHomeDumper.represent_stringify
)
ESPHomeDumper.add_multi_representer(Lambda, ESPHomeDumper.represent_lambda)
ESPHomeDumper.add_multi_representer(Extend, ESPHomeDumper.represent_extend)
ESPHomeDumper.add_multi_representer(Remove, ESPHomeDumper.represent_remove)
ESPHomeDumper.add_multi_representer(core.ID, ESPHomeDumper.represent_id)
ESPHomeDumper.add_multi_representer(uuid.UUID, ESPHomeDumper.represent_stringify)
ESPHomeDumper.add_multi_representer(Path, ESPHomeDumper.represent_path)
ESPHomeDumper.add_multi_representer(IncludeFile, ESPHomeDumper.represent_include_file)
