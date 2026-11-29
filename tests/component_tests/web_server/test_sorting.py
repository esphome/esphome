"""Tests for the web_server sorting tables."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome import codegen as cg
from esphome.components import web_server
from esphome.core import CORE, ID, EsphomeError

_GROUPS = (
    r"\{ProgmemStringRef::from_lit\(progmem_str\w*\), 40\.0f\}, "
    r"\{ProgmemStringRef::from_lit\(progmem_str\w*\), 50\.0f\}"
)
_ENTITIES = (
    r"\{[^{}]*in_last__pstorage\), \(&web_server::SORTING_GROUPS\[0\]\), -10\.0f\}, "
    r"\{[^{}]*in_first__pstorage\), \(&web_server::SORTING_GROUPS\[1\]\), 50\.0f\}, "
    r"\{[^{}]*weight_only__pstorage\), nullptr, 5\.0f\}"
)


def _table(main_cpp: str, name: str) -> str:
    match = re.search(
        rf"^ESPHOME_FLASH_CONSTINIT decltype\(web_server::{name}\) web_server::{name} PROGMEM = \{{\{{(.*)\}}\}};$",
        main_cpp,
        re.MULTILINE,
    )
    assert match is not None, f"{name} table not emitted"
    return match.group(1)


@pytest.mark.parametrize(
    ("yaml", "group_count", "entity_count", "groups", "entities"),
    [
        # Groups in config order (not hash() values, which changed every run); entities point at them
        ("sorting.yaml", 2, 3, _GROUPS, _ENTITIES),
        # Weights without groups: an empty group table
        (
            "sorting_weight_only.yaml",
            0,
            1,
            "",
            r"\{[^{}]*weight_only__pstorage\), nullptr, 5\.0f\}",
        ),
        # An int id that is not a sorting group gives no group instead of failing codegen
        (
            "sorting_non_group_id.yaml",
            0,
            1,
            "",
            r"\{[^{}]*not_a_group__pstorage\), nullptr, 50\.0f\}",
        ),
        # Groups without sorted entities: an empty entity table
        (
            "sorting_groups_only.yaml",
            1,
            0,
            r"\{ProgmemStringRef::from_lit\(progmem_str\w*\), 50\.0f\}",
            "",
        ),
    ],
)
def test_sorting_tables(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    yaml: str,
    group_count: int,
    entity_count: int,
    groups: str,
    entities: str,
) -> None:
    """Both tables and their count defines come from the config."""
    main_cpp = generate_main(component_config_path(yaml))

    defines = {define.name: str(define.value) for define in CORE.defines}
    assert defines["WEBSERVER_SORTING_GROUP_COUNT"] == str(group_count)
    assert defines["WEBSERVER_SORTING_ENTITY_COUNT"] == str(entity_count)
    assert re.fullmatch(groups, _table(main_cpp, "SORTING_GROUPS"))
    assert re.fullmatch(entities, _table(main_cpp, "SORTING_ENTITIES"))
    assert f"static_assert(WEBSERVER_SORTING_GROUP_COUNT == {group_count}," in main_cpp
    assert (
        f"static_assert(WEBSERVER_SORTING_ENTITY_COUNT == {entity_count}," in main_cpp
    )


def test_sorting_group_names_in_flash(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Group names are shared PROGMEM strings on ESP8266."""
    main_cpp = generate_main(component_config_path("sorting.yaml"))

    assert 'progmem_str[] PROGMEM = "Displayed Last";' in main_cpp
    assert 'progmem_str_2[] PROGMEM = "Displayed First";' in main_cpp


def _new_switch(name: str) -> cg.MockObj:
    return cg.new_Pvariable(
        ID(name, is_declaration=True, type=cg.esphome_ns.class_("Switch"))
    )


def test_runtime_pointer_is_rejected() -> None:
    runtime = cg.Pvariable(
        ID("runtime_switch", is_declaration=True, type=cg.esphome_ns.class_("Switch")),
        cg.RawExpression("make_switch()"),
    )
    CORE.add_job(web_server.add_entity_config, runtime, {})
    with pytest.raises(EsphomeError, match=r"cg\.new_Pvariable to be sorted"):
        CORE.flush_tasks()


def test_entity_added_after_emit_is_rejected() -> None:
    CORE.add_job(web_server._emit_sorting_tables, [])
    CORE.flush_tasks()
    CORE.add_job(web_server.add_entity_config, _new_switch("too_late"), {})
    with pytest.raises(EsphomeError, match="after the web_server sorting tables"):
        CORE.flush_tasks()


def test_count_define_override_is_rejected() -> None:
    CORE.add_job(web_server.add_entity_config, _new_switch("only_one"), {})
    cg.add_define("WEBSERVER_SORTING_ENTITY_COUNT", 32)
    CORE.add_job(web_server._emit_sorting_tables, [])
    with pytest.raises(
        EsphomeError, match="WEBSERVER_SORTING_ENTITY_COUNT is defined as 32"
    ):
        CORE.flush_tasks()
