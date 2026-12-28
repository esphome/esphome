"""Helper functions for memory analysis."""

from functools import cache
from pathlib import Path
from typing import TYPE_CHECKING

from .const import PLACEHOLDER_SECTION_MARKERS, SECTION_MAPPING

if TYPE_CHECKING:
    from esphome.types import ConfigType

# Import namespace constant from parent module
# Note: This would create a circular import if done at module level,
# so we'll define it locally here as well
_NAMESPACE_ESPHOME = "esphome::"


# Get the list of actual ESPHome components by scanning the components directory
@cache
def get_esphome_components():
    """Get set of actual ESPHome components from the components directory."""
    # Find the components directory relative to this file
    # Go up two levels from analyze_memory/helpers.py to esphome/
    current_dir = Path(__file__).parent.parent
    components_dir = current_dir / "components"

    if not components_dir.exists() or not components_dir.is_dir():
        return frozenset()

    return frozenset(
        item.name
        for item in components_dir.iterdir()
        if item.is_dir()
        and not item.name.startswith(".")
        and not item.name.startswith("__")
    )


@cache
def get_component_class_patterns(component_name: str) -> list[str]:
    """Generate component class name patterns for symbol matching.

    Args:
        component_name: The component name (e.g., "ota", "wifi", "api")

    Returns:
        List of pattern strings to match against demangled symbols
    """
    component_upper = component_name.upper()
    component_camel = component_name.replace("_", "").title()
    return [
        f"{_NAMESPACE_ESPHOME}{component_upper}Component",  # e.g., esphome::OTAComponent
        f"{_NAMESPACE_ESPHOME}ESPHome{component_upper}Component",  # e.g., esphome::ESPHomeOTAComponent
        f"{_NAMESPACE_ESPHOME}{component_camel}Component",  # e.g., esphome::OtaComponent
        f"{_NAMESPACE_ESPHOME}ESPHome{component_camel}Component",  # e.g., esphome::ESPHomeOtaComponent
    ]


def map_section_name(raw_section: str) -> str | None:
    """Map raw section name to standard section.

    Args:
        raw_section: Raw section name from ELF file (e.g., ".iram0.text", ".rodata.str1.1")

    Returns:
        Standard section name (".text", ".rodata", ".data", ".bss") or None
    """
    if any(marker in raw_section for marker in PLACEHOLDER_SECTION_MARKERS):
        return None
    for standard_section, patterns in SECTION_MAPPING.items():
        if any(pattern in raw_section for pattern in patterns):
            return standard_section
    return None


def parse_symbol_line(line: str) -> tuple[str, str, int, str] | None:
    """Parse a single symbol line from objdump output.

    Args:
        line: Line from objdump -t output

    Returns:
        Tuple of (section, name, size, address) or None if not a valid symbol.
        Format: address l/g w/d F/O section size name
        Example: 40084870 l     F .iram0.text    00000000 _xt_user_exc
    """
    parts = line.split()
    if len(parts) < 5:
        return None

    try:
        # Validate and extract address
        address = parts[0]
        int(address, 16)
    except ValueError:
        return None

    # Look for F (function) or O (object) flag
    if "F" not in parts and "O" not in parts:
        return None

    # Find section, size, and name
    # Try each part as a potential section name
    for i, part in enumerate(parts):
        # Skip parts that are clearly flags, addresses, or other metadata
        # Sections start with '.' (standard ELF) or are known section names (Zephyr)
        section = map_section_name(part)
        if not section:
            continue

        # Need at least size field after section
        if i + 1 >= len(parts):
            break

        try:
            size = int(parts[i + 1], 16)
        except ValueError:
            break

        # Need symbol name and non-zero size
        if i + 2 >= len(parts) or size == 0:
            break

        name = " ".join(parts[i + 2 :])
        return (section, name, size, address)

    return None


def describe_auto_ids(config: "ConfigType") -> dict[str, str]:
    """Label each generated id with its type and where it sits in the YAML.

    "applyaction_id_3" -> "ApplyAction switch.turn_on in gate.open_action.then[0]"; the
    path starts at the nearest block with a user-set id, or at the top-level key.
    """
    from esphome.automation import ACTION_REGISTRY, CONDITION_REGISTRY
    from esphome.config import iter_ids
    from esphome.const import CONF_ID, CONF_TYPE_ID
    from esphome.core import ID
    from esphome.yaml_util import _fmt_segment

    labels: dict[str, str] = {}
    for id_, path in iter_ids(config):
        if not id_.is_declaration or id_.is_manual or id_.type is None:
            continue
        segment = path[:-1]
        node = config
        for depth, key in enumerate(path[:-1], 1):
            node = node[key]
            # Any user-set id the block declares: id, trigger_id, automation_id, ...
            if isinstance(node, dict) and (
                owner := next(
                    (
                        v
                        for v in (node.get(CONF_ID), *node.values())
                        if isinstance(v, ID) and v.is_manual and v.is_declaration
                    ),
                    None,
                )
            ):
                segment = [owner.id, *path[depth:-1]]
        type_name = str(id_.type).split("<", 1)[0].rsplit("::", 1)[-1]
        # An action's or condition's type_id sits next to its registry key ("delay",
        # "switch.turn_on"); other type_id users (remote_receiver) have none
        if path[-1] == CONF_TYPE_ID and (
            action := next(
                (k for k in node if k in ACTION_REGISTRY or k in CONDITION_REGISTRY),
                None,
            )
        ):
            type_name = f"{type_name} {action}"
        labels[id_.id] = f"{type_name} in {_fmt_segment(segment, sep='.')}"
    return labels
