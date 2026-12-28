"""Tests for the web_server sorting tables."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome import codegen as cg
from esphome.components import web_server
from esphome.core import CORE, ID, EsphomeError
from tests.testing_helpers import get_define_value

_GROUPS = (
    r"\{ProgmemStringRef::from_lit\(progmem_str\), 40\.0f\}, "
    r"\{ProgmemStringRef::from_lit\(progmem_str_2\), 50\.0f\}"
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
    ("yaml", "group_count", "entity_count", "groups", "entities", "strings"),
    [
        # Groups in config order (not hash() values, which changed every run); entities point at
        # them, and the group names are shared PROGMEM strings on ESP8266
        (
            "sorting.yaml",
            2,
            3,
            _GROUPS,
            _ENTITIES,
            (
                'progmem_str[] PROGMEM = "Displayed Last";',
                'progmem_str_2[] PROGMEM = "Displayed First";',
            ),
        ),
        # Weights without groups: an empty group table
        (
            "sorting_weight_only.yaml",
            0,
            1,
            "",
            r"\{[^{}]*weight_only__pstorage\), nullptr, 5\.0f\}",
            (),
        ),
        # An int id that is not a sorting group gives no group instead of failing codegen
        (
            "sorting_non_group_id.yaml",
            0,
            1,
            "",
            r"\{[^{}]*not_a_group__pstorage\), nullptr, 50\.0f\}",
            (),
        ),
        # Groups without sorted entities: an empty entity table
        (
            "sorting_groups_only.yaml",
            1,
            0,
            r"\{ProgmemStringRef::from_lit\(progmem_str\w*\), 50\.0f\}",
            "",
            ('progmem_str[] PROGMEM = "Only group";',),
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
    strings: tuple[str, ...],
) -> None:
    """Both tables and their count defines come from the config."""
    main_cpp = generate_main(component_config_path(yaml))

    assert get_define_value("WEBSERVER_SORTING_GROUP_COUNT") == str(group_count)
    assert get_define_value("WEBSERVER_SORTING_ENTITY_COUNT") == str(entity_count)
    for string in strings:
        assert string in main_cpp
    assert re.fullmatch(groups, _table(main_cpp, "SORTING_GROUPS"))
    assert re.fullmatch(entities, _table(main_cpp, "SORTING_ENTITIES"))
    assert f"static_assert(WEBSERVER_SORTING_GROUP_COUNT == {group_count}," in main_cpp
    assert (
        f"static_assert(WEBSERVER_SORTING_ENTITY_COUNT == {entity_count}," in main_cpp
    )


def _switch(name: str, rhs: cg.Expression | None = None) -> cg.MockObj:
    """A static switch, or a runtime pointer to one when ``rhs`` is given."""
    id_ = ID(name, is_declaration=True, type=cg.esphome_ns.class_("Switch"))
    return cg.new_Pvariable(id_) if rhs is None else cg.Pvariable(id_, rhs)


def test_runtime_pointer_is_rejected() -> None:
    runtime = _switch("runtime_switch", cg.RawExpression("make_switch()"))
    CORE.add_job(web_server.add_entity_config, runtime, {})
    with pytest.raises(EsphomeError, match=r"cg\.new_Pvariable to be sorted"):
        CORE.flush_tasks()


def test_entity_added_after_emit_is_rejected() -> None:
    CORE.add_job(web_server._emit_sorting_tables, [])
    CORE.flush_tasks()
    # Nothing to sort emits nothing
    names = {define.name for define in CORE.defines}
    assert not names & {
        "USE_WEBSERVER_SORTING",
        "WEBSERVER_SORTING_GROUP_COUNT",
        "WEBSERVER_SORTING_ENTITY_COUNT",
    }
    assert "SORTING_GROUPS" not in CORE.cpp_global_section
    assert "SORTING_ENTITIES" not in CORE.cpp_global_section
    CORE.add_job(web_server.add_entity_config, _switch("too_late"), {})
    with pytest.raises(EsphomeError, match="after the web_server sorting tables"):
        CORE.flush_tasks()


def test_count_define_override_is_rejected() -> None:
    CORE.add_job(web_server.add_entity_config, _switch("only_one"), {})
    cg.add_define("WEBSERVER_SORTING_ENTITY_COUNT", 32)
    CORE.add_job(web_server._emit_sorting_tables, [])
    with pytest.raises(
        EsphomeError, match="WEBSERVER_SORTING_ENTITY_COUNT is defined as 32"
    ):
        CORE.flush_tasks()
