"""Tests for the web_server sorting tables."""

from collections.abc import Callable
import os
from pathlib import Path
import re
import subprocess
import sys

from esphome.core import CORE

_GENERATE = """
import sys
from pathlib import Path
from esphome.__main__ import generate_cpp_contents
from esphome.config import read_config
from esphome.core import CORE
CORE.config_path = Path(sys.argv[1])
CORE.config = read_config({})
generate_cpp_contents(CORE.config)
print(CORE.cpp_global_section + CORE.cpp_main_section)
"""


def _table(main_cpp: str, name: str) -> str:
    match = re.search(
        rf"^ESPHOME_FLASH_CONSTINIT decltype\(web_server::{name}\) web_server::{name} PROGMEM = \{{\{{(.*)\}}\}};$",
        main_cpp,
        re.MULTILINE,
    )
    assert match is not None, f"{name} table not emitted"
    return match.group(1)


def test_sorting_tables(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Groups are numbered in config order and entities point at their group."""
    main_cpp = generate_main(component_config_path("sorting.yaml"))

    defines = {define.name: str(define.value) for define in CORE.defines}
    assert defines["WEBSERVER_SORTING_GROUP_COUNT"] == "2"
    assert defines["WEBSERVER_SORTING_ENTITY_COUNT"] == "3"
    groups = _table(main_cpp, "SORTING_GROUPS")
    assert re.fullmatch(
        r"\{ProgmemStringRef::from_lit\((progmem_str\w*)\), 40\.0f\}, "
        r"\{ProgmemStringRef::from_lit\((progmem_str\w*)\), 50\.0f\}",
        groups,
    )
    assert 'progmem_str[] PROGMEM = "Displayed Last";' in main_cpp
    assert 'progmem_str_2[] PROGMEM = "Displayed First";' in main_cpp

    entities = _table(main_cpp, "SORTING_ENTITIES")
    assert re.fullmatch(
        r"\{[^{}]*in_last__pstorage\), \(&web_server::SORTING_GROUPS\[0\]\), -10\.0f\}, "
        r"\{[^{}]*in_first__pstorage\), \(&web_server::SORTING_GROUPS\[1\]\), 50\.0f\}, "
        r"\{[^{}]*weight_only__pstorage\), nullptr, 5\.0f\}",
        entities,
    )
    # Nothing is left for setup() to fill in
    assert "add_entity_config" not in main_cpp
    assert "add_sorting_group" not in main_cpp


def test_sorting_weight_only_empty_group_table(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Weights without sorting groups emit an empty group table."""
    main_cpp = generate_main(component_config_path("sorting_weight_only.yaml"))

    defines = {define.name: str(define.value) for define in CORE.defines}
    assert defines["WEBSERVER_SORTING_GROUP_COUNT"] == "0"
    assert defines["WEBSERVER_SORTING_ENTITY_COUNT"] == "1"
    assert _table(main_cpp, "SORTING_GROUPS") == ""
    assert re.fullmatch(
        r"\{[^{}]*weight_only__pstorage\), nullptr, 5\.0f\}",
        _table(main_cpp, "SORTING_ENTITIES"),
    )


def test_sorting_groups_only_empty_entity_table(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Sorting groups without sorted entities emit an empty entity table."""
    main_cpp = generate_main(component_config_path("sorting_groups_only.yaml"))

    defines = {define.name: str(define.value) for define in CORE.defines}
    assert defines["WEBSERVER_SORTING_GROUP_COUNT"] == "1"
    assert defines["WEBSERVER_SORTING_ENTITY_COUNT"] == "0"
    assert _table(main_cpp, "SORTING_ENTITIES") == ""


def test_sorting_codegen_is_deterministic(
    component_config_path: Callable[[str], Path],
) -> None:
    """Sorting used to emit Python hash() values, which change per process and forced a rebuild."""

    def generate(seed: str) -> str:
        return subprocess.run(
            [
                sys.executable,
                "-c",
                _GENERATE,
                str(component_config_path("sorting.yaml")),
            ],
            env={**os.environ, "PYTHONHASHSEED": seed},
            capture_output=True,
            text=True,
            check=True,
        ).stdout

    first = generate("1")
    assert first == generate("2")
    assert "SORTING_ENTITIES" in first
