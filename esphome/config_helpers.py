from collections.abc import Callable, Collection, Hashable
from dataclasses import dataclass

from esphome.const import (
    CONF_ID,
    CONF_LEVEL,
    CONF_LOGGER,
    CONF_PLATFORM,
    KEY_CORE,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    PlatformFramework,
)
from esphome.core import CORE, ID
from esphome.types import ConfigType
from esphome.util import OrderedDict

# Pre-build lookup map from (platform, framework) tuples to PlatformFramework enum
_PLATFORM_FRAMEWORK_LOOKUP = {
    (pf.value[0].value, pf.value[1].value): pf for pf in PlatformFramework
}


def merge_dicts_ordered(*dicts: dict) -> OrderedDict:
    """Merge multiple dicts into an OrderedDict, preserving key order.

    This is a helper to ensure that dictionary merging preserves OrderedDict type,
    which is important for operations like move_to_end().

    Args:
        *dicts: Variable number of dictionaries to merge (later dicts override earlier ones)

    Returns:
        OrderedDict with merged contents
    """
    result = OrderedDict()
    for d in dicts:
        if d:
            result.update(d)
    return result


class Extend:
    def __init__(self, value):
        self.value = value

    def __str__(self):
        return f"!extend {self.value}"

    def __repr__(self):
        return f"Extend({self.value})"

    def __eq__(self, b):
        """
        Check if two Extend objects contain the same ID.

        Only used in unit tests.
        """
        return isinstance(b, Extend) and self.value == b.value


class Remove:
    def __init__(self, value=None):
        self.value = value

    def __str__(self):
        return f"!remove {self.value}"

    def __repr__(self):
        return f"Remove({self.value})"

    def __eq__(self, b):
        """
        Check if two Remove objects contain the same ID.

        Only used in unit tests.
        """
        return isinstance(b, Remove) and self.value == b.value


def merge_config(old, new):
    if isinstance(new, Remove):
        return new
    if isinstance(new, dict):
        if not isinstance(old, dict):
            return new
        # Preserve OrderedDict type by copying to OrderedDict if either input is OrderedDict
        if isinstance(old, OrderedDict) or isinstance(new, OrderedDict):
            res = OrderedDict(old)
        else:
            res = old.copy()
        for k, v in new.items():
            res[k] = merge_config(old.get(k), v)
        return res
    if isinstance(new, list):
        if not isinstance(old, list):
            return new
        return old + new
    if new is None:
        return old

    return new


@dataclass
class MergedPlatformEntries:
    """The result of :func:`merge_platform_entries`."""

    # The whole domain list, with each group merged into its first entry's position
    entries: list[ConfigType]
    # The merged entry for each key, in the order the keys first appear
    merged: dict[Hashable, ConfigType]
    # How many entries were merged into each key's entry (1 means no merge)
    counts: dict[Hashable, int]


def merge_platform_entries(
    entries: list[ConfigType],
    platform: str,
    check: Callable[[ConfigType, ConfigType], None],
    key: Callable[[ConfigType], Hashable] = lambda conf: None,
) -> MergedPlatformEntries:
    """Merge the entries of one platform that share a key.

    Packages join lists, so a package and the device file can each list the same
    platform. Entries of ``platform`` with the same ``key`` are merged with
    :func:`merge_config` into the position of the first of them; every other entry
    keeps its order. A manual ID is kept over a later entry's ID, so ``check``
    sees it. ``check(merged, entry)`` runs before each merge and raises to
    refuse it.
    """
    result = MergedPlatformEntries([], {}, {})
    position: dict[Hashable, int] = {}
    for conf in entries:
        if conf.get(CONF_PLATFORM) != platform:
            result.entries.append(conf)
            continue
        conf_key = key(conf)
        if (merged := result.merged.get(conf_key)) is None:
            position[conf_key] = len(result.entries)
            result.entries.append(conf)
            result.merged[conf_key] = conf
            result.counts[conf_key] = 1
            continue
        check(merged, conf)
        kept_id = merged.get(CONF_ID)
        merged = merge_config(merged, conf)
        if isinstance(kept_id, ID) and kept_id.is_manual:
            # merge_config takes the later ID; an auto one must not replace the user's
            merged[CONF_ID] = kept_id
        result.entries[position[conf_key]] = merged
        result.merged[conf_key] = merged
        result.counts[conf_key] += 1
    return result


def frameworks_for_platforms(platforms: Collection[str]) -> set[PlatformFramework]:
    """All PlatformFramework members whose platform is in `platforms`.

    For FILTER_SOURCE_FILES maps that must stay in sync with a platform
    registry: deriving the framework set here means a platform added to the
    registry cannot validate and then fail at link on a filtered-out file.
    """
    known = {pf.value[0].value for pf in PlatformFramework}
    if unknown := set(platforms) - known:
        raise ValueError(f"unknown platform(s): {sorted(unknown)}")
    return {pf for pf in PlatformFramework if pf.value[0].value in platforms}


def filter_source_files_from_platform(
    files_map: dict[str, set[PlatformFramework]],
) -> Callable[[], list[str]]:
    """Helper to build a FILTER_SOURCE_FILES function from platform mapping.

    Args:
        files_map: Dict mapping filename to set of PlatformFramework enums
                  that should compile this file

    Returns:
        Function that returns list of files to exclude for current platform
    """

    def filter_source_files() -> list[str]:
        # Get current platform/framework
        core_data = CORE.data.get(KEY_CORE, {})
        target_platform = core_data.get(KEY_TARGET_PLATFORM)
        target_framework = core_data.get(KEY_TARGET_FRAMEWORK)

        if not target_platform or not target_framework:
            return []

        # Direct lookup of current PlatformFramework
        current_platform_framework = _PLATFORM_FRAMEWORK_LOOKUP.get(
            (target_platform, target_framework)
        )

        if not current_platform_framework:
            return []

        # Return files that should be excluded for current platform
        return [
            filename
            for filename, platforms in files_map.items()
            if current_platform_framework not in platforms
        ]

    return filter_source_files


def filter_source_files_from_defines(
    files_map: dict[str, str | tuple[str, ...]],
) -> Callable[[], list[str]]:
    """Helper to build a FILTER_SOURCE_FILES function from a define mapping.

    Args:
        files_map: Dict mapping filename to the define name (or tuple of
            define names) that keeps the file in the build; the file is
            excluded when none of its defines is set for the current config.

    Returns:
        Function that returns the files to exclude for the current config.
    """

    def filter_source_files() -> list[str]:
        defines = {define.name for define in CORE.defines}
        return [
            filename
            for filename, needed in files_map.items()
            if defines.isdisjoint((needed,) if isinstance(needed, str) else needed)
        ]

    return filter_source_files


def get_logger_level() -> str:
    """Get the configured logger level.

    This is used by components to determine what logging features to include
    based on the configured log level.

    Returns:
        The configured logger level string, defaults to "DEBUG" if not configured
    """
    # Check if logger config exists
    if CONF_LOGGER not in CORE.config:
        return "DEBUG"

    logger_config = CORE.config[CONF_LOGGER]
    return logger_config.get(CONF_LEVEL, "DEBUG")
