"""The family generator picks up the hooks a family's gpio.py and schema.py define."""

from __future__ import annotations

import ast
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


def _generate(
    generator: ModuleType,
    tmp_path: Path,
    schema: str | None = None,
    gpio: str | None = None,
) -> ast.Module:
    for name, code in (("schema.py", schema), ("gpio.py", gpio)):
        if code is not None:
            tmp_path.joinpath(name).write_text(code, encoding="utf-8")
    generator.write_component_code(tmp_path, "family")
    return ast.parse(tmp_path.joinpath("__init__.py").read_text(encoding="utf-8"))


def _imports(tree: ast.Module, module: str) -> set[str]:
    return {
        alias.name
        for node in tree.body
        if isinstance(node, ast.ImportFrom) and node.module == module
        for alias in node.names
    }


def _assigned(tree: ast.Module, name: str) -> str:
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(
            isinstance(t, ast.Name) and t.id == name for t in node.targets
        ):
            return ast.unparse(node.value)
    raise AssertionError(f"{name} is not assigned")


def _to_code_calls(tree: ast.Module) -> list[str]:
    func = next(
        node
        for node in tree.body
        if isinstance(node, ast.AsyncFunctionDef) and node.name == "to_code"
    )
    return [
        ast.unparse(node.value.func)
        for node in ast.walk(func)
        if isinstance(node, ast.Await)
    ]


def _component_data(tree: ast.Module) -> dict[str, str]:
    call = next(
        node.value
        for node in tree.body
        if isinstance(node, ast.Assign) and node.targets[0].id == "COMPONENT_DATA"
    )
    return {kw.arg: ast.unparse(kw.value) for kw in call.keywords}


def test_no_extensions_keep_the_plain_family(
    generator: ModuleType, tmp_path: Path
) -> None:
    tree = _generate(generator, tmp_path)
    assert not _imports(tree, "schema")
    assert not _imports(tree, "gpio")
    assert _assigned(tree, "CONFIG_SCHEMA") == "libretiny.BASE_SCHEMA.extend({})"
    assert _assigned(tree, "PIN_SCHEMA") == "libretiny.gpio.BASE_PIN_SCHEMA"
    assert _to_code_calls(tree) == ["libretiny.component_to_code"]


def test_defined_hooks_are_imported_and_called(
    generator: ModuleType, tmp_path: Path
) -> None:
    tree = _generate(
        generator,
        tmp_path,
        schema="COMPONENT_SCHEMA = {}\n"
        "COMPONENT_PIN_SCHEMA = {}\n"
        "FINAL_VALIDATE_SCHEMA = None\n"
        "async def component_extra_to_code(config):\n"
        "    pass\n",
        gpio="def validate_pin(value):\n"
        "    return value\n"
        "def validate_usage(value):\n"
        "    return value\n",
    )
    assert _imports(tree, "schema") == {
        "COMPONENT_SCHEMA",
        "COMPONENT_PIN_SCHEMA",
        "FINAL_VALIDATE_SCHEMA",
        "component_extra_to_code",
    }
    assert _imports(tree, "gpio") == {"validate_pin", "validate_usage"}
    assert (
        _assigned(tree, "CONFIG_SCHEMA")
        == "libretiny.BASE_SCHEMA.extend(COMPONENT_SCHEMA)"
    )
    assert (
        _assigned(tree, "PIN_SCHEMA")
        == "libretiny.gpio.BASE_PIN_SCHEMA.extend(COMPONENT_PIN_SCHEMA)"
    )
    assert _component_data(tree)["pin_validation"] == "validate_pin"
    assert _component_data(tree)["usage_validation"] == "validate_usage"
    # the family's code runs after the shared LibreTiny code
    assert _to_code_calls(tree) == [
        "libretiny.component_to_code",
        "component_extra_to_code",
    ]


def test_hooks_named_only_in_comments_are_ignored(
    generator: ModuleType, tmp_path: Path
) -> None:
    tree = _generate(
        generator,
        tmp_path,
        schema='"""Could set COMPONENT_SCHEMA or FINAL_VALIDATE_SCHEMA."""\n'
        "# async def component_extra_to_code(config):\n"
        "def helper():\n"
        "    COMPONENT_PIN_SCHEMA = None\n",
        gpio="# validate_pin\ndef validate_pin_mode(value):\n    return value\n",
    )
    assert not _imports(tree, "schema")
    assert not _imports(tree, "gpio")
    assert _component_data(tree)["pin_validation"] == "None"
    assert _to_code_calls(tree) == ["libretiny.component_to_code"]


def test_generated_pin_schema_base_exists() -> None:
    from esphome.components import libretiny

    libretiny.gpio.BASE_PIN_SCHEMA.extend({})
