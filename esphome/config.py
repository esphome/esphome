from __future__ import annotations

import abc
from collections.abc import Iterator
from contextlib import contextmanager, suppress
import contextvars
import copy
import heapq
import logging
import re
from typing import TYPE_CHECKING, Any

import voluptuous as vol
import yaml

from esphome import core, loader, pins, yaml_util
from esphome.components.substitutions import do_substitution_pass
from esphome.config_helpers import Extend, Remove, merge_config
import esphome.config_validation as cv
from esphome.const import (
    CONF_ESPHOME,
    CONF_EXTERNAL_COMPONENTS,
    CONF_ID,
    CONF_MERGE_WARNINGS,
    CONF_MIN_VERSION,
    CONF_PACKAGES,
    CONF_PLATFORM,
    CONF_SUBSTITUTIONS,
    ErrorFormat,
)
from esphome.core import CORE, DocumentLocation, DocumentRange, EsphomeError

# `esphome.core.config` is imported lazily at its two use sites below.
# It pulls in `esphome.automation` and `esphome.config_validation`, which
# dominate `esphome.__main__` startup cost when loaded eagerly here.
import esphome.final_validate as fv
from esphome.helpers import indent
from esphome.loader import ComponentManifest, get_component, get_platform
from esphome.log import AnsiFore, color
from esphome.types import ConfigFragmentType, ConfigType
from esphome.util import OrderedDict, safe_print
from esphome.voluptuous_schema import ExtraKeysInvalid, KeyInvalid
from esphome.yaml_util import ESPHomeDataBase, ESPLiteralValue, is_secret

if TYPE_CHECKING:
    from esphome.external_files import RemoteFile

_LOGGER = logging.getLogger(__name__)


def iter_components(config):
    for domain, conf in config.items():
        component = get_component(domain)
        yield domain, component
        if component.is_platform_component:
            for p_config in conf:
                p_name = f"{domain}.{p_config[CONF_PLATFORM]}"
                platform = get_platform(domain, p_config[CONF_PLATFORM])
                yield p_name, platform


def iter_component_configs(config):
    for domain, conf in config.items():
        component = get_component(domain)
        if component.multi_conf:
            for conf_ in conf:
                yield domain, component, conf_
        else:
            yield domain, component, conf
        if component.is_platform_component:
            for p_config in conf:
                p_name = f"{domain}.{p_config[CONF_PLATFORM]}"
                platform = get_platform(domain, p_config[CONF_PLATFORM])
                yield p_name, platform, p_config


ConfigPath = list[str | int]
path_context = contextvars.ContextVar("Config path")


def _add_auto_load_steps(result: Config, loads: list[str]) -> None:
    """Add AutoLoadValidationStep for each component in loads that isn't already loaded."""
    for load in loads:
        if load not in result:
            result.add_validation_step(AutoLoadValidationStep(load))


def _process_auto_load(
    result: Config, platform: ComponentManifest, path: ConfigPath
) -> None:
    # Process platform's AUTO_LOAD
    auto_load = platform.auto_load
    if isinstance(auto_load, list):
        _add_auto_load_steps(result, auto_load)
    elif callable(auto_load):
        import inspect

        if inspect.signature(auto_load).parameters:
            result.add_validation_step(
                AddDynamicAutoLoadsValidationStep(path, platform)
            )
        else:
            _add_auto_load_steps(result, auto_load())


def _process_platform_config(
    result: Config,
    component_name: str,
    platform_name: str,
    platform_config: ConfigType,
    path: ConfigPath,
) -> None:
    """Process a platform configuration and add necessary validation steps.

    This is shared between LoadValidationStep and AutoLoadValidationStep to avoid duplication.
    """
    # Get the platform manifest
    platform = get_platform(component_name, platform_name)
    if platform is None:
        result.add_str_error(
            f"Platform not found: '{component_name}.{platform_name}'", path
        )
        return

    # Add platform to loaded integrations
    CORE.loaded_integrations.add(platform_name)
    CORE.loaded_platforms.add(f"{component_name}/{platform_name}")

    # Process platform's AUTO_LOAD
    _process_auto_load(result, platform, path)

    # Add validation steps for the platform
    p_domain = f"{component_name}.{platform_name}"
    result.add_output_path(path, p_domain)
    result.add_validation_step(
        MetadataValidationStep(path, p_domain, platform_config, platform)
    )


def _path_begins_with(path: ConfigPath, other: ConfigPath) -> bool:
    if len(path) < len(other):
        return False
    return path[: len(other)] == other


# CORE.data key for the per-alias "already warned this run" dedupe set.
# Cleared between runs because CORE.data is reset; one warning per alias
# per `esphome config|compile|run` invocation is the desired UX.
_ALIAS_WARNED_KEY = "_component_aliases_warned"


def _resolve_component_aliases(config: dict[str, Any]) -> None:
    """Rewrite legacy top-level keys to their canonical names, in place.

    Looks up each top-level key against the component-alias map built by
    :mod:`esphome.loader` (see ``ComponentManifest.aliases``); when a
    matching alias is found, the key is moved to its canonical name and a
    one-shot deprecation warning is logged (per alias, per run — deduped
    via ``CORE.data``).

    Ambiguous configurations raise ``cv.Invalid`` rather than silently
    keeping one entry — that would hide a real misconfiguration. Two cases
    are rejected: the canonical key together with one of its deprecated
    aliases, and two or more different aliases of the same canonical
    component.

    The rest of the validator chain (dependency resolution, schema
    validation, codegen) sees only canonical names, so component
    `DEPENDENCIES = ["<canonical>"]` works regardless of which spelling
    the user typed.
    """
    alias_meta_map = loader.get_alias_metadata()
    if not alias_meta_map:
        return

    # Group every legacy alias key present in the config by the canonical
    # component it resolves to, preserving config order within each group.
    legacy_by_canonical: dict[str, list[str]] = {}
    for key in config:
        meta = alias_meta_map.get(key)
        if meta is not None:
            legacy_by_canonical.setdefault(meta.canonical, []).append(key)

    if not legacy_by_canonical:
        return

    # Reject ambiguous configurations up front — checking before rewriting
    # means a conflict is caught regardless of key order.
    for canonical, legacies in legacy_by_canonical.items():
        if canonical in config:
            # The canonical key and (at least) one deprecated alias are both
            # present.
            raise vol.Invalid(
                f"Both '{legacies[0]}:' (deprecated alias of '{canonical}:') "
                f"and '{canonical}:' are present in the configuration. Remove "
                f"the deprecated '{legacies[0]}:' key.",
                path=[legacies[0]],
            )
        if len(legacies) > 1:
            # Several different deprecated aliases of the same component.
            listed = ", ".join(f"'{alias}:'" for alias in legacies)
            raise vol.Invalid(
                f"Multiple deprecated aliases of '{canonical}:' are present "
                f"({listed}). Use only '{canonical}:'.",
                path=[legacies[0]],
            )

    warned: set[str] = CORE.data.setdefault(_ALIAS_WARNED_KEY, set())

    # Rebuild in place so each canonical key keeps the legacy key's original
    # position — top-level key order matters for some downstream passes
    # (e.g. auto-load ordering). A plain `config[canonical] = config.pop(...)`
    # would instead move the renamed key to the end.
    rewritten: dict[str, Any] = {}
    for key, value in config.items():
        meta = alias_meta_map.get(key)
        if meta is None:
            rewritten[key] = value
            continue
        rewritten[meta.canonical] = value
        if key not in warned:
            warned.add(key)
            removal = (
                f" Removed in {meta.removal_version}." if meta.removal_version else ""
            )
            _LOGGER.warning(
                "The '%s:' top-level key is deprecated; rename it to '%s:'.%s",
                key,
                meta.canonical,
                removal,
            )
    config.clear()
    config.update(rewritten)


class Config(OrderedDict, fv.FinalValidateConfig):
    def __init__(self):
        super().__init__()
        # A list of voluptuous errors
        self.errors: list[vol.Invalid] = []
        # A list of paths that should be fully outputted
        # The values will be the paths to all "domain", for example (['logger'], 'logger')
        # or (['sensor', 'ultrasonic'], 'sensor.ultrasonic')
        self.output_paths: list[tuple[ConfigPath, str]] = []
        # A list of components ids with the config path
        self.declare_ids: list[tuple[core.ID, ConfigPath]] = []
        # Snapshot of the user's configuration after substitutions/packages/
        # extend-remove resolution but before any schema validation defaults
        # are applied. Populated by validate_config; used by `esphome config
        # --no-defaults` to emit only the user-supplied keys.
        self.user_config: ConfigType | None = None
        self._data = {}
        # Pending validation steps in heap order, as (-priority, id, step); the
        # unique id breaks ties, so steps themselves are never compared.
        self._validation_tasks: list[tuple[float, int, ConfigValidationStep]] = []
        # ID to ensure stable order for keys with equal priority
        self._validation_tasks_id = 0

    def add_error(self, error: vol.Invalid) -> None:
        if isinstance(error, vol.MultipleInvalid):
            for err in error.errors:
                self.add_error(err)
            return
        if cv.ROOT_CONFIG_PATH in error.path:
            # Root value means that the path before the root should be ignored
            last_root = max(
                i for i, v in enumerate(error.path) if v is cv.ROOT_CONFIG_PATH
            )
            # Trim in place, as Invalid.prepend() does, to keep the subclass
            error._path = error.path[last_root + 1 :]  # pylint: disable=protected-access
        self.errors.append(error)

    def add_validation_step(self, step: ConfigValidationStep):
        id_num = self._validation_tasks_id
        self._validation_tasks_id += 1
        heapq.heappush(self._validation_tasks, (-step.priority, id_num, step))

    def run_validation_steps(self):
        while self._validation_tasks and not self.errors:
            _, _, step = heapq.heappop(self._validation_tasks)
            step.run(self)

    @contextmanager
    def catch_error(self, path=None):
        path = path or []
        try:
            yield
        except cv.FinalExternalInvalid as e:
            self.add_error(e)
        except vol.Invalid as e:
            e.prepend(path)
            self.add_error(e)

    def add_str_error(self, message: str, path: ConfigPath) -> None:
        self.add_error(vol.Invalid(message, path))

    def add_output_path(self, path: ConfigPath, domain: str) -> None:
        self.output_paths.append((path, domain))

    def remove_output_path(self, path: ConfigPath, domain: str) -> None:
        self.output_paths.remove((path, domain))

    def is_in_error_path(self, path: ConfigPath) -> bool:
        return any(_path_begins_with(err.path, path) for err in self.errors)

    def set_by_path(self, path, value):
        conf = self
        for key in path[:-1]:
            conf = conf[key]
        conf[path[-1]] = value

    def get_error_for_path(self, path: ConfigPath) -> vol.Invalid | None:
        for err in self.errors:
            if self.get_deepest_path(err.path) == path:
                self.errors.remove(err)
                return err
        return None

    def get_deepest_document_range_for_path(
        self, path: ConfigPath, get_key: bool = False
    ) -> DocumentRange | None:
        data = self
        doc_range = None
        for index, path_item in enumerate(path):
            try:
                if path_item in data:
                    key_data = [x for x in data if x == path_item][0]
                    if isinstance(key_data, ESPHomeDataBase):
                        doc_range = key_data.esp_range
                        if get_key and index == len(path) - 1:
                            return doc_range
                data = data[path_item]
            except (KeyError, IndexError, TypeError, AttributeError):
                return doc_range
            if isinstance(data, core.ID):
                data = data.id
            if isinstance(data, ESPHomeDataBase) and data.esp_range is not None:
                doc_range = data.esp_range
            elif isinstance(data, dict):
                platform_item = data.get("platform")
                if (
                    isinstance(platform_item, ESPHomeDataBase)
                    and platform_item.esp_range is not None
                ):
                    doc_range = platform_item.esp_range

        return doc_range

    def get_nested_item(
        self, path: ConfigPath, raise_error: bool = False
    ) -> ConfigFragmentType:
        data = self
        for item_index in path:
            try:
                data = data[item_index]
            except (KeyError, IndexError, TypeError):
                if raise_error:
                    raise
                return {}
        return data

    def get_deepest_path(self, path: ConfigPath) -> ConfigPath:
        """Return the path that is the deepest reachable by following path."""
        data = self
        part = []
        for item_index in path:
            try:
                data = data[item_index]
            except (KeyError, IndexError, TypeError):
                return part
            part.append(item_index)
        return part

    def get_path_for_id(self, id: core.ID):
        """Return the config fragment where the given ID is declared."""
        for declared_id, path in self.declare_ids:
            if declared_id.id == str(id):
                return path
        raise KeyError(f"ID {id} not found in configuration")

    def get_config_for_path(self, path: ConfigPath) -> ConfigFragmentType:
        return self.get_nested_item(path, raise_error=True)

    @property
    def data(self):
        """Return temporary data used by final validation functions."""
        return self._data


def iter_ids(config, path=None):
    # Walk with one shared path and copy it only for the IDs found; copying it at
    # every level made the walk cost grow with the depth of each value.
    yield from _iter_ids(config, list(path or []))


def _iter_ids(config: Any, path: list) -> Iterator[tuple[core.ID, ConfigPath]]:
    if isinstance(config, core.ID):
        yield config, path.copy()
    elif isinstance(config, core.Lambda):
        for id in config.requires_ids:
            yield id, path.copy()
    elif isinstance(config, list):
        for i, item in enumerate(config):
            path.append(i)
            yield from _iter_ids(item, path)
            path.pop()
    elif isinstance(config, dict):
        top_level = not path
        for key, value in config.items():
            if top_level and key == CONF_SUBSTITUTIONS:
                # Ignore IDs in substitution definitions.
                continue
            if isinstance(key, core.ID):
                yield key, path.copy()
            path.append(key)
            yield from _iter_ids(value, path)
            path.pop()


def check_replaceme(value):
    if isinstance(value, str) and value == "REPLACEME":
        raise cv.Invalid(
            "Found 'REPLACEME' in configuration, this is most likely an error. "
            "Please make sure you have replaced all fields from the sample "
            "configuration.\n"
            "If you want to use the literal REPLACEME string, "
            'please use "!literal REPLACEME"'
        )


def _get_item_id(item: Any) -> str | Extend | Remove | None:
    """Attempts to get a list item's ID"""
    if not isinstance(item, dict):
        return None  # not a dict, can't have ID
    # 1.- Check regular case:
    # - id: my_id
    item_id = item.get(CONF_ID)
    if item_id is None and len(item) == 1:
        # 2.- Check single-key dict case:
        # - obj:
        #     id: my_id
        item = next(iter(item.values()))
        if isinstance(item, dict):
            item_id = item.get(CONF_ID)
    if isinstance(item_id, Extend):
        # Remove instances of Extend so they don't overwrite the original item when merging:
        del item[CONF_ID]
    elif not isinstance(item_id, (str, Remove)):
        return None
    return item_id


def _build_list_index(
    lst: list[Any],
) -> tuple[
    OrderedDict[str | Extend | Remove, Any], list[tuple[int, str, Any]], set[str]
]:
    index = OrderedDict()
    extensions, removals = [], set()
    for pos, item in enumerate(lst):
        if item is None:
            removals.add(None)
            continue
        item_id = _get_item_id(item)
        if isinstance(item_id, Extend):
            extensions.append((pos, item_id.value, item))
            continue
        if isinstance(item_id, Remove):
            removals.add(item_id.value)
            continue
        if not item_id or item_id in index:
            # no id or duplicate -> pass through with identity-based key
            item_id = id(item)
        index[item_id] = item
    return index, extensions, removals


def resolve_extend_remove(value: Any, is_key: bool = False) -> None:
    if isinstance(value, ESPLiteralValue):
        return  # do not check inside literal blocks
    if isinstance(value, list):
        index, extensions, removals = _build_list_index(value)
        if extensions or removals:
            # Rebuild the original list after
            # processing all extensions and removals
            for pos, item_id, item in extensions:
                if item_id in removals:
                    continue
                old = index.get(item_id)
                if old is None:
                    # Failed to find source for extension
                    with cv.prepend_path(pos):
                        raise cv.Invalid(
                            f"Source for extension of ID '{item_id}' was not found."
                        )
                index[item_id] = merge_config(old, item)
            for item_id in removals:
                index.pop(item_id, None)

            value[:] = index.values()

        for i, item in enumerate(value):
            with cv.prepend_path(i):
                resolve_extend_remove(item, False)
        return
    if isinstance(value, dict):
        removals = []
        for k, v in value.items():
            with cv.prepend_path(k):
                if isinstance(v, Remove):
                    removals.append(k)
                    continue
                resolve_extend_remove(k, True)
                resolve_extend_remove(v, False)
        for k in removals:
            value.pop(k, None)
        return
    if is_key:
        return  # do not check keys (yet)

    check_replaceme(value)

    return


class ConfigValidationStep(abc.ABC):
    """A step to for the validation phase."""

    # Priority of this step, higher means run earlier
    priority: float = 0.0

    @abc.abstractmethod
    def run(self, result: Config) -> None: ...  # noqa: E704


class LoadTargetPlatformValidationStep(ConfigValidationStep):
    """Load target platform step."""

    def __init__(self, domain: str, conf: ConfigType):
        self.domain = domain
        self.conf = conf

    def run(self, result: Config) -> None:
        if self.conf is None:
            result[self.domain] = self.conf = {}
        result.add_output_path([self.domain], self.domain)
        component = get_component(self.domain)

        result[self.domain] = self.conf
        path = [self.domain]
        CORE.loaded_integrations.add(self.domain)

        result.add_validation_step(
            SchemaValidationStep(self.domain, path, self.conf, component)
        )


class LoadValidationStep(ConfigValidationStep):
    """Load step, this step is called once for each domain config fragment.

    Responsibilities:
    - Load component code
    - Ensure all AUTO_LOADs are added
    - Set output paths of result
    """

    def __init__(self, domain: str, conf: ConfigType):
        self.domain = domain
        self.conf = conf

    def run(self, result: Config) -> None:
        if self.domain.startswith("."):
            # Ignore top-level keys starting with a dot
            return
        result.add_output_path([self.domain], self.domain)
        component = get_component(self.domain)
        if (
            component is not None
            and component.multi_conf_no_default
            and isinstance(self.conf, core.AutoLoad)
        ):
            self.conf = []
        result[self.domain] = self.conf
        path = [self.domain]
        if component is None:
            result.add_str_error(f"Component not found: {self.domain}", path)
            return
        CORE.loaded_integrations.add(self.domain)
        # For platform components, normalize conf before creating MetadataValidationStep
        if component.is_platform_component:
            # Legacy config migration: allow a platform component to rewrite a
            # pre-platform-format top-level config (e.g. a bare list or legacy
            # dict form) into the normalized list of `platform:` tagged entries.
            # Removable deprecation shim hook; no-op for components that do not
            # define LEGACY_CONFIG_MIGRATE.
            if (
                (migrate := component.legacy_config_migrate) is not None
                and self.conf
                and not isinstance(self.conf, core.AutoLoad)
                and (migrated := migrate(self.conf)) is not None
            ):
                result[self.domain] = self.conf = migrated
            if not self.conf:
                result[self.domain] = self.conf = []
            elif not isinstance(self.conf, list):
                result[self.domain] = self.conf = [self.conf]

            # Permanent expansion hook: a platform-tagged entry may expand into
            # several (e.g. `image`'s `defaults:`/`files:`), for `platform:`-tagged dicts only.
            if (expand := component.expand_platform_config) is not None and all(
                isinstance(entry, dict) and CONF_PLATFORM in entry
                for entry in self.conf
            ):
                with result.catch_error(path):
                    expanded = expand(self.conf)
                    if not isinstance(expanded, list):
                        # A non-list return is a component bug (not a user error):
                        # raise explicitly (survives -O/-OO) so it escapes catch_error.
                        raise TypeError(
                            f"{self.domain}: EXPAND_PLATFORM_CONFIG must "
                            f"return a list, got {type(expanded).__name__}"
                        )
                    result[self.domain] = self.conf = expanded

        # Process AUTO_LOAD
        _process_auto_load(result, component, path)

        result.add_validation_step(
            MetadataValidationStep([self.domain], self.domain, self.conf, component)
        )

        if not component.is_platform_component:
            return

        # This is a platform component, proceed to reading platform entries
        # Remove this is as an output path
        result.remove_output_path([self.domain], self.domain)

        for i, p_config in enumerate(self.conf):
            path = [self.domain, i]
            # Construct temporary unknown output path
            p_domain = f"{self.domain}.unknown"
            result.add_output_path(path, p_domain)
            result[self.domain][i] = p_config
            if not isinstance(p_config, dict):
                result.add_str_error("Platform schemas must be key-value pairs.", path)
                continue
            p_name = p_config.get("platform")
            if p_name is None:
                result.add_str_error(
                    f"'{self.domain}' requires a 'platform' key but it was not specified.",
                    path,
                )
                continue
            # Remove temp output path
            result.remove_output_path(path, p_domain)

            # Process the platform configuration
            _process_platform_config(result, self.domain, p_name, p_config, path)


class AutoLoadValidationStep(ConfigValidationStep):
    """Auto load step. This step is used to automatically load components if
    a component requested that with AUTO_LOAD.
    """

    # Only load after all regular loads have taken place
    priority = -1.0

    def __init__(self, domain: str):
        self.domain = domain

    def run(self, result: Config) -> None:
        # Regular component auto-load (no platform)
        if "." not in self.domain:
            if self.domain in result:
                # already loaded
                return
            result.add_validation_step(LoadValidationStep(self.domain, core.AutoLoad()))
            return

        # Platform-specific auto-load (e.g., "ota.web_server")
        component_name, _, platform_name = self.domain.partition(".")

        # Check if component exists
        if component_name not in result:
            # Component doesn't exist, load it first
            result.add_validation_step(LoadValidationStep(component_name, []))
            # Re-run this step after the component is loaded
            result.add_validation_step(AutoLoadValidationStep(self.domain))
            return

        # Component exists, check if it's a platform component
        component = get_component(component_name)
        if component is None or not component.is_platform_component:
            result.add_str_error(
                f"Component {component_name} is not a platform component, "
                f"cannot auto-load platform {platform_name}",
                [component_name],
            )
            return

        # Ensure the component config is a list
        component_conf = result.get(component_name)
        if not isinstance(component_conf, list):
            component_conf = result[component_name] = []

        # Check if platform already exists
        if any(
            isinstance(conf, dict) and conf.get(CONF_PLATFORM) == platform_name
            for conf in component_conf
        ):
            return

        # Add and process the platform configuration
        platform_conf = core.AutoLoad()
        platform_conf[CONF_PLATFORM] = platform_name
        component_conf.append(platform_conf)

        path = [component_name, len(component_conf) - 1]
        _process_platform_config(
            result, component_name, platform_name, platform_conf, path
        )


# Backstop against a runaway PREFETCH_FILES generator; no real component
# needs anywhere near this many stages (font, the deepest, uses two).
_MAX_PREFETCH_STAGES = 10


class PrefetchRemoteFilesValidationStep(ConfigValidationStep):
    """Batch-download remote files referenced by the raw config.

    Each round, the batches yielded by every ``PREFETCH_FILES`` hook (see
    ``ComponentManifest.prefetch_files``) download in one parallel pass, so
    per-entry schema validators find a warm cache. Must run between
    AutoLoadValidationStep (-1.0) and MetadataValidationStep (-2.0):
    metadata steps push priority-0 schema steps that pop immediately, so
    this is the last point where every raw entry list is intact. Best
    effort: failures are logged and memoized per run; the per-entry
    validators stay authoritative.
    """

    priority = -1.5

    def run(self, result: Config) -> None:
        active: list[tuple[str, Iterator[list[RemoteFile]]]] = []

        def warn_hook_failed(name: str, err: Exception) -> None:
            # A broken hook must not fail validation; it only loses the
            # batching speedup.
            _LOGGER.warning("Remote file prefetch for %s failed: %s", name, err)
            _LOGGER.debug("Prefetch hook traceback", exc_info=err)

        def start_hook(
            name: str, manifest: ComponentManifest, entries: list[ConfigType]
        ) -> None:
            if (hook := manifest.prefetch_files) is None:
                return
            try:
                active.append((name, iter(hook(entries))))
            except Exception as err:  # noqa: BLE001  # pylint: disable=broad-except
                warn_hook_failed(name, err)

        for domain, conf in result.items():
            if not isinstance(domain, str) or domain.startswith("."):
                continue
            if (component := get_component(domain)) is None:
                continue
            if component.prefetch_files is None and not component.is_platform_component:
                continue
            if conf is None or isinstance(conf, core.AutoLoad):
                continue
            entries = [
                entry
                for entry in (conf if isinstance(conf, list) else [conf])
                if isinstance(entry, dict)
            ]
            if not entries:
                continue
            # A domain-level hook on a platform component receives every
            # entry; overlap with per-platform hooks dedupes by path.
            start_hook(domain, component, entries)
            if not component.is_platform_component:
                continue
            by_platform: dict[str, list[ConfigType]] = {}
            for entry in entries:
                if isinstance(p_name := entry.get(CONF_PLATFORM), str):
                    by_platform.setdefault(p_name, []).append(entry)
            for p_name, p_entries in by_platform.items():
                if (platform := get_platform(domain, p_name)) is not None:
                    start_hook(f"{domain}.{p_name}", platform, p_entries)

        # One stage per round; later stages can read what earlier ones
        # fetched.
        for _ in range(_MAX_PREFETCH_STAGES):
            if not active:
                break
            items: list[RemoteFile] = []
            still_active: list[tuple[str, Iterator[list[RemoteFile]]]] = []
            for name, generator in active:
                try:
                    batch = list(next(generator))
                except StopIteration:
                    continue
                except Exception as err:  # noqa: BLE001  # pylint: disable=broad-except
                    warn_hook_failed(name, err)
                    continue
                items.extend(batch)
                still_active.append((name, generator))
            active = still_active
            self._download(items)
        for name, generator in active:
            # A tripped backstop means a broken hook.
            _LOGGER.warning(
                "Remote file prefetch for %s stopped after %d stages",
                name,
                _MAX_PREFETCH_STAGES,
            )
            if (close := getattr(generator, "close", None)) is not None:
                # close() runs hook code too; it must not fail validation.
                with suppress(Exception):
                    close()

    @staticmethod
    def _download(items: list[RemoteFile]) -> None:
        if not items:
            return
        # Imported lazily: requests is a heavy import (~85ms) and is only
        # needed when a config actually references remote files.
        from esphome import external_files

        try:
            external_files.download_content_many(items, description="remote file(s)")
        except cv.Invalid as err:
            # INFO: the trace if an extractor's cache path ever drifts from
            # its validator's, hiding the memoized failure replay.
            _LOGGER.info("Remote file prefetch download failed: %s", err)
        except Exception as err:  # noqa: BLE001  # pylint: disable=broad-except
            # The batch downloader itself broke; make it visible.
            _LOGGER.warning("Remote file prefetch failed: %s", err)
            _LOGGER.debug("Prefetch download traceback", exc_info=err)


class MetadataValidationStep(ConfigValidationStep):
    """Validate component metadata

    Responsibilities:
     - Config transformation (nullable, multi conf)
     - Check dependencies
     - Check conflicts
     - Check supported target platforms
    """

    # All components need to be loaded first to ensure dependency check works
    priority = -2.0

    def __init__(
        self,
        path: ConfigPath,
        domain: str,
        conf: ConfigType,
        component: ComponentManifest,
    ) -> None:
        self.path = path
        self.domain = domain
        self.conf = conf
        self.comp = component

    def run(self, result: Config) -> None:
        if self.conf is None:
            if self.comp.multi_conf and self.comp.multi_conf_no_default:
                result[self.domain] = self.conf = []
            else:
                result[self.domain] = self.conf = {}

        success = True
        for dependency in self.comp.dependencies:
            dependency_parts = dependency.split(".")
            if len(dependency_parts) > 2:
                result.add_str_error(
                    "Dependencies must be specified as a single component or in component.platform format only",
                    self.path,
                )
                return
            component_dep = dependency_parts[0]
            platform_dep = dependency_parts[-1]
            if component_dep not in result:
                result.add_str_error(
                    f"Component {self.domain} requires component {component_dep}",
                    self.path,
                )
                success = False
            elif component_dep != platform_dep and (
                not isinstance(platform_list := result.get(component_dep), list)
                or not any(CONF_PLATFORM in p for p in platform_list)
                or not any(p[CONF_PLATFORM] == platform_dep for p in platform_list)
            ):
                result.add_str_error(
                    f"Component {self.domain} requires 'platform: {platform_dep}' in component '{component_dep}'",
                    self.path,
                )
                success = False
        if not success:
            return

        success = True
        for conflict in self.comp.conflicts_with:
            if conflict in result:
                result.add_str_error(
                    f"Component {self.domain} cannot be used together with component {conflict}",
                    self.path,
                )
                success = False
        if not success:
            return

        if (
            not self.comp.is_platform_component
            and self.comp.config_schema is None
            and not isinstance(self.conf, core.AutoLoad)
        ):
            result.add_str_error(
                f"Component {self.domain} cannot be loaded via YAML "
                "(no CONFIG_SCHEMA).",
                self.path,
            )
            return

        if self.comp.multi_conf:
            if not isinstance(self.conf, list):
                result[self.domain] = self.conf = [self.conf]
            if (
                not isinstance(self.comp.multi_conf, bool)
                and len(self.conf) > self.comp.multi_conf
            ):
                result.add_str_error(
                    f"Component {self.domain} supports a maximum of {self.comp.multi_conf} "
                    f"entries ({len(self.conf)} found).",
                    self.path,
                )
                return
            for i, part_conf in enumerate(self.conf):
                path = self.path + [i]
                schema_step = SchemaValidationStep(
                    self.domain, path, part_conf, self.comp
                )
                result.add_validation_step(schema_step)
                result.add_validation_step(
                    FinalValidateValidationStep(path, self.comp, schema_step)
                )

            return

        schema_step = SchemaValidationStep(self.domain, self.path, self.conf, self.comp)
        result.add_validation_step(schema_step)
        result.add_validation_step(
            FinalValidateValidationStep(self.path, self.comp, schema_step)
        )


class AddDynamicAutoLoadsValidationStep(ConfigValidationStep):
    """Add dynamic auto loads step.

    This step is used to auto-load components where one component can alter its
    AUTO_LOAD based on its configuration.
    """

    # Has to happen after normal schema is validated and before final schema validation
    priority = -5.0

    def __init__(self, path: ConfigPath, comp: ComponentManifest) -> None:
        self.path = path
        self.comp = comp

    def run(self, result: Config) -> None:
        if result.errors:
            # If result already has errors, skip this step
            return

        conf = result.get_nested_item(self.path)
        with result.catch_error(self.path):
            auto_load = self.comp.auto_load
            if not callable(auto_load):
                return
            loads = auto_load(conf)
            _add_auto_load_steps(result, loads)


class SchemaValidationStep(ConfigValidationStep):
    """Schema validation step.

    During this step all CONFIG_SCHEMAs are checked against the configs.
    """

    def __init__(
        self, domain: str, path: ConfigPath, conf: ConfigType, comp: ComponentManifest
    ):
        self.domain = domain
        self.path = path
        self.conf = conf
        self.comp = comp
        self.validated: ConfigType | None = None

    def run(self, result: Config) -> None:
        token = path_context.set(self.path)
        # The domain already contains the full component path (e.g., "sensor.template", "sensor.uptime")
        with CORE.component_context(self.domain), result.catch_error(self.path):
            if self.comp.is_platform:
                # Remove 'platform' key for validation
                input_conf = OrderedDict(self.conf)
                platform_val = input_conf.pop("platform")
                schema = cv.Schema(self.comp.config_schema)
                validated = schema(input_conf)
                # Ensure result is OrderedDict so we can call move_to_end
                if not isinstance(validated, OrderedDict):
                    validated = OrderedDict(validated)
                validated["platform"] = platform_val
                validated.move_to_end("platform", last=False)
                result.set_by_path(self.path, validated)
                self.validated = validated
            elif self.comp.config_schema is not None:
                schema = cv.Schema(self.comp.config_schema)
                validated = schema(self.conf)
                result.set_by_path(self.path, validated)
                self.validated = validated

        path_context.reset(token)


class IDPassValidationStep(ConfigValidationStep):
    """ID Pass step.

    During this step all ID references are checked.

    If an automatic ID reference is used, a fitting declared ID is automatically searched.
    Also checks duplicate ID names, and that referenced IDs are declared.
    """

    # Has to happen after all schemas validated
    priority = -10.0

    def __init__(self) -> None:
        pass

    def run(self, result: Config) -> None:
        from esphome.cpp_generator import MockObjClass
        from esphome.cpp_types import Component

        if result.errors:
            # If result already has errors, skip this step
            # Otherwise the user will get a bunch of missing ID warnings
            # because the component that did not validate doesn't have any IDs set
            return

        searching_ids: list[tuple[core.ID, ConfigPath]] = []
        # First declaration of each manual ID name, so lookups don't scan the list
        manual_decls: dict[str, tuple[core.ID, ConfigPath]] = {
            v[0].id: v for v in reversed(result.declare_ids) if v[0].id is not None
        }
        for id, path in iter_ids(result):
            if id.is_declaration:
                if id.id is not None:
                    # Look for duplicate definitions
                    match = manual_decls.get(id.id)
                    if match is not None:
                        opath = "->".join(str(v) for v in match[1])
                        result.add_str_error(
                            f"ID {id.id} redefined! Check {opath}", path
                        )
                        continue
                    manual_decls[id.id] = (id, path)
                result.declare_ids.append((id, path))
            else:
                searching_ids.append((id, path))

        # Resolve default ids after manual IDs
        used_ids = {v[0].id for v in result.declare_ids}
        for id, _ in result.declare_ids:
            if id.id is None:
                used_ids.add(id.resolve(used_ids))
            if isinstance(id.type, MockObjClass) and id.type.inherits_from(Component):
                CORE.component_ids.add(id.id)

        # Every declared ID by name, first declaration first, as the scan found it
        declared_by_name: dict[str, core.ID] = {}
        for v in result.declare_ids:
            declared_by_name.setdefault(v[0].id, v[0])

        # Check searched IDs
        for id, path in searching_ids:
            if id.id is not None:
                # manually declared
                match = declared_by_name.get(id.id)
                if match is None or not match.is_manual:
                    # No declared ID with this name
                    import difflib

                    error = (
                        f"Couldn't find ID '{id.id}'. Please check you have defined "
                        "an ID with that name in your configuration."
                    )
                    # Find candidates
                    matches = difflib.get_close_matches(
                        id.id, [v[0].id for v in result.declare_ids if v[0].is_manual]
                    )
                    if matches:
                        matches_s = ", ".join(f'"{x}"' for x in matches)
                        error += f" These IDs look similar: {matches_s}."
                    result.add_str_error(error, path)
                    continue
                if not isinstance(match.type, MockObjClass):  # pragma: no cover
                    # Defensive: cv.declare_id() always supplies a MockObjClass
                    continue
                if id.type is None:
                    # Untyped, e.g. an id parsed from a hand-written lambda
                    continue
                # A single type, or a tuple of alternatives from `entity_state:`
                allowed_types = id.type if isinstance(id.type, tuple) else (id.type,)
                if not all(
                    isinstance(t, MockObjClass) for t in allowed_types
                ):  # pragma: no cover
                    # Defensive: all sources of these types supply MockObjClass
                    continue
                if not any(match.type.inherits_from(t) for t in allowed_types):
                    if isinstance(id.type, tuple):
                        problem = "has no state usable with 'entity_state:'"
                    else:
                        problem = f"doesn't inherit from {id.type}"
                    result.add_str_error(
                        f"ID '{id.id}' of type {match.type} {problem}. "
                        "Please double check your ID is pointing to the correct value",
                        path,
                    )

            if id.id is None and id.type is not None:
                matches = []
                for v in result.declare_ids:
                    if v[0] is None or not isinstance(v[0].type, MockObjClass):
                        continue
                    inherits = v[0].type.inherits_from(id.type)
                    if inherits:
                        matches.append(v[0])

                if id.match_config:
                    # Disambiguate among same-type candidates by comparing their own
                    # declared config against the requested key/value pairs, e.g. an
                    # I2C address, instead of requiring a single unambiguous candidate.
                    criteria = ", ".join(f"{k}={v}" for k, v in id.match_config.items())
                    filtered = [
                        m
                        for m in matches
                        if isinstance(
                            candidate_conf := fv.get_declaring_config(m, result),
                            dict,
                        )
                        and all(
                            candidate_conf.get(k) == v
                            for k, v in id.match_config.items()
                        )
                    ]
                    if len(filtered) == 1:
                        id.id = filtered[0].id
                    elif len(filtered) == 0:
                        result.add_str_error(
                            f"Couldn't find a '{id.type}' matching {criteria}. "
                            "Are you missing a hub declaration, or is the address wrong?",
                            path,
                        )
                    else:
                        ids = ", ".join(f"'{m.id}'" for m in filtered)
                        result.add_str_error(
                            f"Multiple '{id.type}' instances match {criteria}: {ids}. "
                            "You must assign an explicit ID to the one you want to use.",
                            path,
                        )
                    continue

                if len(matches) == 0:
                    result.add_str_error(
                        f"Couldn't find any component that can be used for '{id.type}'. Are you missing a hub declaration?",
                        path,
                    )
                elif len(matches) == 1:
                    id.id = matches[0].id
                elif len(matches) > 1:
                    if str(id.type) == "time::RealTimeClock":
                        id.id = matches[0].id
                    else:
                        manual_declared_count = sum(1 for m in matches if m.is_manual)
                        if manual_declared_count > 0:
                            ids = ", ".join(
                                [f"'{m.id}'" for m in matches if m.is_manual]
                            )
                            result.add_str_error(
                                f"Too many candidates found for '{path[-1]}' type '{id.type}' {'Some are' if manual_declared_count > 1 else 'One is'} {ids}",
                                path,
                            )
                        else:
                            result.add_str_error(
                                f"Too many candidates found for '{path[-1]}' type '{id.type}' You must assign an explicit ID to the parent component you want to use.",
                                path,
                            )


class RemoveReferenceValidationStep(ConfigValidationStep):
    """
    Make sure all !remove references have been removed from the config.
    Any left overs mean the merge step couldn't find corresponding previously existing id/key
    """

    def run(self, result: Config) -> None:
        if result.errors:
            # If result already has errors, skip this step
            return

        def recursive_check_remove_tag(config: Config, path: ConfigPath = None):
            path = path or []

            if isinstance(config, Remove):
                result.add_str_error(
                    f"Source for removal at '{'->'.join([str(p) for p in path])}' was not found.",
                    path,
                )
            elif isinstance(config, list):
                for i, item in enumerate(config):
                    recursive_check_remove_tag(item, path + [i])
            elif isinstance(config, dict):
                for key, value in config.items():
                    recursive_check_remove_tag(value, path + [key])

        recursive_check_remove_tag(result)


class FinalValidateValidationStep(ConfigValidationStep):
    """Run final_validate_schema for all components."""

    # Has to happen after ID pass validated
    priority = -20.0

    def __init__(
        self,
        path: ConfigPath,
        comp: ComponentManifest,
        schema_step: SchemaValidationStep,
    ) -> None:
        self.path = path
        self.comp = comp
        self.schema_step = schema_step

    def _current_path(self, result: Config) -> ConfigPath | None:
        """Find this step's config where it is now.

        Another component's final validation may merge, reorder or drop entries
        of a list, so an entry that declares an ID is found again by that ID, not
        by the index it had. Returns None when no entry has the ID any more: it
        was merged into another entry, whose own step validates the result. An
        entry without a declared ID keeps its old index.
        """
        if not isinstance(self.path[-1], int):
            return self.path
        validated = self.schema_step.validated
        entry_id = validated.get(CONF_ID) if isinstance(validated, dict) else None
        parent_path = self.path[:-1]
        entries = result.get_nested_item(parent_path, raise_error=True)
        # A use_id reference under CONF_ID is shared by entries, so it can't find one
        if isinstance(entry_id, core.ID) and entry_id.is_declaration:
            for index, entry in enumerate(entries):
                if isinstance(entry, dict) and entry.get(CONF_ID) == entry_id:
                    return [*parent_path, index]
            return None
        if self.path[-1] >= len(entries):
            # A component bug, not a user error: raise so it escapes catch_error
            raise IndexError(
                f"{'.'.join(map(str, self.path))} has no ID and was removed "
                "during final validation"
            )
        return self.path

    def run(self, result: Config) -> None:
        if result.errors:
            # If result already has errors, skip this step
            return

        if (path := self._current_path(result)) is None:
            return

        token = fv.full_config.set(result)

        conf = result.get_nested_item(path)
        with result.catch_error(path):
            if self.comp.final_validate_schema is not None:
                self.comp.final_validate_schema(conf)

        fv.full_config.reset(token)


class CoreFinalValidateStep(ConfigValidationStep):
    """Run final validation on core esphome config (area/device hash collisions)."""

    # Same priority as component final validate steps
    priority = -20.0

    def run(self, result: Config) -> None:
        if result.errors:
            return

        import esphome.core.config as core_config

        token = fv.full_config.set(result)
        with result.catch_error([CONF_ESPHOME]):
            if CONF_ESPHOME in result:
                core_config.validate_ids_and_references(result[CONF_ESPHOME])
                core_config.validate_loop_interval(result[CONF_ESPHOME])
        fv.full_config.reset(token)


class OptionalPinValidationStep(ConfigValidationStep):
    """Remove optional pins that are also used elsewhere"""

    # After the ID pass, and before component final validations which may inspect pin use
    priority = -15.0

    def run(self, result: Config) -> None:
        if result.errors:
            return
        pins.PIN_SCHEMA_REGISTRY.remove_optional_conflicts(result)


class PinUseValidationCheck(ConfigValidationStep):
    """Check for pin reuse"""

    priority = -30  # Should happen after component final validations

    def __init__(self) -> None:
        pass

    def run(self, result: Config) -> None:
        if result.errors:
            # If result already has errors, skip this step
            return
        pins.PIN_SCHEMA_REGISTRY.final_validate(result)


def validate_config(
    config: dict[str, Any],
    command_line_substitutions: dict[str, Any] | None,
    skip_external_update: bool = False,
    snapshot_user_config: bool = False,
) -> Config:
    result = Config()

    CORE.skip_external_update = skip_external_update

    loader.clear_component_meta_finders()

    # 0. Load packages
    if CONF_PACKAGES in config:
        from esphome.components.packages import do_packages_pass

        result.add_output_path([CONF_PACKAGES], CONF_PACKAGES)
        try:
            config = do_packages_pass(
                config,
                command_line_substitutions=command_line_substitutions,
            )
        except vol.Invalid as err:
            result.update(config)
            result.add_error(err)
            return result

    # 1. Load substitutions
    if CONF_SUBSTITUTIONS in config or command_line_substitutions:
        result.add_output_path([CONF_SUBSTITUTIONS], CONF_SUBSTITUTIONS)
    try:
        config = do_substitution_pass(config, command_line_substitutions)
    except vol.Invalid as err:
        CORE.raw_config = config
        result.add_error(err)
        return result

    # 1.1. Merge packages
    if CONF_PACKAGES in config:
        from esphome.components.packages import merge_packages

        config = merge_packages(config)

    # Remove substitutions from config during validation to prevent
    # re-substitution. Re-added to result at the end of this function.
    substitutions = config.pop(CONF_SUBSTITUTIONS, None)
    CORE.raw_config = config

    # 1.15. Resolve component aliases so legacy top-level keys
    # (`rp2040:`, …) route to their canonical component before any
    # downstream pass touches the config. Logs a deprecation warning
    # per alias; mutates `config` in place. Errors here surface as
    # plain config errors and abort further validation.
    try:
        _resolve_component_aliases(config)
    except vol.Invalid as err:
        result.update(config)
        result.add_error(err)
        return result

    # 1.2. Resolve !extend and !remove and check for REPLACEME
    # After this step, there will not be any Extend or Remove values in the config anymore
    try:
        resolve_extend_remove(config)
    except vol.Invalid as err:
        result.add_error(err)

    # 1.3. Load external_components
    if CONF_EXTERNAL_COMPONENTS in config:
        from esphome.components.external_components import do_external_components_pass

        result.add_output_path([CONF_EXTERNAL_COMPONENTS], CONF_EXTERNAL_COMPONENTS)
        try:
            do_external_components_pass(config)
        except vol.Invalid as err:
            result.update(config)
            result.add_error(err)
            return result

    if "esphomeyaml" in config:
        _LOGGER.warning(
            "The esphomeyaml section has been renamed to esphome in 1.11.0. "
            "Please replace 'esphomeyaml:' in your configuration with 'esphome:'."
        )
        config[CONF_ESPHOME] = config.pop("esphomeyaml")

    if CONF_ESPHOME not in config:
        result.add_str_error(
            "'esphome' section missing from configuration. Please make sure "
            "your configuration has an 'esphome:' line in it.",
            [],
        )
        return result

    # Warn about any keys silently dropped by `<<` merge includes (shallow,
    # first-wins). The esphome: section is now known, so we can honor its
    # `merge_warnings:` opt-out. Always drain the queue to keep it from leaking
    # into a later run.
    if (dropped := yaml_util.take_dropped_merge_keys()) and (
        not isinstance(esphome_conf := config[CONF_ESPHOME], dict)
        or esphome_conf.get(CONF_MERGE_WARNINGS, True)
    ):
        for key, location in dict.fromkeys(dropped):
            _LOGGER.warning(
                "Key '%s' (%s) was dropped while processing a '<<' merge because it "
                "is already defined. Merge keys don't combine sections - the first "
                "definition wins. Use 'packages:' to merge sections, or set "
                "'esphome: { merge_warnings: false }' to silence this.",
                key,
                location,
            )

    # Snapshot the user's config before any schema validation defaults are
    # applied. preload_core_config and later validation steps rewrite entries
    # in-place with defaulted values; deep-copying here preserves the
    # user-supplied keys for `esphome config --no-defaults`. The deep copy is
    # expensive, so it is only taken when that command actually asked for it.
    if snapshot_user_config:
        result.user_config = copy.deepcopy(config)
        if substitutions is not None:
            result.user_config[CONF_SUBSTITUTIONS] = copy.deepcopy(substitutions)
            result.user_config.move_to_end(CONF_SUBSTITUTIONS, last=False)

    # 2. Load partial core config
    import esphome.core.config as core_config

    result[CONF_ESPHOME] = config[CONF_ESPHOME]
    result.add_output_path([CONF_ESPHOME], CONF_ESPHOME)
    try:
        target_platform = core_config.preload_core_config(config, result)
    except vol.Invalid as err:
        result.add_error(err)
        return result
    # Remove temporary esphome config path again, it will be reloaded later
    result.remove_output_path([CONF_ESPHOME], CONF_ESPHOME)

    # Check version number now to avoid loading components that are not supported
    if min_version := config[CONF_ESPHOME].get(CONF_MIN_VERSION):
        cv.All(cv.version_number, cv.validate_esphome_version)(min_version)

    # First run platform validation steps
    result.add_validation_step(
        LoadTargetPlatformValidationStep(target_platform, config[target_platform])
    )
    result.run_validation_steps()

    if result.errors:
        # do not try to validate further as we don't know what the target is
        return result

    # Reset the pin registry so that any target platforms with pin validations do not get the duplicate pin warning.
    pins.PIN_SCHEMA_REGISTRY.reset()

    for domain, conf in config.items():
        result.add_validation_step(LoadValidationStep(domain, conf))
    result.add_validation_step(PrefetchRemoteFilesValidationStep())
    result.add_validation_step(IDPassValidationStep())
    result.add_validation_step(CoreFinalValidateStep())
    result.add_validation_step(OptionalPinValidationStep())
    result.add_validation_step(PinUseValidationCheck())

    result.add_validation_step(RemoveReferenceValidationStep())

    result.run_validation_steps()

    if substitutions is not None:
        result[CONF_SUBSTITUTIONS] = substitutions
        result.move_to_end(CONF_SUBSTITUTIONS, last=False)

    return result


def humanize_error(config, validation_error):
    validation_error = str(validation_error)
    m = re.match(
        r"^(.*?)\s*(?:for dictionary value )?@ data\[.*$", validation_error, re.DOTALL
    )
    if m is not None:
        validation_error = m.group(1)
    validation_error = validation_error.strip()
    if not validation_error.endswith("."):
        validation_error += "."
    return validation_error


def _get_parent_name(path, config):
    if not path:
        return "<root>"
    for domain_path, domain in config.output_paths:
        if _path_begins_with(path, domain_path):
            if len(path) > len(domain_path):
                # Sub-item
                break
            return domain
    # When processing a list, skip back over the index
    while len(path) > 1 and isinstance(path[-1], int):
        path = path[:-1]
    return path[-1]


def _format_vol_invalid(ex: vol.Invalid, config: Config) -> str:
    message = ""

    paren = _get_parent_name(ex.path[:-1], config)

    if isinstance(ex, ExtraKeysInvalid):
        if ex.candidates:
            message += f"[{ex.path[-1]}] is an invalid option for [{paren}]. Did you mean {', '.join(f'[{x}]' for x in ex.candidates)}?"
        else:
            message += f"[{ex.path[-1]}] is an invalid option for [{paren}]. Please check the indentation."
    elif "extra keys not allowed" in str(ex):
        message += f"[{ex.path[-1]}] is an invalid option for [{paren}]."
    elif isinstance(ex, vol.RequiredFieldInvalid):
        if ex.msg == "required key not provided":
            message += f"'{ex.path[-1]}' is a required option for [{paren}]."
        else:
            # Required has set a custom error message
            message += ex.msg
    else:
        message += humanize_error(config, ex)

    return message


class InvalidYAMLError(EsphomeError):
    def __init__(self, base_exc):
        try:
            base = str(base_exc)
        except UnicodeDecodeError:
            base = repr(base_exc)
        message = f"Invalid YAML syntax:\n\n{base}"
        super().__init__(message)
        self.base_exc = base_exc
        self.base_message = base


def _load_config(
    command_line_substitutions: dict[str, Any],
    skip_external_update: bool = False,
    snapshot_user_config: bool = False,
) -> Config:
    """Load the configuration file."""
    try:
        config = yaml_util.load_yaml(CORE.config_path)
    except EsphomeError as e:
        raise InvalidYAMLError(e) from e

    try:
        return validate_config(
            config,
            command_line_substitutions,
            skip_external_update=skip_external_update,
            snapshot_user_config=snapshot_user_config,
        )
    except EsphomeError:
        raise
    except Exception:
        _LOGGER.error("Unexpected exception while reading configuration:")
        raise


def load_config(
    command_line_substitutions: dict[str, Any],
    skip_external_update: bool = False,
    snapshot_user_config: bool = False,
) -> Config:
    try:
        return _load_config(
            command_line_substitutions,
            skip_external_update=skip_external_update,
            snapshot_user_config=snapshot_user_config,
        )
    except vol.Invalid as err:
        raise EsphomeError(f"Error while parsing config: {err}") from err


def get_invalid_range(res: Config, invalid: vol.Invalid) -> DocumentRange | None:
    """Return the source range of the YAML that caused *invalid*."""
    return res.get_deepest_document_range_for_path(
        invalid.path, isinstance(invalid, KeyInvalid)
    )


def _format_location(location: DocumentLocation | None) -> str:
    """Return a 1-based `file:line:column`, or the main config file if unknown."""
    if location is None:
        return str(CORE.config_path)
    return f"{location.document}:{location.line + 1}:{location.column + 1}"


def _print_line_message(location: str, kind: str, message: object) -> None:
    """Print *message* as `location: kind: text`, one line per message line.

    Lines after the first become `note:` lines, so tools that read one
    message per line still see every line with its location.
    """
    lines = [line.strip() for line in str(message).splitlines() if line.strip()]
    first, *rest = lines or [""]
    safe_print(f"{location}: {kind}: {first}")
    for line in rest:
        safe_print(f"{location}: note: {line}")


def _find_marked_yaml_error(err: BaseException) -> yaml.MarkedYAMLError | None:
    cause: BaseException | None = err
    while cause is not None and not isinstance(cause, yaml.MarkedYAMLError):
        cause = cause.__cause__
    return cause


def _print_marked_yaml_error(err: yaml.MarkedYAMLError) -> None:
    # Errors raised as MarkedYAMLError(message, mark) put the message in context
    mark = err.problem_mark or err.context_mark
    location = DocumentLocation.from_mark(mark) if mark is not None else None
    if not (message := err.problem or err.context):
        # str() includes the note, so it is not printed separately
        _print_line_message(_format_location(location), "error", str(err))
        return
    _print_line_message(_format_location(location), "error", message)
    if err.problem and err.context and err.context_mark is not None:
        context_location = DocumentLocation.from_mark(err.context_mark)
        _print_line_message(_format_location(context_location), "note", err.context)
    if err.note:
        _print_line_message(_format_location(location), "note", err.note)


def _print_line_errors(res: Config) -> None:
    for err in res.errors:
        doc_range = get_invalid_range(res, err)
        location = _format_location(
            doc_range.start_mark if doc_range is not None else None
        )
        # A YAML error in an included file is wrapped in a validation error
        if (yaml_err := _find_marked_yaml_error(err)) is not None:
            _print_marked_yaml_error(yaml_err)
            _print_line_message(location, "note", "included from here")
        elif isinstance(err, cv.SourceTraceInvalid):
            # The trace only repeats the location this line already starts with
            _print_line_message(location, "error", humanize_error(res, err.detail))
        else:
            _print_line_message(location, "error", _format_vol_invalid(err, res))
        if doc_range is None and err.path:
            # No source position, so give the config path to help find it
            path = "->".join(str(item) for item in err.path)
            _print_line_message(location, "note", f"In: {path}")


def _print_line_load_error(err: EsphomeError) -> None:
    if (yaml_err := _find_marked_yaml_error(err)) is not None:
        _print_marked_yaml_error(yaml_err)
    else:
        # Drop the "Invalid YAML syntax" heading; it is wrong for unreadable files
        message = err.base_message if isinstance(err, InvalidYAMLError) else err
        _print_line_message(_format_location(None), "error", message)


def line_info(config, path, highlight=True):
    """Display line config source."""
    if not highlight:
        return None
    obj = config.get_deepest_document_range_for_path(path)
    if obj:
        mark = obj.start_mark
        source = f"[source {mark.document}:{mark.line + 1}]"
        return color(AnsiFore.CYAN, source)
    return "None"


def _print_on_next_line(obj):
    if isinstance(obj, (list, tuple, dict)):
        return True
    if isinstance(obj, str):
        return len(obj) > 80
    if isinstance(obj, core.Lambda):
        return len(obj.value) > 80
    return False


def dump_dict(
    config: Config, path: ConfigPath, at_root: bool = True
) -> tuple[str, bool]:
    conf = config.get_nested_item(path)
    ret = ""
    multiline = False

    if at_root:
        error = config.get_error_for_path(path)
        if error is not None:
            ret += f"\n{color(AnsiFore.BOLD_RED, _format_vol_invalid(error, config))}\n"

    if isinstance(conf, (list, tuple)):
        multiline = True
        if not conf:
            ret += "[]"
            multiline = False

        for i in range(len(conf)):
            path_ = path + [i]
            error = config.get_error_for_path(path_)
            if error is not None:
                ret += f"\n{color(AnsiFore.BOLD_RED, _format_vol_invalid(error, config))}\n"

            sep = "- "
            if config.is_in_error_path(path_):
                sep = color(AnsiFore.RED, sep)
            msg, _ = dump_dict(config, path_, at_root=False)
            msg = indent(msg)
            inf = line_info(config, path_, highlight=config.is_in_error_path(path_))
            if inf is not None:
                msg = f"{inf}\n{msg}"
            elif msg:
                msg = msg[2:]
            ret += f"{sep + msg}\n"
    elif isinstance(conf, dict):
        multiline = True
        if not conf:
            ret += "{}"
            multiline = False

        for k in conf:
            path_ = path + [k]
            error = config.get_error_for_path(path_)
            if error is not None:
                ret += f"\n{color(AnsiFore.BOLD_RED, _format_vol_invalid(error, config))}\n"

            st = f"{k}: "
            if config.is_in_error_path(path_):
                st = color(AnsiFore.RED, st)
            msg, m = dump_dict(config, path_, at_root=False)

            inf = line_info(config, path_, highlight=config.is_in_error_path(path_))
            if m:
                msg = f"\n{indent(msg)}"

            if inf is not None:
                msg = f" {inf}{msg}" if m else f"{msg} {inf}"
            ret += f"{st + msg}\n"
    elif isinstance(conf, str):
        if is_secret(conf):
            conf = f"!secret {is_secret(conf)}"
        if not conf:
            conf += "''"

        if len(conf) > 80:
            conf = f"|-\n{indent(conf)}"
        error = config.get_error_for_path(path)
        col = AnsiFore.BOLD_RED if error else AnsiFore.KEEP
        ret += color(col, str(conf))
    elif isinstance(conf, core.Lambda):
        if is_secret(conf):
            conf = f"!secret {is_secret(conf)}"

        conf = f"!lambda |-\n{indent(str(conf.value))}"
        error = config.get_error_for_path(path)
        col = AnsiFore.BOLD_RED if error else AnsiFore.KEEP
        ret += color(col, conf)
    elif conf is None:
        pass
    else:
        error = config.get_error_for_path(path)
        col = AnsiFore.BOLD_RED if error else AnsiFore.KEEP
        ret += color(col, str(conf))
        multiline = "\n" in ret

    return ret, multiline


def strip_default_ids(config):
    if isinstance(config, list):
        to_remove = []
        for i, x in enumerate(config):
            x = config[i] = strip_default_ids(x)
            if (isinstance(x, core.ID) and not x.is_manual) or isinstance(
                x, core.AutoLoad
            ):
                to_remove.append(x)
        for x in to_remove:
            config.remove(x)
    elif isinstance(config, dict):
        to_remove = []
        for k, v in config.items():
            v = config[k] = strip_default_ids(v)
            if (isinstance(v, core.ID) and not v.is_manual) or isinstance(
                v, core.AutoLoad
            ):
                to_remove.append(k)
        for k in to_remove:
            config.pop(k)
    return config


def _sensitive_form(value: Any) -> str:
    # Validators may normalize case (wifi's dpp private_key is lowercased).
    return str(int(value)) if isinstance(value, int) else str(value).casefold()


def _user_forms(value: Any) -> set[str]:
    """Return the forms a snapshot value can match, including the integer form
    of a string (quoted hex ``"0x00ff"`` or zero-padded ``"0005"``)."""
    forms = {_sensitive_form(value)}
    if isinstance(value, str):
        with suppress(cv.Invalid):
            forms.add(str(cv.int_(value)))
    return forms


def _key_form(key: Any) -> Any:
    return key.casefold() if isinstance(key, str) else key


def _collect_sensitive_values(
    conf: Any,
    key: Any,
    pairs: set[tuple[Any, str]],
    values: set[str],
    parent: Any = None,
) -> None:
    if isinstance(conf, dict):
        for k, v in conf.items():
            _collect_sensitive_values(v, k, pairs, values, key)
    elif isinstance(conf, list):
        for v in conf:
            _collect_sensitive_values(v, key, pairs, values, parent)
    elif isinstance(conf, (yaml_util.SensitiveStr, yaml_util.SensitiveInt)) and (
        form := _sensitive_form(conf)
    ):
        pairs.add((_key_form(key), form))
        # A shorthand (cv.maybe_simple_value) such as `encryption: <key>` is
        # written under the parent key of the validated `encryption: {key: ...}`
        pairs.add((_key_form(parent), form))
        values.add(form)


def _mark_sensitive(
    conf: Any, key: Any, pairs: set[tuple[Any, str]], values: set[str]
) -> Any:
    if isinstance(conf, dict):
        for k, v in conf.items():
            conf[k] = _mark_sensitive(v, k, pairs, values)
    elif isinstance(conf, list):
        conf[:] = [_mark_sensitive(v, key, pairs, values) for v in conf]
    elif (
        isinstance(conf, (str, int, float))
        and not isinstance(conf, (yaml_util.Sensitive, bool))
        and any(
            (_key_form(key), f) in pairs
            # Length of the value as written: "0x00123456" is 1193046 once validated
            or (len(str(conf)) >= 8 and f in values)
            for f in _user_forms(conf)
        )
    ):
        if isinstance(conf, str):
            wrapped = yaml_util.SensitiveStr(conf)
        elif isinstance(conf, float):
            wrapped = yaml_util.SensitiveFloat(conf)
        else:
            wrapped = yaml_util.SensitiveInt(conf)
        # Carry the per-field !secret name so shared values keep distinct
        # references in the dumped user-config snapshot.
        wrapped.secret_name = yaml_util.secret_name_of(conf)
        return wrapped
    return conf


def mark_sensitive_user_values(user_config: ConfigType, validated: ConfigType) -> None:
    """Mark values in the pre-validation snapshot that the schema marked sensitive.

    Matched by key name and value, since validators move fields (wifi's top-level
    ``password`` ends up under ``networks``). Substitution definitions have
    arbitrary names, so there sensitive values of 8 or more characters also match
    by value alone; shorter ones (a 4-digit PIN) only by name.
    """
    pairs: set[tuple[Any, str]] = set()
    values: set[str] = set()
    _collect_sensitive_values(validated, None, pairs, values)
    if not pairs:
        return
    for k, v in user_config.items():
        user_config[k] = _mark_sensitive(
            v, k, pairs, values if k == CONF_SUBSTITUTIONS else set()
        )


def read_config(
    command_line_substitutions: dict[str, Any],
    skip_external_update: bool = False,
    snapshot_user_config: bool = False,
) -> Config | None:
    _LOGGER.info("Reading configuration %s...", CORE.config_path)
    try:
        res = load_config(
            command_line_substitutions,
            skip_external_update=skip_external_update,
            snapshot_user_config=snapshot_user_config,
        )
    except EsphomeError as err:
        if CORE.error_format == ErrorFormat.LINE:
            _print_line_load_error(err)
        else:
            _LOGGER.error("Error while reading config: %s", err)
        return None
    if res.errors and CORE.error_format == ErrorFormat.LINE:
        _print_line_errors(res)
        return None
    if res.errors:
        if not CORE.verbose:
            res = strip_default_ids(res)

        safe_print(color(AnsiFore.BOLD_RED, "Failed config"))
        safe_print("")
        for path, domain in res.output_paths:
            if not res.is_in_error_path(path):
                continue

            errstr = color(AnsiFore.BOLD_RED, f"{domain}:")
            errline = line_info(res, path)
            if errline:
                errstr += f" {errline}"
            safe_print(errstr)
            split_dump = dump_dict(res, path)[0].splitlines()
            # find the last error message
            i = len(split_dump) - 1
            while i > 10 and "\033[" not in split_dump[i]:
                i = i - 1
            # discard lines more than 4 beyond the last error
            i = min(i + 4, len(split_dump))
            safe_print(indent("\n".join(split_dump[:i])))

        for err in res.errors:
            safe_print(color(AnsiFore.BOLD_RED, err.msg))
            safe_print("")

        return None
    return res
