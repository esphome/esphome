"""The family generator picks up the hooks a family's schema.py defines."""

from __future__ import annotations

import importlib
from pathlib import Path
import sys
from types import ModuleType

import pytest


@pytest.fixture
def generator(monkeypatch: pytest.MonkeyPatch) -> ModuleType:
    # black and ltchiptool are only needed to run the generator, not by the tests
    black = ModuleType("black")
    black.FileMode = lambda: None
    black.format_str = lambda code, mode: code
    ltchiptool = ModuleType("ltchiptool")
    ltchiptool.Board = ltchiptool.Family = object
    util = ModuleType("ltchiptool.util")
    lvm = ModuleType("ltchiptool.util.lvm")
    lvm.LVM = object
    for name, module in (
        ("black", black),
        ("ltchiptool", ltchiptool),
        ("ltchiptool.util", util),
        ("ltchiptool.util.lvm", lvm),
    ):
        monkeypatch.setitem(sys.modules, name, module)
    monkeypatch.delitem(
        sys.modules, "esphome.components.libretiny.generate_components", raising=False
    )
    return importlib.import_module("esphome.components.libretiny.generate_components")


def _generate(generator: ModuleType, tmp_path: Path, schema: str | None) -> str:
    if schema is not None:
        tmp_path.joinpath("schema.py").write_text(schema, encoding="utf-8")
    generator.write_component_code(tmp_path, "family")
    return tmp_path.joinpath("__init__.py").read_text(encoding="utf-8")


def test_no_schema_keeps_the_plain_family(
    generator: ModuleType, tmp_path: Path
) -> None:
    code = _generate(generator, tmp_path, None)
    assert "from .schema import" not in code
    assert "return await libretiny.component_to_code(config)" in code


def test_defined_hooks_are_imported_and_called(
    generator: ModuleType, tmp_path: Path
) -> None:
    code = _generate(
        generator,
        tmp_path,
        "COMPONENT_SCHEMA = {}\n"
        "FINAL_VALIDATE_SCHEMA = None\n"
        "async def component_extra_to_code(config):\n"
        "    pass\n",
    )
    assert "from .schema import COMPONENT_SCHEMA, component_extra_to_code" in code
    assert "from .schema import FINAL_VALIDATE_SCHEMA  # noqa: F401" in code
    assert "await component_extra_to_code(config)" in code


def test_hooks_named_only_in_comments_are_ignored(
    generator: ModuleType, tmp_path: Path
) -> None:
    code = _generate(
        generator,
        tmp_path,
        '"""Could set COMPONENT_SCHEMA or FINAL_VALIDATE_SCHEMA."""\n'
        "# async def component_extra_to_code(config):\n"
        "def helper():\n"
        "    COMPONENT_PIN_SCHEMA = None\n",
    )
    assert "from .schema import" not in code
    assert "component_extra_to_code" not in code.split('"""')[-1]
