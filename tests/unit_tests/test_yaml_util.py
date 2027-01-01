from collections.abc import Callable, Generator
import importlib.util
import io
import os
from pathlib import Path
import shutil
import sys
from types import ModuleType, SimpleNamespace
from unittest.mock import patch

import pytest
import yaml

from esphome import core, yaml_util
from esphome.components import substitutions
from esphome.config_helpers import Extend, Remove
import esphome.config_validation as cv
from esphome.core import DocumentLocation, DocumentRange, EsphomeError
from esphome.util import OrderedDict
from esphome.yaml_util import (
    DiscoveredYamlFiles,
    ESPHomeDataBase,
    ESPLiteralValue,
    SensitiveFloat,
    SensitiveStr,
    discover_user_yaml_files,
    force_load_include_files,
    format_path,
    make_data_base,
    make_literal,
)


@pytest.fixture(autouse=True)
def clear_core_frontmatter() -> None:
    """Reset CORE.frontmatter between tests."""
    core.CORE.frontmatter = {}
    yield
    core.CORE.frontmatter = {}


@pytest.fixture(scope="module")
def pure_python_yaml_util() -> Generator[ModuleType]:
    """A copy of esphome.yaml_util imported as if libyaml were not installed."""
    name = "esphome._yaml_util_pure"
    spec = importlib.util.spec_from_file_location(name, yaml_util.__file__)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module  # dataclass(slots=True) needs the module registered
    try:
        with pytest.MonkeyPatch.context() as mp:
            # Without the attribute "from yaml import CSafeLoader" fails, as it
            # does when PyYAML is built without libyaml
            mp.delattr(yaml, "CSafeLoader", raising=False)
            spec.loader.exec_module(module)
        yield module
    finally:
        sys.modules.pop(name, None)


@pytest.fixture(params=["c", "pure_python"])
def yaml_util_module(request: pytest.FixtureRequest) -> ModuleType:
    """The real yaml_util, then the copy without libyaml, for each loading test."""
    if request.param == "c":
        return yaml_util
    module: ModuleType = request.getfixturevalue("pure_python_yaml_util")
    # The copy has its own caches; start each test with them empty
    module._SECRET_CACHE.clear()
    module._SECRET_VALUES.clear()
    module._LOADED_SECRET_NAMES.clear()
    return module


def test_pure_python_fallback_uses_pure_python_loader(
    pure_python_yaml_util: ModuleType,
) -> None:
    """Without libyaml the loader falls back to the pure Python SafeLoader."""
    assert pure_python_yaml_util.FastestAvailableSafeLoader is yaml.SafeLoader
    assert issubclass(pure_python_yaml_util.ESPHomeLoader, yaml.SafeLoader)
    if hasattr(yaml, "CSafeLoader"):
        assert not issubclass(pure_python_yaml_util.ESPHomeLoader, yaml.CSafeLoader)
    assert pure_python_yaml_util is not yaml_util
    assert sys.modules["esphome.yaml_util"] is yaml_util


def test_real_module_uses_fastest_available_loader() -> None:
    """The real module is untouched by the pure Python copy."""
    fastest = getattr(yaml, "CSafeLoader", yaml.SafeLoader)
    assert yaml_util.FastestAvailableSafeLoader is fastest
    assert issubclass(yaml_util.ESPHomeLoader, fastest)


def test_include(fixture_path: Path) -> None:
    """Test !include with and without vars, with and without conditions"""
    yaml_file = fixture_path / "yaml_util" / "includetest.yaml"

    actual = yaml_util.load_yaml(yaml_file)
    actual = substitutions.do_substitution_pass(actual, None)
    assert actual["esphome"]["name"] == "original"
    assert actual["esphome"]["name_add_mac_suffix"]
    assert actual["esphome"]["libraries"][0] == "Wire"
    assert actual["esp8266"]["board"] == "nodemcu"
    assert actual["wifi"]["ssid"] == "my_custom_ssid"


def test_include_with_no_file(fixture_path: Path, yaml_util_module: ModuleType) -> None:
    """Ensure that an error is emitted when the file field is missing."""
    yaml_file = fixture_path / "yaml_util" / "includetest_no_file.yaml"

    with pytest.raises(EsphomeError, match=r"Must include 'file'"):
        yaml_util_module.load_yaml(yaml_file)


def test_include_with_invalid_condition_type(
    fixture_path: Path, yaml_util_module: ModuleType
) -> None:
    """Ensure that an error is emitted when the condition field is an invalid type."""
    yaml_file = fixture_path / "yaml_util" / "includetest_invalid_condition_type.yaml"

    with pytest.raises(
        EsphomeError, match=r"Include 'condition' must be a boolean or string"
    ):
        yaml_util_module.load_yaml(yaml_file)


def test_loading_a_missing_file(fixture_path, yaml_util_module: ModuleType) -> None:
    """We throw EsphomeError when loading a missing file."""
    yaml_file = fixture_path / "yaml_util" / "missing.yaml"

    with pytest.raises(EsphomeError, match=r"missing.yaml"):
        yaml_util_module.load_yaml(yaml_file)


def test_parsing_with_custom_loader(fixture_path: Path) -> None:
    """Test custom loader used for vscode connection
    Default loader is tested in test_include
    """
    yaml_file = fixture_path / "yaml_util" / "includetest.yaml"

    loader_calls: list[Path] = []

    def custom_loader(fname: Path):
        loader_calls.append(fname)

    with yaml_file.open(encoding="utf-8") as f_handle:
        config = yaml_util.parse_yaml(yaml_file, f_handle, custom_loader)
        # substitute config to expand includes:
        substitutions.substitute(config, [], substitutions.ContextVars(), False)

    assert len(loader_calls) == 4
    assert loader_calls[0].parts[-2:] == ("includes", "included.yaml")
    assert loader_calls[1].parts[-2:] == ("includes", "true.yaml")
    assert loader_calls[2].parts[-2:] == ("includes", "list.yaml")
    assert loader_calls[3].parts[-2:] == ("includes", "scalar.yaml")


def test_construct_secret_simple(
    fixture_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test loading a YAML file with !secret tags."""
    yaml_file = fixture_path / "yaml_util" / "test_secret.yaml"

    actual = yaml_util_module.load_yaml(yaml_file)

    # Check that secrets were properly loaded
    assert actual["wifi"]["password"] == "super_secret_wifi"
    assert actual["api"]["encryption"]["key"] == "0123456789abcdef"
    assert actual["sensor"][0]["id"] == "my_secret_value"


def test_construct_secret_missing(
    fixture_path: Path, tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test that missing secrets raise proper errors."""
    # Create a YAML file with a secret that doesn't exist
    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text(
        """
esphome:
  name: test

wifi:
  password: !secret nonexistent_secret
"""
    )

    # Create an empty secrets file
    secrets_yaml = tmp_path / "secrets.yaml"
    secrets_yaml.write_text("some_other_secret: value")

    with pytest.raises(EsphomeError, match="Secret 'nonexistent_secret' not defined"):
        yaml_util_module.load_yaml(test_yaml)


def test_construct_secret_no_secrets_file(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test that missing secrets.yaml file raises proper error."""
    # Create a YAML file with a secret but no secrets.yaml
    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text(
        """
wifi:
  password: !secret some_secret
"""
    )

    # Mock CORE.config_path to avoid NoneType error
    with (
        patch.object(core.CORE, "config_path", tmp_path / "main.yaml"),
        pytest.raises(EsphomeError, match="secrets.yaml"),
    ):
        yaml_util_module.load_yaml(test_yaml)


def test_construct_secret_fallback_to_main_config_dir(
    fixture_path: Path, tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test fallback to main config directory for secrets."""
    # Create a subdirectory with a YAML file that uses secrets
    subdir = tmp_path / "subdir"
    subdir.mkdir()

    test_yaml = subdir / "test.yaml"
    test_yaml.write_text(
        """
wifi:
  password: !secret test_secret
"""
    )

    # Create secrets.yaml in the main directory
    main_secrets = tmp_path / "secrets.yaml"
    main_secrets.write_text("test_secret: main_secret_value")

    # Mock CORE.config_path to point to main directory
    with patch.object(core.CORE, "config_path", tmp_path / "main.yaml"):
        actual = yaml_util_module.load_yaml(test_yaml)
        assert actual["wifi"]["password"] == "main_secret_value"


@pytest.mark.parametrize(
    ("document", "own_secrets", "expected"),
    [
        pytest.param("main.yaml", False, "env_value", id="main"),
        pytest.param("subdir/test.yaml", False, "env_value", id="include_fallback"),
        pytest.param("subdir/test.yaml", True, "beside_value", id="include_own"),
    ],
)
def test_construct_secret_secrets_file_env_replaces_main_secrets(
    tmp_path: Path,
    yaml_util_module: ModuleType,
    monkeypatch: pytest.MonkeyPatch,
    document: str,
    own_secrets: bool,
    expected: str,
) -> None:
    """$ESPHOME_SECRETS_FILE replaces the main config's secrets.yaml, also as the fallback."""
    config_dir = tmp_path / "config"
    test_yaml = _write(config_dir, document, "password: !secret test_secret\n")
    _write(config_dir, "secrets.yaml", "test_secret: config_dir_value\n")
    if own_secrets:
        _write(test_yaml.parent, "secrets.yaml", "test_secret: beside_value\n")
    override = _write(tmp_path, "private/esphome.yaml", "test_secret: env_value\n")
    monkeypatch.setenv("ESPHOME_SECRETS_FILE", str(override))

    with patch.object(core.CORE, "config_path", config_dir / "main.yaml"):
        actual = yaml_util_module.load_yaml(test_yaml)

    assert actual["password"] == expected


def test_construct_secret_secrets_file_env_missing(
    tmp_path: Path, yaml_util_module: ModuleType, monkeypatch: pytest.MonkeyPatch
) -> None:
    """A missing $ESPHOME_SECRETS_FILE is an error, with no fallback to secrets.yaml."""
    test_yaml = _write(tmp_path, "subdir/test.yaml", "password: !secret test_secret\n")
    _write(tmp_path, "secrets.yaml", "test_secret: config_dir_value\n")
    monkeypatch.setenv("ESPHOME_SECRETS_FILE", str(tmp_path / "missing.yaml"))

    with (
        patch.object(core.CORE, "config_path", tmp_path / "main.yaml"),
        pytest.raises(EsphomeError, match="missing.yaml"),
    ):
        yaml_util_module.load_yaml(test_yaml)


def test_secrets_file_override(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """Unset or empty means no override; a relative path is made absolute."""
    monkeypatch.delenv("ESPHOME_SECRETS_FILE", raising=False)
    assert yaml_util.secrets_file_override() is None
    monkeypatch.setenv("ESPHOME_SECRETS_FILE", "")
    assert yaml_util.secrets_file_override() is None
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv("ESPHOME_SECRETS_FILE", "private/esphome.yaml")
    assert yaml_util.secrets_file_override() == tmp_path / "private/esphome.yaml"


def test_secrets_path_for_secrets_file_env(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """secrets_path_for names $ESPHOME_SECRETS_FILE where the main secrets.yaml was."""
    _write(tmp_path, "secrets.yaml", "key: value\n")
    own = _write(tmp_path, "own/secrets.yaml", "key: value\n")
    override = _write(tmp_path, "private/esphome.yaml", "key: value\n")
    monkeypatch.setenv("ESPHOME_SECRETS_FILE", str(override))

    with patch.object(core.CORE, "config_path", tmp_path / "main.yaml"):
        assert yaml_util.secrets_path_for(tmp_path / "main.yaml") == override
        assert yaml_util.secrets_path_for(tmp_path / "none" / "x.yaml") == override
        assert yaml_util.secrets_path_for(tmp_path / "own" / "x.yaml") == own


def test_construct_include_dir_named(
    fixture_path: Path, tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test !include_dir_named directive."""
    # Copy fixture directory to temporary location
    src_dir = fixture_path / "yaml_util"
    dst_dir = tmp_path / "yaml_util"
    shutil.copytree(src_dir, dst_dir)

    # Create test YAML that uses include_dir_named
    test_yaml = dst_dir / "test_include_named.yaml"
    test_yaml.write_text(
        """
sensor: !include_dir_named named_dir
"""
    )

    actual = yaml_util_module.load_yaml(test_yaml)
    actual_sensor = actual["sensor"]

    # Check that files were loaded with their names as keys
    assert isinstance(actual_sensor, OrderedDict)
    assert "sensor1" in actual_sensor
    assert "sensor2" in actual_sensor
    assert "sensor3" in actual_sensor  # Files from subdirs are included with basename

    # Check content of loaded files
    assert actual_sensor["sensor1"]["platform"] == "template"
    assert actual_sensor["sensor1"]["name"] == "Sensor 1"
    assert actual_sensor["sensor2"]["platform"] == "template"
    assert actual_sensor["sensor2"]["name"] == "Sensor 2"

    # Check that subdirectory files are included with their basename
    assert actual_sensor["sensor3"]["platform"] == "template"
    assert actual_sensor["sensor3"]["name"] == "Sensor 3 in subdir"

    # Check that hidden files and non-YAML files are not included
    assert ".hidden" not in actual_sensor
    assert "not_yaml" not in actual_sensor


def test_construct_include_dir_named_empty_dir(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test !include_dir_named with empty directory."""
    # Create empty directory
    empty_dir = tmp_path / "empty_dir"
    empty_dir.mkdir()

    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text(
        """
sensor: !include_dir_named empty_dir
"""
    )

    actual = yaml_util_module.load_yaml(test_yaml)

    # Should return empty OrderedDict
    assert isinstance(actual["sensor"], OrderedDict)
    assert len(actual["sensor"]) == 0


def test_construct_include_dir_named_with_dots(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test that include_dir_named ignores files starting with dots."""
    # Create directory with various files
    test_dir = tmp_path / "test_dir"
    test_dir.mkdir()

    # Create visible file
    visible_file = test_dir / "visible.yaml"
    visible_file.write_text("key: visible_value")

    # Create hidden file
    hidden_file = test_dir / ".hidden.yaml"
    hidden_file.write_text("key: hidden_value")

    # Create hidden directory with files
    hidden_dir = test_dir / ".hidden_dir"
    hidden_dir.mkdir()
    hidden_subfile = hidden_dir / "subfile.yaml"
    hidden_subfile.write_text("key: hidden_subfile_value")

    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text(
        """
test: !include_dir_named test_dir
"""
    )

    actual = yaml_util_module.load_yaml(test_yaml)

    # Should only include visible file
    assert "visible" in actual["test"]
    assert actual["test"]["visible"]["key"] == "visible_value"

    # Should not include hidden files or directories
    assert ".hidden" not in actual["test"]
    assert ".hidden_dir" not in actual["test"]


def test_include_dir_list(tmp_path: Path, yaml_util_module: ModuleType) -> None:
    """!include_dir_list loads every .yaml file in the directory as a list."""
    test_dir = tmp_path / "test_dir"
    test_dir.mkdir()
    (test_dir / "a.yaml").write_text("key: value_a")
    (test_dir / "b.yaml").write_text("key: value_b")

    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text("test: !include_dir_list test_dir\n")

    actual = yaml_util_module.load_yaml(test_yaml)

    assert len(actual["test"]) == 2
    assert {entry["key"] for entry in actual["test"]} == {"value_a", "value_b"}


def test_include_dir_merge_list(tmp_path: Path, yaml_util_module: ModuleType) -> None:
    """!include_dir_merge_list concatenates the lists from every .yaml file."""
    test_dir = tmp_path / "test_dir"
    test_dir.mkdir()
    (test_dir / "a.yaml").write_text("- item_a1\n- item_a2\n")
    (test_dir / "b.yaml").write_text("- item_b1\n")

    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text("test: !include_dir_merge_list test_dir\n")

    actual = yaml_util_module.load_yaml(test_yaml)

    assert sorted(actual["test"]) == ["item_a1", "item_a2", "item_b1"]


def test_include_dir_merge_named(tmp_path: Path, yaml_util_module: ModuleType) -> None:
    """!include_dir_merge_named merges the mappings from every .yaml file."""
    test_dir = tmp_path / "test_dir"
    test_dir.mkdir()
    (test_dir / "a.yaml").write_text("key_a: value_a")
    (test_dir / "b.yaml").write_text("key_b: value_b")

    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text("test: !include_dir_merge_named test_dir\n")

    actual = yaml_util_module.load_yaml(test_yaml)

    assert actual["test"] == {"key_a": "value_a", "key_b": "value_b"}


def test_find_files_recursive(
    fixture_path: Path, tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test that find_files works recursively through include_dir_named."""
    # Copy fixture directory to temporary location
    src_dir = fixture_path / "yaml_util"
    dst_dir = tmp_path / "yaml_util"
    shutil.copytree(src_dir, dst_dir)

    # This indirectly tests _find_files by using include_dir_named
    test_yaml = dst_dir / "test_include_recursive.yaml"
    test_yaml.write_text(
        """
all_sensors: !include_dir_named named_dir
"""
    )

    actual = yaml_util_module.load_yaml(test_yaml)

    # Should find sensor1.yaml, sensor2.yaml, and subdir/sensor3.yaml (all flattened)
    assert len(actual["all_sensors"]) == 3
    assert "sensor1" in actual["all_sensors"]
    assert "sensor2" in actual["all_sensors"]
    assert "sensor3" in actual["all_sensors"]


def test_find_files_sorted(tmp_path: Path) -> None:
    """Files come back in name order, each directory's files before its
    subdirectories, whatever order the filesystem lists them in."""
    tree = {
        tmp_path: (["z_dir", "a_dir"], ["b.yaml", "a.yaml"]),
        tmp_path / "a_dir": ([], ["c.yaml"]),
        tmp_path / "z_dir": ([], ["d.yaml"]),
    }

    def fake_walk(top: Path) -> Generator[tuple[str, list[str], list[str]]]:
        dirs, files = (list(x) for x in tree[Path(top)])
        yield str(top), dirs, files
        for d in dirs:
            yield from fake_walk(Path(top) / d)

    with patch("esphome.yaml_util.os.walk", fake_walk):
        found = list(yaml_util.find_files(tmp_path, "*.yaml"))

    assert found == [
        tmp_path / "a.yaml",
        tmp_path / "b.yaml",
        tmp_path / "a_dir" / "c.yaml",
        tmp_path / "z_dir" / "d.yaml",
    ]


def test_include_dir_list_is_sorted(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    test_dir = tmp_path / "test_dir"
    (test_dir / "sub").mkdir(parents=True)
    for name in ("c", "a", "b"):
        (test_dir / f"{name}.yaml").write_text(f"key: {name}")
    (test_dir / "sub" / "d.yaml").write_text("key: d")
    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text("test: !include_dir_list test_dir\n")

    actual = yaml_util_module.load_yaml(test_yaml)

    assert [entry["key"] for entry in actual["test"]] == ["a", "b", "c", "d"]


def test_include_dir_named_duplicate_name_is_an_error(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Two files with the same name in different subdirectories would map to
    the same key, so one of them would be silently dropped."""
    test_dir = tmp_path / "test_dir"
    (test_dir / "sub").mkdir(parents=True)
    (test_dir / "a.yaml").write_text("key: top")
    (test_dir / "sub" / "a.yaml").write_text("key: sub")
    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text("test: !include_dir_named test_dir\n")

    with pytest.raises(EsphomeError, match="both use the key 'a'"):
        yaml_util_module.load_yaml(test_yaml)


def test_secret_values_tracking(
    fixture_path: Path, yaml_util_module: ModuleType
) -> None:
    """Test that secret values are properly tracked for dumping."""
    yaml_file = fixture_path / "yaml_util" / "test_secret.yaml"

    yaml_util_module.load_yaml(yaml_file)

    # Check that secret values are tracked
    assert "super_secret_wifi" in yaml_util_module._SECRET_VALUES
    assert yaml_util_module._SECRET_VALUES["super_secret_wifi"] == "wifi_password"
    assert "0123456789abcdef" in yaml_util_module._SECRET_VALUES
    assert yaml_util_module._SECRET_VALUES["0123456789abcdef"] == "api_key"


def test_dump_sort_keys() -> None:
    """Test that dump with sort_keys=True produces sorted output."""
    # Create a dict with unsorted keys
    data = {
        "zebra": 1,
        "alpha": 2,
        "nested": {
            "z_key": "z_value",
            "a_key": "a_value",
        },
    }

    # Without sort_keys, keys are in insertion order
    unsorted = yaml_util.dump(data, sort_keys=False)
    lines_unsorted = unsorted.strip().split("\n")
    # First key should be "zebra" (insertion order)
    assert lines_unsorted[0].startswith("zebra:")

    # With sort_keys, keys are alphabetically sorted
    sorted_dump = yaml_util.dump(data, sort_keys=True)
    lines_sorted = sorted_dump.strip().split("\n")
    # First key should be "alpha" (alphabetical order)
    assert lines_sorted[0].startswith("alpha:")
    # nested keys should also be sorted
    assert "a_key:" in sorted_dump
    assert sorted_dump.index("a_key:") < sorted_dump.index("z_key:")


def test_load_listener_removing_itself_does_not_skip_the_next(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, yaml_util_module: ModuleType
) -> None:
    """A listener that removes itself while notified does not skip the one after it."""
    yaml_file = tmp_path / "test.yaml"
    yaml_file.write_text("key: value\n")
    listeners: list[Callable[[Path], None]] = []
    monkeypatch.setattr(yaml_util_module, "load_listeners", listeners)
    seen: list[Path] = []

    def first(fname: Path) -> None:
        listeners.remove(first)

    listeners.extend((first, seen.append))
    yaml_util_module.load_yaml(yaml_file)

    assert seen == [yaml_file.resolve()]
    assert listeners == [seen.append]


def test_load_listeners_no_duplicate_load_on_top_level_include_failure(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A failed top-level !include must not report any file to load_listeners twice."""
    main = tmp_path / "main.yaml"
    main.write_text("!include missing.yaml\n")

    loaded: list[Path] = []
    yaml_util_module.load_listeners.append(loaded.append)
    try:
        with pytest.raises(EsphomeError):
            yaml_util_module.load_yaml(main)
    finally:
        yaml_util_module.load_listeners.remove(loaded.append)

    assert len(loaded) == len(set(loaded)), (
        f"Files loaded more than once during a failed top-level include: {loaded}"
    )


@pytest.mark.parametrize(
    "data",
    [
        {
            "key1": "value1",
            "key2": 42,
        },
        [1, 2, 3],
        "simple string",
    ],
)
def test_config_context_mixin(data) -> None:
    """Test that ConfigContext mixin correctly stores and retrieves context vars in a dict."""

    context_vars = {
        "var1": "context_value1",
        "var2": 100,
    }

    # Add context to the data
    tagged_data = yaml_util.add_context(data, context_vars)

    # Check that tagged_data has ConfigContext and correct vars
    assert isinstance(tagged_data, type(data))
    assert isinstance(tagged_data, yaml_util.ConfigContext)
    assert tagged_data.vars == context_vars

    # Check that original data is preserved
    assert tagged_data == data


def test_config_context_mixin_no_context() -> None:
    """Test that add_context does not tag data when no context vars are provided."""
    data = {"key": "value"}

    # Add context with None
    tagged_data = yaml_util.add_context(data, None)

    # Should return original data without tagging
    assert tagged_data is data
    assert not isinstance(tagged_data, yaml_util.ConfigContext)


def test_config_context_mixin_merge_contexts() -> None:
    """Test that add_context merges new context vars with existing ones."""
    data = {"key": "value"}

    initial_context = {
        "var1": "initial_value",
    }

    # First, add initial context
    tagged_data = yaml_util.add_context(data, initial_context)

    assert isinstance(tagged_data, yaml_util.ConfigContext)
    assert tagged_data.vars == initial_context

    # Now, add more context vars
    new_context = {
        "var2": "new_value",
        "var1": "overridden_value",  # This should override the initial var1
    }

    merged_tagged_data = yaml_util.add_context(tagged_data, new_context)

    # Check that merged_tagged_data has merged context vars
    expected_context = {
        "var1": "overridden_value",
        "var2": "new_value",
    }
    assert isinstance(merged_tagged_data, yaml_util.ConfigContext)
    assert merged_tagged_data.vars == expected_context

    # Check that original data is preserved
    assert merged_tagged_data == data


@pytest.mark.parametrize("data", [42, 3.14, True, None])
def test_config_context_non_taggable(data) -> None:
    """Test that add_context ignores non-string scalar values."""

    context_vars = {
        "var1": "context_value",
    }

    # Add context to the scalar data
    tagged_data = yaml_util.add_context(data, context_vars)

    # Check that tagged_data has ConfigContext and correct vars
    assert not isinstance(tagged_data, yaml_util.ConfigContext)

    # Check that original data is preserved
    assert tagged_data == data


def test_config_context_defaults_only() -> None:
    """Test that defaults: key is popped and used as context vars when no explicit vars given."""
    data = {"defaults": {"x": "1", "y": "2"}, "key": "value"}
    tagged = yaml_util.add_context(data, None)

    assert isinstance(tagged, yaml_util.ConfigContext)
    assert tagged.vars == {"x": "1", "y": "2"}
    assert "defaults" not in tagged


def test_config_context_defaults_explicit_vars_override() -> None:
    """Test that explicit vars take precedence over defaults: values."""
    data = {"defaults": {"x": "default_x", "z": "default_z"}, "key": "value"}
    tagged = yaml_util.add_context(data, {"x": "explicit_x", "w": "explicit_w"})

    assert isinstance(tagged, yaml_util.ConfigContext)
    assert tagged.vars == {"x": "explicit_x", "z": "default_z", "w": "explicit_w"}
    assert "defaults" not in tagged


def test_config_context_defaults_empty_raises() -> None:
    """Test that an empty defaults: key raises EsphomeError, not a bare TypeError.

    A ``defaults:`` block with an empty (or comments-only) body parses as None.
    Unpacking it used to fail with ``TypeError: 'NoneType' object is not a
    mapping``, which escapes the EsphomeError handler in resolve_include and
    reaches the user as an unhandled traceback naming no file.
    """
    data = {"defaults": None, "key": "value"}

    with pytest.raises(EsphomeError, match="'defaults' is empty"):
        yaml_util.add_context(data, None)


@pytest.mark.parametrize("defaults", ["oops", ["a", "b"], 42])
def test_config_context_defaults_non_mapping_raises(defaults) -> None:
    """Test that a non-mapping defaults: value raises EsphomeError naming the type."""
    data = {"defaults": defaults, "key": "value"}

    with pytest.raises(EsphomeError, match="'defaults' must be a key to value mapping"):
        yaml_util.add_context(data, None)


def test_represent_extend() -> None:
    """Test that Extend objects are dumped as plain !extend scalars."""
    assert yaml_util.dump({"key": Extend("my_id")}) == "key: !extend 'my_id'\n"


def test_represent_remove() -> None:
    """Test that Remove objects are dumped as plain !remove scalars."""
    assert yaml_util.dump({"key": Remove("my_id")}) == "key: !remove 'my_id'\n"


def test_represent_include_file() -> None:
    """Test that IncludeFile objects are dumped as !include scalars."""
    include = yaml_util.IncludeFile(
        Path("/fake/main.yaml"), "path/to/file.yaml", lambda _: {}
    )
    assert yaml_util.dump({"key": include}) == "key: !include 'path/to/file.yaml'\n"


def test_represent_include_file_with_vars() -> None:
    """Test that IncludeFile with vars is dumped as !include mapping form."""
    include = yaml_util.IncludeFile(
        Path("/fake/main.yaml"),
        "path/to/file.yaml",
        lambda _: {},
        vars={"key": "value"},
    )
    assert (
        yaml_util.dump({"key": include})
        == "key: !include\n  file: path/to/file.yaml\n  vars:\n    key: value\n"
    )


def test_represent_include_file_with_condition() -> None:
    """Test that IncludeFile with condition is dumped as !include mapping form."""
    include = yaml_util.IncludeFile(
        Path("/fake/main.yaml"),
        "path/to/file.yaml",
        lambda _: {},
        condition="true",
    )
    assert (
        yaml_util.dump({"key": include})
        == "key: !include\n  file: path/to/file.yaml\n  condition: 'true'\n"
    )


@pytest.mark.parametrize(
    ("value", "secrets", "expected"),
    [
        ("${x}", {}, "key: !literal '${x}'\n"),
        ({"a": "${x}"}, {}, "key: !literal\n  a: ${x}\n"),
        (["${x}"], {}, "key: !literal\n  - ${x}\n"),
        # A literal equal to a registered secret is written as the secret.
        ("hunter2", {"hunter2": "pw"}, "key: !secret 'pw'\n"),
    ],
    ids=["scalar", "mapping", "sequence", "secret"],
)
def test_represent_literal(
    value: object, secrets: dict[str, str], expected: str
) -> None:
    """`!literal` values keep their tag when dumped."""
    yaml_util._SECRET_VALUES.update(secrets)
    assert yaml_util.dump({"key": make_literal(value)}) == expected


def test_represent_include_file_with_data_base_mixin() -> None:
    """Test that IncludeFile wrapped with ESPHomeDataBase mixin is also dumped correctly.

    The YAML loader wraps IncludeFile via add_class_to_obj, creating a dynamic
    subclass. add_multi_representer must match this subclass through the MRO.
    """
    include = yaml_util.IncludeFile(
        Path("/fake/main.yaml"), "common/spi.yaml", lambda _: {}
    )
    wrapped = yaml_util.make_data_base(include)
    assert isinstance(wrapped, yaml_util.ESPHomeDataBase)
    assert yaml_util.dump({"pkg": wrapped}) == "pkg: !include 'common/spi.yaml'\n"


# ── IncludeFile unit tests ──────────────────────────────────────────────────


def test_include_file_repr(tmp_path: Path) -> None:
    """repr() includes the filename so it appears usefully in error messages."""
    parent = tmp_path / "main.yaml"
    include = yaml_util.IncludeFile(parent, "some/nested.yaml", lambda _: {})
    assert repr(include) == "IncludeFile(some/nested.yaml)"


def test_include_file_load_caches_result(tmp_path: Path) -> None:
    """load() invokes the yaml_loader only once; subsequent calls return the cached object."""
    parent = tmp_path / "main.yaml"
    content = {"key": "value"}
    call_count = 0

    def counting_loader(_):
        nonlocal call_count
        call_count += 1
        return content

    include = yaml_util.IncludeFile(parent, "child.yaml", counting_loader)
    first = include.load()
    second = include.load()

    assert call_count == 1
    assert first is second


def test_include_file_load_caches_none_result(tmp_path: Path) -> None:
    """load() caches None content (empty YAML files) and does not re-invoke the loader."""
    parent = tmp_path / "main.yaml"
    call_count = 0

    def counting_loader(_):
        nonlocal call_count
        call_count += 1

    include = yaml_util.IncludeFile(parent, "empty.yaml", counting_loader)
    first = include.load()
    second = include.load()

    assert call_count == 1
    assert first is None
    assert second is None


def test_include_file_load_raises_on_unresolved_expressions(tmp_path: Path) -> None:
    """load() raises if the filename contains unresolved substitutions or expressions."""
    parent = tmp_path / "main.yaml"
    include = yaml_util.IncludeFile(parent, "${undefined_var}.yaml", lambda _: {})
    with pytest.raises(cv.Invalid, match="unresolved"):
        include.load()


@pytest.mark.parametrize(
    ("filename", "expected"),
    [
        ("device-${platform}.yaml", True),
        ("$platform.yaml", True),
        ("${a + b}.yaml", True),  # Jinja expression
        ("device.yaml", False),
        ("path/to/device.yaml", False),
        ("my$file.yaml", True),  # $file is a valid substitution
        ("price-100$.yaml", False),  # $ at end, not followed by valid substitution
    ],
)
def test_include_file_has_unresolved_file(
    tmp_path: Path, filename: str, expected: bool
) -> None:
    """has_unresolved_file() detects substitution patterns in the filename."""
    parent = tmp_path / "main.yaml"
    include = yaml_util.IncludeFile(parent, filename, lambda _: {})
    assert include.has_unresolved_file() == expected


@pytest.mark.parametrize(
    ("condition", "expected"),
    [
        (None, False),
        (True, False),
        (False, False),
        ("true", False),
        ("false", False),
        ("$has_feature", True),  # whole substitution
        ("${has_feature}", True),  # whole substitution
        ("tr$ue", True),  # partial substitution
        ("$.", False),  # malformed substitution
        ("${1 == 1}", True),  # Jinja expression
        ("${", False),  # malformed expression
    ],
)
def test_include_file_has_unresolved_condition(
    tmp_path: Path, condition: bool | str | None, expected: bool
) -> None:
    """has_unresolved_condition() detects substitution patterns in the condition."""
    parent = tmp_path / "main.yaml"
    include = yaml_util.IncludeFile(
        parent, "device.yaml", lambda _: {}, condition=condition
    )
    assert include.has_unresolved_condition() == expected


@pytest.mark.parametrize(
    ("condition", "expected_result_or_error"),
    [
        (None, True),
        (True, True),
        (False, False),
        ("true", True),
        ("True", True),
        ("TRUE", True),
        ("yes", True),
        ("on", True),
        ("enable", True),
        ("false", False),
        ("False", False),
        ("FALSE", False),
        ("no", False),
        ("off", False),
        ("disable", False),
        (
            "$sub",
            "Cannot evaluate include condition for 'device.yaml' with unresolved substitutions",
        ),
        ("", "Cannot convert include condition for 'device.yaml' to a boolean"),
        ("trues", "Cannot convert include condition for 'device.yaml' to a boolean"),
    ],
)
def test_include_file_should_load(
    tmp_path: Path,
    condition: bool | str | None,
    expected_result_or_error: bool | str,
) -> None:
    """should_load() evaluates the condition and raises an error if it is malformed."""
    parent = tmp_path / "main.yaml"
    include = yaml_util.IncludeFile(
        parent, "device.yaml", lambda _: {}, condition=condition
    )
    if isinstance(expected_result_or_error, bool):
        assert include.should_load() == expected_result_or_error
    else:
        with pytest.raises(cv.Invalid, match=expected_result_or_error):
            include.should_load()


def test_mapping_include_non_string_file_rejected(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """The mapping !include form rejects a non-string 'file' with a clear error."""
    entry = tmp_path / "entry.yaml"
    entry.write_text("wifi: !include\n  file: [not, a, string]\n")
    with pytest.raises(EsphomeError, match="Include 'file' must be a string"):
        yaml_util_module.load_yaml(entry)


def test_include_file_templated_filename_stays_raw_string(tmp_path: Path) -> None:
    """A templated filename keeps its verbatim text (issue #18545)."""
    parent = tmp_path / "main.yaml"
    expr = '${ "bluetooth/proxy.yaml" if enable_bluetooth_proxy else "../empty.yaml" }'
    include = yaml_util.IncludeFile(parent, expr, lambda _: {})
    assert include.file == expr
    assert include.has_unresolved_file()
    assert repr(include) == f"IncludeFile({expr})"


def test_represent_include_file_templated() -> None:
    """Dumping a templated IncludeFile emits the raw expression unchanged."""
    expr = '${ "a/b.yaml" if flag else "../c.yaml" }'
    include = yaml_util.IncludeFile(Path("/fake/main.yaml"), expr, lambda _: {})
    assert yaml_util.dump({"key": include}) == f"key: !include '{expr}'\n"


def test_include_in_list_context() -> None:
    """!include of a file returning a list is handled correctly,
    including when that list itself contains a nested IncludeFile."""
    parent = Path("/fake/main.yaml")

    # The nested IncludeFile resolves to a plain string value
    inner = yaml_util.IncludeFile(parent, "inner.yaml", lambda _: "gamma")

    # The outer IncludeFile returns a list whose last element is itself an IncludeFile,
    # exercising the substitution pass's ability to recurse into loaded content.
    outer = yaml_util.IncludeFile(
        parent, "items.yaml", lambda _: ["alpha", "beta", inner]
    )

    config = OrderedDict({"values": outer})
    config = substitutions.do_substitution_pass(config)

    assert config["values"] == ["alpha", "beta", "gamma"]


def test_top_level_include_resolved_by_load_yaml(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """load_yaml resolves a top-level !include so callers always get a dict."""
    child = tmp_path / "child.yaml"
    child.write_text("key: value\n")
    main = tmp_path / "main.yaml"
    main.write_text("!include child.yaml\n")

    result = yaml_util_module.load_yaml(main)
    assert isinstance(result, dict)
    assert result["key"] == "value"


@pytest.mark.parametrize(
    ("condition", "expected_result_or_error"),
    [
        ("true", True),
        ("false", False),
        ('"TRUE"', True),
        ('"FALSE"', False),
        ('"x"', "Cannot convert include condition for 'child.yaml' to a boolean"),
        (
            "$sub",
            "Cannot evaluate include condition for 'child.yaml' with unresolved substitutions",
        ),
    ],
)
def test_top_level_include_with_condition_resolved_by_load_yaml(
    tmp_path: Path, condition: bool | str | None, expected_result_or_error: bool | str
) -> None:
    """load_yaml evaluates the condition for a top-level !include."""
    child = tmp_path / "child.yaml"
    child.write_text("key: value\n")
    main = tmp_path / "main.yaml"
    main.write_text(f"!include {{ file: child.yaml, condition: {condition} }}\n")

    if isinstance(expected_result_or_error, bool):
        result = yaml_util.load_yaml(main)
        assert isinstance(result, dict)
        if expected_result_or_error:
            assert result["key"] == "value"
        else:
            assert result == {}
    else:
        with pytest.raises(cv.Invalid, match=expected_result_or_error):
            result = yaml_util.load_yaml(main)


def test_include_plain_filename_loads_after_deferred_refactor() -> None:
    """!include with a plain filename (no $ expressions) still loads correctly.

    Regression guard: the deferred-loading refactor must not break the simple case.
    """
    parent = Path("/fake/main.yaml")
    include = yaml_util.IncludeFile(parent, "child.yaml", lambda _: {"answer": 42})

    config = OrderedDict({"result": include})
    config = substitutions.do_substitution_pass(config)

    assert config["result"]["answer"] == 42


def test_yaml_merge_include_with_filename_substitution_raises() -> None:
    """<<: !include ${expr} raises a clear error — substitutions in merge-key filenames
    are not yet supported, and the error message must say so."""
    yaml_text = "base:\n  existing: value\n  <<: !include ${filename}.yaml\n"
    with pytest.raises(
        EsphomeError,
        match="Substitution in include filename with merge keys is not supported yet",
    ):
        yaml_util.parse_yaml(
            Path("/fake/main.yaml"), io.StringIO(yaml_text), lambda _: {}
        )


def test_yaml_merge_include_with_condition_substitution_raises() -> None:
    """<<: !include { file: ${expr}, condition: {} } raises a clear error — substitutions in merge-key conditions
    are not yet supported, and the error message must say so."""
    yaml_text = "base:\n  existing: value\n  <<: !include\n    file: filename.yaml\n    condition: ${expr}\n"
    with pytest.raises(
        EsphomeError,
        match="Substitution in include condition with merge keys is not supported yet",
    ):
        yaml_util.parse_yaml(
            Path("/fake/main.yaml"), io.StringIO(yaml_text), lambda _: {}
        )


def test_yaml_merge_list_include_with_filename_substitution_raises() -> None:
    """Substitutions in include filenames within merge-key lists raise a clear error."""
    yaml_text = "base:\n  existing: value\n  <<:\n    - !include ${filename}.yaml\n"
    with pytest.raises(EsphomeError, match="not supported yet"):
        yaml_util.parse_yaml(
            Path("/fake/main.yaml"), io.StringIO(yaml_text), lambda _: {}
        )


def test_yaml_merge_chain_include_resolves() -> None:
    """Chained includes in merge keys resolve through multiple IncludeFile layers."""
    parent = Path("/fake/main.yaml")

    inner = yaml_util.IncludeFile(parent, "inner.yaml", lambda _: {"x": 1})
    outer = yaml_util.IncludeFile(parent, "outer.yaml", lambda _: inner)

    yaml_text = "base:\n  existing: value\n  <<: !include outer.yaml\n"
    config = yaml_util.parse_yaml(parent, io.StringIO(yaml_text), lambda _: outer)
    config = substitutions.do_substitution_pass(config)

    assert config["base"]["x"] == 1
    assert config["base"]["existing"] == "value"


def test_parse_yaml_custom_loader_resolves_root_include(
    yaml_util_module: ModuleType,
) -> None:
    """A document that is only `!include` is resolved for a custom loader too."""
    parent = Path("/fake/main.yaml")
    loader_calls: list[Path] = []

    def custom_loader(fname: Path) -> dict[str, int]:
        loader_calls.append(fname)
        return {"x": 1}

    config = yaml_util_module.parse_yaml(
        parent, io.StringIO("!include inner.yaml\n"), custom_loader
    )

    assert config == {"x": 1}
    assert loader_calls == [Path("/fake/inner.yaml")]


def test_yaml_merge_chain_include_depth_exceeded() -> None:
    """Chain includes in merge keys exceeding depth limit raise a clear error."""
    parent = Path("/fake/main.yaml")

    def self_referencing_loader(path: Path) -> yaml_util.IncludeFile:
        return yaml_util.IncludeFile(parent, path.name, self_referencing_loader)

    yaml_text = "base:\n  <<: !include loop.yaml\n"
    with pytest.raises(EsphomeError, match="Maximum include chain depth"):
        yaml_util.parse_yaml(parent, io.StringIO(yaml_text), self_referencing_loader)


def _located(value, doc: str, line: int, col: int):
    """Return *value* wrapped with a fake ESPHomeDataBase source location."""
    loc = DocumentLocation(doc, line, col)
    obj = make_data_base(value)
    if isinstance(obj, ESPHomeDataBase):
        obj._esp_range = DocumentRange(loc, loc)
    return obj


def test_format_path_no_location_info_returns_flat_path():
    """Plain path items with no esp_range produce a simple flat 'In:' line."""
    result = format_path(["wifi", "ssid"], None)
    assert result == "In: wifi->ssid"


def test_format_path_no_location_info_current_obj_adds_file():
    """When path has no location but current_obj does, its location is shown."""
    obj = _located("${var}", "main.yaml", 5, 10)
    result = format_path(["wifi", "ssid"], obj)
    assert result == "In: wifi->ssid in main.yaml 6:11"


def test_format_path_single_frame_no_include_boundary():
    """All located keys from the same document → single 'In:' line, no 'Included from'."""
    path = ["packages", _located("pkg1", "root.yaml", 5, 2)]
    result = format_path(path, None)
    assert result.startswith("In: packages->pkg1 in root.yaml 6:3")
    assert "Included from" not in result


def test_format_path_two_frames_shows_included_from():
    """Keys from two different documents produce 'In:' + one 'Included from' line."""
    path = [
        "packages",
        _located("device", "root.yaml", 10, 2),
        "packages",
        _located("inner", "hardware.yaml", 3, 2),
    ]
    result = format_path(path, None)
    assert "In: packages->inner in hardware.yaml 4:3" in result
    assert "Included from packages->device in root.yaml 11:3" in result


def test_format_path_three_frames_full_include_stack():
    """Three document levels produce two 'Included from' lines in correct order."""
    path = [
        "packages",
        _located("device", "root.yaml", 10, 2),
        "packages",
        _located("_wifi_", "hardware.yaml", 43, 2),
        "packages",
        _located("_roam_", "wifi.yaml", 25, 2),
    ]
    result = format_path(path, None)
    lines = result.splitlines()
    assert lines[0].startswith("In: packages->_roam_ in wifi.yaml")
    assert lines[1].startswith("  Included from packages->_wifi_ in hardware.yaml")
    assert lines[2].startswith("  Included from packages->device in root.yaml")


def test_format_path_current_obj_overrides_innermost_location():
    """current_obj's esp_range replaces the key's column for the 'In:' line."""
    path = ["packages", _located("pkg1", "root.yaml", 5, 2)]
    # Value (the expression) sits at column 10, not column 2 like the key
    value = _located("${undefined}", "root.yaml", 5, 10)
    result = format_path(path, value)
    assert "6:11" in result
    assert "6:3" not in result


def test_format_path_empty_path_with_no_location():
    """Empty path with no location info returns 'In: '."""
    result = format_path([], None)
    assert result == "In: "


def test_format_path_integer_path_items_formatted_as_subscript():
    """Integer indices are rendered as [n] subscripts in the flat fallback."""
    result = format_path(["packages", 0], None)
    assert result == "In: packages[0]"


def test_format_path_integer_list_index_attached_to_previous_frame():
    """A list index between two include boundaries attaches to the outer frame."""
    path = [
        "packages",
        _located("packages", "main.yaml", 5, 0),
        0,
        _located("packages", "level1.yaml", 2, 0),
        0,
        _located("esphome", "level2.yaml", 0, 0),
        _located("name", "level2.yaml", 1, 8),
    ]
    result = format_path(path, None)
    lines = result.splitlines()
    assert lines[0].startswith("In: esphome->name in level2.yaml")
    assert "packages[0]" in lines[1] and "level1.yaml" in lines[1]
    assert "packages[0]" in lines[2] and "main.yaml" in lines[2]


def test_format_path_trailing_unlocated_string_after_located_key():
    """Plain string keys after the last located key must still appear in output."""
    path = [_located("packages", "main.yaml", 5, 0), "sub", "key"]
    result = format_path(path, None)
    assert result == "In: packages->sub->key in main.yaml 6:1"


def test_format_path_trailing_unlocated_int_attaches_to_current_frame():
    """Trailing ints attach to the open frame's last key (subscript), strings
    buffer until end-of-path and then flush behind."""
    path = [_located("packages", "main.yaml", 5, 0), 0, "sub"]
    result = format_path(path, None)
    # Int attaches to 'packages' as [0] subscript; trailing 'sub' is flushed
    # at end and appears after.
    assert result == "In: packages[0]->sub in main.yaml 6:1"


def test_format_path_only_trailing_unlocated_strings_are_preserved():
    """Trailing pending items must not be silently dropped after the last frame."""
    path = [
        _located("packages", "main.yaml", 5, 0),
        _located("inner", "hardware.yaml", 3, 0),
        "tail1",
        "tail2",
    ]
    result = format_path(path, None)
    lines = result.splitlines()
    assert lines[0] == "In: inner->tail1->tail2 in hardware.yaml 4:1"
    assert lines[1] == "  Included from packages in main.yaml 6:1"


def test_format_path_leading_int_with_no_current_doc_goes_to_pending():
    """An int before any located key is buffered and shown in the first frame."""
    path = [0, _located("name", "main.yaml", 1, 0)]
    result = format_path(path, None)
    # Leading ints have no preceding name to subscript onto, so they render
    # as bare [n] in the formatted segment.
    assert result == "In: [0]->name in main.yaml 2:1"


def test_format_path_only_unlocated_int_returns_flat_fallback():
    """Path with only an int and no location info renders via the flat fallback."""
    result = format_path([0], None)
    assert result == "In: [0]"


def test_format_path_current_obj_in_different_doc_than_innermost_frame():
    """current_obj's location is preferred even when its document differs from the frame's."""
    path = [_located("packages", "root.yaml", 1, 0)]
    value = _located("${var}", "other.yaml", 9, 4)
    result = format_path(path, value)
    # Innermost line uses current_obj's mark (other.yaml 10:5), not the key's.
    assert result == "In: packages in other.yaml 10:5"


def test_format_path_current_obj_without_location_falls_back_to_key():
    """An ESPHomeDataBase current_obj with no esp_range falls back to the key's location."""

    class _NoRange(ESPHomeDataBase, str):
        __slots__ = ()

    obj = _NoRange.__new__(_NoRange, "value")
    str.__init__(obj)
    # No _esp_range set on this instance.
    assert obj.esp_range is None

    path = [_located("packages", "main.yaml", 5, 2)]
    result = format_path(path, obj)
    assert result == "In: packages in main.yaml 6:3"


def test_format_path_empty_path_with_located_current_obj():
    """An empty path with a located current_obj still surfaces the location."""
    obj = _located("${var}", "main.yaml", 0, 0)
    result = format_path([], obj)
    assert result == "In:  in main.yaml 1:1"


def test_make_literal_wraps_dict() -> None:
    """A dict is wrapped so it becomes an ESPLiteralValue instance."""
    value = {"key": "${var}"}
    result = make_literal(value)
    assert isinstance(result, ESPLiteralValue)
    assert isinstance(result, dict)
    assert result == {"key": "${var}"}


def test_make_literal_wraps_list() -> None:
    """A list is wrapped so it becomes an ESPLiteralValue instance."""
    value = ["${var}", "plain"]
    result = make_literal(value)
    assert isinstance(result, ESPLiteralValue)
    assert isinstance(result, list)
    assert result == ["${var}", "plain"]


def test_make_literal_wraps_string() -> None:
    """A string is wrapped so it becomes an ESPLiteralValue instance."""
    result = make_literal("${var}")
    assert isinstance(result, ESPLiteralValue)
    assert result == "${var}"


def test_make_literal_returns_already_wrapped_value_unchanged() -> None:
    """Wrapping a value that is already an ESPLiteralValue returns it as-is."""
    value = make_literal({"key": "value"})
    assert isinstance(value, ESPLiteralValue)
    result = make_literal(value)
    assert result is value


def test_make_literal_returns_none_unchanged() -> None:
    """Values whose class cannot be augmented (e.g. ``None``) are returned as-is."""
    result = make_literal(None)
    assert result is None


def test_make_literal_blocks_substitution() -> None:
    """A value wrapped with make_literal is skipped by the substitution pass."""
    value = make_literal({"pin": "${PIN}"})
    result = substitutions.substitute(
        value,
        path=[],
        parent_context=substitutions.ContextVars(),
        strict_undefined=False,
    )
    # The literal block must remain untouched, even though the variable is
    # undefined in the context.
    assert result == {"pin": "${PIN}"}
    assert isinstance(result, ESPLiteralValue)


# ---------------------------------------------------------------------------
# force_load_include_files / discover_user_yaml_files
# ---------------------------------------------------------------------------


class _StubInclude:
    """Stand-in for `IncludeFile` that records how `load()` was called.

    Patched in via `esphome.yaml_util.IncludeFile` so the recursion in
    `force_load_include_files` treats instances as deferred includes without
    needing an actual on-disk file.
    """

    def __init__(
        self,
        file: str = "stub.yaml",
        parent_file: Path | None = None,
        *,
        unresolved: bool = False,
        load_result: object = None,
        raise_on_load: EsphomeError | None = None,
    ) -> None:
        # Default parent lives in a nonexistent directory so unresolved
        # stubs never glob real files during candidate expansion.
        self.file = file
        self.parent_file = parent_file or Path("/nonexistent/parent.yaml")
        self.should_load = lambda: True
        self._unresolved = unresolved
        self._load_result = load_result if load_result is not None else {}
        self._raise = raise_on_load
        self.load_calls = 0

    def has_unresolved_file(self) -> bool:
        return self._unresolved

    def load(self) -> object:
        self.load_calls += 1
        if self._raise is not None:
            raise self._raise
        return self._load_result


@pytest.fixture
def patch_include_file():
    """Replace `IncludeFile` with `_StubInclude` so isinstance checks in
    `force_load_include_files` match the stubs constructed by tests."""
    with patch("esphome.yaml_util.IncludeFile", _StubInclude):
        yield


def test_force_load_include_files_resolves_nested_includes(
    patch_include_file: None,
) -> None:
    """A tree of dict/list/IncludeFile is walked and every IncludeFile is loaded."""
    inner = _StubInclude("inner.yaml")
    outer = _StubInclude("outer.yaml", load_result={"nested": inner})
    force_load_include_files([{"a": outer}, "scalar"])
    assert outer.load_calls == 1
    assert inner.load_calls == 1


def test_force_load_include_files_seen_guard_prevents_double_load(
    patch_include_file: None,
) -> None:
    """The same IncludeFile referenced from two branches loads once."""
    stub = _StubInclude("once.yaml")
    force_load_include_files({"a": stub, "b": [stub]})
    assert stub.load_calls == 1


def test_force_load_include_files_handles_cyclic_containers() -> None:
    """Cyclic dict/list references don't trigger infinite recursion."""
    cyclic_dict: dict[str, object] = {}
    cyclic_dict["self"] = cyclic_dict
    cyclic_list: list[object] = []
    cyclic_list.append(cyclic_list)
    # Both calls must return without recursing forever.
    force_load_include_files(cyclic_dict)
    force_load_include_files(cyclic_list)


@pytest.mark.parametrize(
    ("warn_on_unresolved", "expect_level"),
    [
        pytest.param(True, "WARNING", id="default-warns"),
        pytest.param(False, "DEBUG", id="opt-in-demotes"),
    ],
)
def test_force_load_include_files_unresolved_log_level(
    patch_include_file: None,
    caplog: pytest.LogCaptureFixture,
    warn_on_unresolved: bool,
    expect_level: str,
) -> None:
    """Substitution-templated include paths skip the load and log at the
    level chosen by `warn_on_unresolved`."""
    stub = _StubInclude("${var}.yaml", unresolved=True)
    with caplog.at_level("DEBUG", logger="esphome.yaml_util"):
        force_load_include_files({"k": stub}, warn_on_unresolved=warn_on_unresolved)
    assert stub.load_calls == 0
    matching = [
        r.levelname for r in caplog.records if "Cannot resolve !include" in r.message
    ]
    assert matching == [expect_level]


def test_force_load_include_files_returns_unresolved_paths(
    patch_include_file: None,
) -> None:
    """Includes with substitution-templated paths are reported back to the
    caller; resolvable ones are not."""
    templated = _StubInclude("${var}.yaml", unresolved=True)
    plain = _StubInclude("ok.yaml")
    result = force_load_include_files({"a": templated, "b": plain})
    assert result.unresolved == [str(templated.file)]
    assert result.errors == []
    assert plain.load_calls == 1


def test_force_load_include_files_warns_on_load_failure(
    patch_include_file: None,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """An `EsphomeError` raised by `load()` is caught, logged, and reported to
    the caller — not propagated."""
    stub = _StubInclude("missing.yaml", raise_on_load=EsphomeError("boom"))
    with caplog.at_level("WARNING", logger="esphome.yaml_util"):
        result = force_load_include_files({"k": stub})
    assert any(
        "Failed to load !include" in r.message and "missing.yaml" in r.message
        for r in caplog.records
    )
    assert result.errors == [f"{stub.file}: boom"]
    assert result.unresolved == []


def test_force_load_include_files_load_failure_quiet_when_caller_reports(
    patch_include_file: None,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """With warn_on_load_error=False the failure is still returned but only
    logged at debug, so a caller that reports it does not duplicate it."""
    stub = _StubInclude("missing.yaml", raise_on_load=EsphomeError("boom"))
    with caplog.at_level("DEBUG", logger="esphome.yaml_util"):
        result = force_load_include_files({"k": stub}, warn_on_load_error=False)
    assert result.errors == [f"{stub.file}: boom"]
    failures = [r for r in caplog.records if "Failed to load !include" in r.message]
    assert [r.levelname for r in failures] == ["DEBUG"]


def test_discovered_yaml_files_holds_files_and_secrets() -> None:
    """`DiscoveredYamlFiles` is a small data carrier."""
    files = [Path("/tmp/a.yaml")]
    secrets = {Path("/tmp/a.yaml")}
    discovered = DiscoveredYamlFiles(files, secrets)
    assert discovered.files is files
    assert discovered.secrets is secrets


def _write(tmp_path: Path, name: str, content: str) -> Path:
    """Write `content` to `tmp_path/name`, creating parent dirs as needed."""
    path = tmp_path / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content)
    return path


def _write_entry_including(tmp_path: Path, included_name: str) -> Path:
    """Write a minimal entry yaml that `!include`s `included_name`."""
    return _write(
        tmp_path,
        "entry.yaml",
        f"esphome:\n  name: test\nwifi: !include {included_name}\n",
    )


def test_discover_user_yaml_files_captures_includes(tmp_path: Path) -> None:
    """A `!include` in the entry yaml is force-loaded so the listener fires."""
    _write(tmp_path, "wifi.yaml", "ssid: my_ssid\npassword: my_pw\n")
    discovered = discover_user_yaml_files(_write_entry_including(tmp_path, "wifi.yaml"))
    names = {p.name for p in discovered.files}
    assert names == {"entry.yaml", "wifi.yaml"}
    assert discovered.secrets == set()


@pytest.mark.parametrize(
    "secret_name",
    [
        pytest.param("secrets.yaml", id="yaml"),
        pytest.param("secrets.yml", id="yml"),
    ],
)
def test_discover_user_yaml_files_flags_secrets_filename(
    tmp_path: Path, secret_name: str
) -> None:
    """Both `secrets.yaml` and `secrets.yml` get flagged in `.secrets`."""
    _write(tmp_path, secret_name, "key: value\n")
    discovered = discover_user_yaml_files(_write_entry_including(tmp_path, secret_name))
    assert (tmp_path / secret_name).resolve() in discovered.secrets


def test_discover_user_yaml_files_flags_secrets_file_env(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The $ESPHOME_SECRETS_FILE file is flagged whatever its name."""
    override = _write(tmp_path, "private/esphome.yaml", "ssid: my_ssid\n")
    monkeypatch.setenv("ESPHOME_SECRETS_FILE", str(override))
    entry = _write(
        tmp_path / "config",
        "entry.yaml",
        "esphome:\n  name: test\nwifi:\n  ssid: !secret ssid\n",
    )
    with patch.object(core.CORE, "config_path", entry):
        discovered = discover_user_yaml_files(entry)
    assert discovered.secrets == {override.resolve()}


def test_discover_user_yaml_files_flags_secrets_symlink(tmp_path: Path) -> None:
    """`secrets.yaml` symlinked to a non-secrets-named target is still flagged
    because the un-resolved basename is what gets recorded."""
    target = _write(tmp_path, "real_creds.yaml", "key: value\n")
    (tmp_path / "secrets.yaml").symlink_to(target)
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "secrets.yaml")
    )
    # The recorded "secret path" is the resolved target — even though its
    # basename is `real_creds.yaml`, it's still in `.secrets`.
    assert target.resolve() in discovered.secrets


def test_discover_user_yaml_files_reports_parse_errors(tmp_path: Path) -> None:
    """A YAML parse failure is surfaced in `.load_errors` (not raised), so
    consumers can tell the file set is incomplete."""
    entry = _write(tmp_path, "entry.yaml", "esphome: [unterminated\n")
    discovered = discover_user_yaml_files(entry)
    assert isinstance(discovered, DiscoveredYamlFiles)
    assert len(discovered.load_errors) == 1
    assert "entry.yaml" in discovered.load_errors[0]


def test_discover_user_yaml_files_reports_unresolved_includes(
    tmp_path: Path,
) -> None:
    """A substitution-templated `!include` path is surfaced in `.unresolved`."""
    entry = _write_entry_including(tmp_path, "${board}.yaml")
    discovered = discover_user_yaml_files(entry)
    assert len(discovered.unresolved) == 1
    assert "${board}.yaml" in discovered.unresolved[0]


def test_discover_user_yaml_files_deduplicates(tmp_path: Path) -> None:
    """The same file referenced twice appears once in `.files`."""
    _write(tmp_path, "wifi.yaml", "ssid: a\n")
    entry = _write(
        tmp_path,
        "entry.yaml",
        "esphome:\n  name: test\nwifi: !include wifi.yaml\nfoo: !include wifi.yaml\n",
    )
    discovered = discover_user_yaml_files(entry)
    wifi_resolved = (tmp_path / "wifi.yaml").resolve()
    assert discovered.files.count(wifi_resolved) == 1


def test_discover_user_yaml_files_expands_directory_substitution(
    tmp_path: Path,
) -> None:
    """A substitution spanning a directory segment globs across directories."""
    _write(tmp_path, "network/eth01/config.yaml", "ethernet:\n")
    _write(tmp_path, "network/eth02/config.yaml", "ethernet:\n")
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "network/${eth_model}/config.yaml")
    )
    resolved = set(discovered.files)
    assert (tmp_path / "network/eth01/config.yaml").resolve() in resolved
    assert (tmp_path / "network/eth02/config.yaml").resolve() in resolved


def test_discover_user_yaml_files_loads_both_branches_of_issue_conditional(
    tmp_path: Path,
) -> None:
    """Both branch files of the issue-17650 conditional load when present,
    including the filename with spaces."""
    _write(tmp_path, "empty.yaml", "{}\n")
    _write(tmp_path, "boards/NO BLUETOOTH SUPPORT ON ESP8266.yaml", "api:\n")
    _write(
        tmp_path,
        "boards/esp8266.yaml",
        "packages:\n"
        '  - !include ${ "NO BLUETOOTH SUPPORT ON ESP8266.yaml"'
        ' if enable_bluetooth_proxy else "../empty.yaml" }\n',
    )
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "boards/esp8266.yaml")
    )
    resolved = set(discovered.files)
    assert (tmp_path / "boards/NO BLUETOOTH SUPPORT ON ESP8266.yaml").resolve() in (
        resolved
    )
    assert (tmp_path / "empty.yaml").resolve() in resolved


def test_discover_user_yaml_files_glob_matches_bracket_filenames(
    tmp_path: Path,
) -> None:
    """Glob metacharacters in the literal filename text stay literal."""
    _write(tmp_path, "sensor [a].yaml", "api:\n")
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "sensor [${x}].yaml")
    )
    assert "sensor [a].yaml" in {p.name for p in discovered.files}


def test_discover_user_yaml_files_ascending_glob(tmp_path: Path) -> None:
    """A templated include reaching into a sibling directory via ``..`` globs."""
    _write(tmp_path, "shared/common.yaml", "api:\n")
    _write(tmp_path, "nodes/dev.yaml", "p: !include ../shared/${x}.yaml\n")
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "nodes/dev.yaml")
    )
    assert (tmp_path / "shared/common.yaml").resolve() in discovered.files


def test_discover_user_yaml_files_mapping_include_with_vars(tmp_path: Path) -> None:
    """The mapping !include form (file + vars) expands a templated filename."""
    _write(tmp_path, "keys/a.yaml", "pin: ${num}\n")
    entry = _write(
        tmp_path,
        "entry.yaml",
        "wifi: !include\n  file: keys/${n}.yaml\n  vars:\n    num: 4\n",
    )
    discovered = discover_user_yaml_files(entry)
    assert (tmp_path / "keys/a.yaml").resolve() in discovered.files


def test_discover_user_yaml_files_absolute_templated_include_skipped(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """An absolute templated include is skipped gracefully instead of crashing."""
    shared = tmp_path / "shared"
    _write(tmp_path, "shared/common.yaml", "api:\n")
    with caplog.at_level("DEBUG", logger="esphome.yaml_util"):
        discovered = discover_user_yaml_files(
            _write_entry_including(tmp_path, f"{shared}/${{x}}.yaml")
        )
    assert (shared / "common.yaml").resolve() not in discovered.files
    assert any("Cannot glob include pattern" in r.message for r in caplog.records)


def test_discover_user_yaml_files_glob_skips_dollar_named_files(
    tmp_path: Path,
) -> None:
    """An on-disk filename containing ``$`` can't load; the glob skips it."""
    _write(tmp_path, "keys/a.yaml", "api:\n")
    _write(tmp_path, "keys/b$roken.yaml", "api:\n")
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "keys/${n}.yaml")
    )
    names = {p.name for p in discovered.files}
    assert "a.yaml" in names
    assert "b$roken.yaml" not in names


def test_discover_user_yaml_files_glob_error_skips_include(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A filesystem error during candidate globbing warns and skips the include."""
    entry = _write_entry_including(tmp_path, "keys/${n}.yaml")
    with (
        patch.object(Path, "glob", side_effect=OSError("boom")),
        caplog.at_level("DEBUG", logger="esphome.yaml_util"),
    ):
        discovered = discover_user_yaml_files(entry)
    assert [p.name for p in discovered.files] == ["entry.yaml"]
    matching = [
        r.levelname
        for r in caplog.records
        if "I/O error globbing include pattern" in r.message
    ]
    assert matching == ["WARNING"]


def test_force_load_candidate_failure_warns_by_default(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A broken candidate logs at WARNING outside the discovery re-parse."""
    _write(tmp_path, "keys/bad.yaml", "esphome: [unterminated\n")
    entry = _write_entry_including(tmp_path, "keys/${n}.yaml")
    with caplog.at_level("DEBUG", logger="esphome.yaml_util"):
        force_load_include_files(yaml_util.load_yaml(entry))
    matching = [
        r.levelname for r in caplog.records if "Failed to load candidate" in r.message
    ]
    assert matching == ["WARNING"]


def test_discover_user_yaml_files_glob_skips_hidden_files(tmp_path: Path) -> None:
    """Candidate globs exclude hidden files, matching ``!include_dir_*``."""
    _write(tmp_path, "keys/device-a.yaml", "api:\n")
    _write(tmp_path, "keys/.hidden.yaml", "api:\n")
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "keys/${name}.yaml")
    )
    names = {p.name for p in discovered.files}
    assert "device-a.yaml" in names
    assert ".hidden.yaml" not in names


def test_discover_user_yaml_files_bare_expression_not_expanded(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A fully dynamic filename never globs the whole directory."""
    _write(tmp_path, "sibling.yaml", "api:\n")
    with caplog.at_level("DEBUG", logger="esphome.yaml_util"):
        discovered = discover_user_yaml_files(
            _write_entry_including(tmp_path, "${file}")
        )
    assert (tmp_path / "sibling.yaml").resolve() not in discovered.files
    assert any(
        "Cannot resolve !include" in r.message and r.levelname == "DEBUG"
        for r in caplog.records
    )


def test_discover_user_yaml_files_self_glob_match_skipped(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A glob whose only match is the including file itself claims nothing."""
    entry = _write_entry_including(tmp_path, "${platform}.yaml")
    with caplog.at_level("DEBUG", logger="esphome.yaml_util"):
        discovered = discover_user_yaml_files(entry)
    assert [p.name for p in discovered.files] == ["entry.yaml"]
    assert any("Cannot resolve !include" in r.message for r in caplog.records)


def test_discover_user_yaml_files_candidate_cycle_terminates(tmp_path: Path) -> None:
    """Mutually glob-matching includes expand finitely and capture both files."""
    _write(tmp_path, "sub/a.yaml", "p: !include ${x}.yaml\n")
    _write(tmp_path, "sub/b.yaml", "p: !include ${y}.yaml\n")
    entry = _write(tmp_path, "entry.yaml", "wifi: !include sub/a.yaml\n")
    discovered = discover_user_yaml_files(entry)
    names = {p.name for p in discovered.files}
    assert names == {"entry.yaml", "a.yaml", "b.yaml"}


def test_discover_user_yaml_files_many_candidates_keep_nested_includes(
    tmp_path: Path,
) -> None:
    """Every candidate's nested includes are discovered.

    Regression test: the id()-based cycle guard is only safe while every
    traversed tree stays alive. Candidate trees used to be freed between
    loop iterations, so CPython recycled their addresses and later
    candidates' fresh trees were skipped as already seen, silently dropping
    their nested includes. Needs several candidates to manifest; two were
    not enough to trigger the reuse."""
    count = 12
    for i in range(count):
        _write(
            tmp_path, f"keys/k{i}.yaml", f"sensor{i}: !include ../nested/n{i}.yaml\n"
        )
        _write(tmp_path, f"nested/n{i}.yaml", f"api{i}: true\n")
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "keys/${x}.yaml")
    )
    names = {p.name for p in discovered.files}
    expected = {f"n{i}.yaml" for i in range(count)}
    expected |= {f"k{i}.yaml" for i in range(count)}
    expected.add("entry.yaml")
    assert names == expected


def test_discover_user_yaml_files_bad_candidate_still_tracked(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A matched candidate that fails to parse is reported in ``load_errors``
    (logged only at debug, the caller reports it), stays tracked (the load
    listener fires before parsing), and doesn't block other candidates."""
    _write(tmp_path, "keys/good.yaml", "api:\n")
    _write(tmp_path, "keys/bad.yaml", "esphome: [unterminated\n")
    with caplog.at_level("DEBUG", logger="esphome.yaml_util"):
        discovered = discover_user_yaml_files(
            _write_entry_including(tmp_path, "keys/${name}.yaml")
        )
    resolved = set(discovered.files)
    assert (tmp_path / "keys/good.yaml").resolve() in resolved
    assert (tmp_path / "keys/bad.yaml").resolve() in resolved
    matching = [
        r.levelname for r in caplog.records if "Failed to load candidate" in r.message
    ]
    assert matching == ["DEBUG"]
    assert any("bad.yaml" in e for e in discovered.load_errors)


def test_discover_user_yaml_files_tolerates_templated_top_level_include(
    tmp_path: Path,
) -> None:
    """A literal include whose entire content is a templated ``!include`` is
    tracked and skipped instead of aborting discovery."""
    _write(tmp_path, "wrapper.yaml", "!include ${x}_settings.yaml\n")
    discovered = discover_user_yaml_files(
        _write_entry_including(tmp_path, "wrapper.yaml")
    )
    assert (tmp_path / "wrapper.yaml").resolve() in discovered.files


def test_discover_user_yaml_files_records_symlink_alias(tmp_path: Path) -> None:
    """A file reached through a symlink is listed by its target and aliased to the link."""
    target = _write(tmp_path, "shared/network.yaml", "ssid: x\n")
    link = tmp_path / "wifi.yaml"
    link.symlink_to(target)
    discovered = discover_user_yaml_files(_write_entry_including(tmp_path, "wifi.yaml"))
    assert target.resolve() in discovered.files
    assert discovered.aliases[target.resolve()] == [yaml_util.named_path(link)]


def test_parse_yaml_can_keep_a_document_include(tmp_path: Path) -> None:
    """resolve_document_include=False returns the deferred include with its vars."""
    _write(tmp_path, "base.yaml", "esphome:\n  name: ${name}\n")
    entry = _write(
        tmp_path, "entry.yaml", "!include\n  file: base.yaml\n  vars:\n    name: k\n"
    )
    with entry.open(encoding="utf-8") as handle:
        loaded = yaml_util.parse_yaml(entry, handle, resolve_document_include=False)
    assert isinstance(loaded, yaml_util.IncludeFile)
    assert loaded.file == "base.yaml"
    assert loaded.vars == {"name": "k"}
    assert yaml_util.load_yaml(entry) == {"esphome": {"name": "${name}"}}


@pytest.mark.parametrize("condition", ["false", "true"])
def test_discover_user_yaml_files_static_include_condition(
    tmp_path: Path, condition: str
) -> None:
    """A missing file behind `condition: false` is not an error; behind `true` it is."""
    entry = _write(
        tmp_path,
        "entry.yaml",
        f"packages:\n  opt: !include {{file: missing.yaml, condition: {condition}}}\n",
    )
    discovered = discover_user_yaml_files(entry)
    assert bool(discovered.load_errors) == (condition == "true")


def test_discover_user_yaml_files_skips_a_disabled_templated_include(
    tmp_path: Path,
) -> None:
    """A statically disabled include is skipped before its templated name is expanded."""
    _write(tmp_path, "optional-x.yaml", "broken: [\n")
    entry = _write(
        tmp_path,
        "entry.yaml",
        "packages:\n"
        '  opt: !include {file: "optional-${board}.yaml", condition: false}\n',
    )
    discovered = discover_user_yaml_files(entry)
    assert not discovered.load_errors
    assert all(p.name != "optional-x.yaml" for p in discovered.files)


def test_discover_user_yaml_files_skips_missing_secrets_probe(
    tmp_path: Path,
) -> None:
    """A `!secret` in a package first probes a secrets.yaml next to that file;
    when only the entry directory has one, the missing probe is not reported."""
    _write(tmp_path, "pkg/common.yaml", "wifi:\n  password: !secret pw\n")
    secrets = _write(tmp_path, "cfg/secrets.yaml", "pw: value\n")
    entry = _write(
        tmp_path,
        "cfg/entry.yaml",
        "esphome:\n  name: test\npackages:\n  common: !include ../pkg/common.yaml\n",
    )
    with patch.object(core.CORE, "config_path", entry):
        discovered = discover_user_yaml_files(entry)
    assert discovered.load_errors == []
    assert discovered.secrets == {secrets.resolve()}
    assert all(p.is_file() for p in discovered.files)


# ---------------------------------------------------------------------------
# YAML frontmatter
# ---------------------------------------------------------------------------


def test_frontmatter_parsed_and_stored_on_core(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A leading `---`-separated YAML document is stored as frontmatter and
    stripped from the returned config."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text(
        "author: Jesse\nlabels: [office, climate]\n---\nesphome:\n  name: my_node\n"
    )

    config = yaml_util_module.load_yaml(yaml_file)

    # Config does not contain frontmatter keys
    assert "author" not in config
    assert "labels" not in config
    assert config["esphome"]["name"] == "my_node"

    # Frontmatter is stored on CORE keyed by resolved path
    frontmatter = core.CORE.frontmatter[yaml_file.resolve()]
    assert frontmatter["author"] == "Jesse"
    assert frontmatter["labels"] == ["office", "climate"]


def test_frontmatter_absent_when_single_document(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A YAML file with a single document does not populate CORE.frontmatter."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("esphome:\n  name: my_node\n")

    yaml_util_module.load_yaml(yaml_file)
    assert yaml_file.resolve() not in core.CORE.frontmatter


def test_frontmatter_absent_when_leading_doc_separator(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A leading `---` with no content above it is just a document start marker,
    not frontmatter, and must not populate CORE.frontmatter."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("---\nesphome:\n  name: my_node\n")

    config = yaml_util_module.load_yaml(yaml_file)
    assert config["esphome"]["name"] == "my_node"
    assert yaml_file.resolve() not in core.CORE.frontmatter


def test_frontmatter_supports_arbitrary_keys(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Frontmatter keys are not validated — any structure is accepted."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text(
        "any_key: any_value\n"
        "nested:\n"
        "  count: 42\n"
        "  items:\n"
        "    - a\n"
        "    - b\n"
        "---\n"
        "esphome:\n"
        "  name: t\n"
    )

    yaml_util_module.load_yaml(yaml_file)
    frontmatter = core.CORE.frontmatter[yaml_file.resolve()]
    assert frontmatter["any_key"] == "any_value"
    assert frontmatter["nested"]["count"] == 42
    assert frontmatter["nested"]["items"] == ["a", "b"]


def test_frontmatter_supports_deeply_nested_paths(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Frontmatter preserves deeply nested dict/list structures intact."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text(
        "device:\n"
        "  metadata:\n"
        "    location:\n"
        "      building: HQ\n"
        "      floor: 3\n"
        "      room:\n"
        "        number: 302\n"
        "        occupants:\n"
        "          - name: Jesse\n"
        "            role:\n"
        "              title: maintainer\n"
        "              since: 2021\n"
        "          - name: Alice\n"
        "            role:\n"
        "              title: contributor\n"
        "              since: 2024\n"
        "---\n"
        "esphome:\n"
        "  name: t\n"
    )

    yaml_util_module.load_yaml(yaml_file)
    fm = core.CORE.frontmatter[yaml_file.resolve()]
    room = fm["device"]["metadata"]["location"]["room"]
    assert room["number"] == 302
    assert room["occupants"][0]["name"] == "Jesse"
    assert room["occupants"][0]["role"]["title"] == "maintainer"
    assert room["occupants"][0]["role"]["since"] == 2021
    assert room["occupants"][1]["role"]["title"] == "contributor"


def test_frontmatter_more_than_two_documents_raises(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Three or more YAML documents is unsupported and must raise."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("a: 1\n---\nb: 2\n---\nc: 3\n")

    with pytest.raises(EsphomeError, match="at most two are supported"):
        yaml_util_module.load_yaml(yaml_file)


def test_frontmatter_empty_frontmatter_doc_not_stored(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """An empty (null) frontmatter document is treated as no frontmatter."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("---\n---\nesphome:\n  name: t\n")

    config = yaml_util_module.load_yaml(yaml_file)
    assert config["esphome"]["name"] == "t"
    assert yaml_file.resolve() not in core.CORE.frontmatter


def test_frontmatter_empty_config_doc(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """An empty config document after a frontmatter document yields an empty config."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("only: frontmatter\n---\n")

    config = yaml_util_module.load_yaml(yaml_file)
    assert config == {}
    assert core.CORE.frontmatter[yaml_file.resolve()]["only"] == "frontmatter"


def test_frontmatter_included_file_stored(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Frontmatter on an !include'd file is also captured on CORE, keyed by
    that file's resolved path."""
    inc = tmp_path / "child.yaml"
    inc.write_text("child_meta: hello\n---\nchild_key: value\n")
    main = tmp_path / "main.yaml"
    main.write_text("esphome:\n  name: t\nchild: !include child.yaml\n")

    config = yaml_util_module.load_yaml(main)
    # !include is deferred; force resolution so the child file actually loads
    force_load_include_files(config)
    assert config["child"].load()["child_key"] == "value"
    # Main file has no frontmatter
    assert main.resolve() not in core.CORE.frontmatter
    # Included file's frontmatter is captured
    assert core.CORE.frontmatter[inc.resolve()]["child_meta"] == "hello"


def test_sensitive_str__is_a_str_subclass() -> None:
    value = SensitiveStr("hunter2")
    assert isinstance(value, str)
    assert value == "hunter2"


def test_dump_path_without_relative_to_is_unchanged() -> None:
    """Test that Path values dump as str(path) when relative_to is not given."""
    path = Path("some") / "dir" / "file.ttf"
    output = yaml_util.dump({"file": path})
    assert output.strip() == f"file: {path}"


def test_dump_path_relative_to_anchor_dir() -> None:
    """Test that Path values under relative_to dump as relative POSIX paths."""
    anchor = Path("/config/esphome").absolute()
    data = {"file": anchor / "fonts" / "arial.ttf"}
    output = yaml_util.dump(data, relative_to=anchor)
    assert output.strip() == "file: fonts/arial.ttf"


def test_dump_path_outside_anchor_dir_walks_up() -> None:
    """Test that Path values outside relative_to walk up with ".." segments."""
    anchor = Path("/config/esphome").absolute()
    outside = Path("/config/fonts/file.ttf").absolute()
    output = yaml_util.dump({"file": outside}, relative_to=anchor)
    assert output.strip() == "file: ../fonts/file.ttf"


def test_dump_path_with_dotdot_segments_is_normalized() -> None:
    """Test that ".." segments do not defeat relativization.

    A path like /config/other/../esphome/fonts/x.ttf is under the anchor
    once normalized, so it must dump as a plain relative path.
    """
    anchor = Path("/config/esphome").absolute()
    path = Path("/config/other/../esphome/fonts/x.ttf").absolute()
    output = yaml_util.dump({"file": path}, relative_to=anchor)
    assert output.strip() == "file: fonts/x.ttf"


def test_dump_path_dotdot_reference_outside_anchor() -> None:
    """Test the relative_config_path("../...") shape stays relative."""
    anchor = Path("/config/esphome").absolute()
    path = anchor / ".." / "shared" / "font.ttf"
    output = yaml_util.dump({"file": path}, relative_to=anchor)
    assert output.strip() == "file: ../shared/font.ttf"


@pytest.mark.parametrize(
    "data_dir",
    [
        pytest.param(Path("/config/.esphome"), id="cli"),
        pytest.param(Path("/data"), id="addon"),
    ],
)
def test_dump_path_under_data_dir_uses_default_location(data_dir: Path) -> None:
    """Test that Path values under data_dir dump as .esphome/<rest> for any layout."""
    anchor = Path("/config").absolute()
    path = data_dir.absolute() / "image" / "c44630d6"
    output = yaml_util.dump(
        {"file": path}, relative_to=anchor, data_dir=data_dir.absolute()
    )
    assert output.strip() == "file: .esphome/image/c44630d6"


def test_dump_path_equal_to_data_dir() -> None:
    """Test that the data dir itself dumps as .esphome, matching the default layout."""
    anchor = Path("/config").absolute()
    data_dir = Path("/data").absolute()
    output = yaml_util.dump({"dir": data_dir}, relative_to=anchor, data_dir=data_dir)
    assert output.strip() == "dir: .esphome"
    default = yaml_util.dump(
        {"dir": anchor / ".esphome"}, relative_to=anchor, data_dir=anchor / ".esphome"
    )
    assert default == output


def test_dump_path_outside_data_dir_still_relative_to_anchor() -> None:
    """Test that data_dir does not affect paths that are not under it."""
    anchor = Path("/config").absolute()
    path = anchor / "fonts" / "arial.ttf"
    output = yaml_util.dump(
        {"file": path}, relative_to=anchor, data_dir=Path("/data").absolute()
    )
    assert output.strip() == "file: fonts/arial.ttf"


def test_dump_path_data_dir_without_relative_to_is_unchanged() -> None:
    """Test that data_dir alone does not change the output."""
    data_dir = Path("/data").absolute()
    path = data_dir / "image" / "c44630d6"
    output = yaml_util.dump({"file": path}, data_dir=data_dir)
    assert output.strip() == f"file: {path}"


def test_dump_relative_to_does_not_leak_between_calls() -> None:
    """Test that the relative_to flag is scoped to a single dump call."""
    anchor = Path("/config/esphome").absolute()
    path = anchor / "fonts" / "arial.ttf"
    assert "fonts/arial.ttf" in yaml_util.dump({"file": path}, relative_to=anchor)
    assert yaml_util.dump({"file": path}).strip() == f"file: {path}"


def test_dump__redacts_sensitive_str_by_default() -> None:
    out = yaml_util.dump({"password": SensitiveStr("hunter2")})
    assert "\\033[8mhunter2\\033[28m" in out
    assert "hunter2" not in out.replace(
        "\\033[8mhunter2\\033[28m", ""
    )  # the raw value is only present inside the wrap


@pytest.mark.parametrize(
    ("validator", "value", "rendered"),
    [
        (cv.uint32_t, 305419896, "305419896"),
        (
            cv.hex_int,
            0x00112233445566778899AABBCCDDEEFF,
            "0x112233445566778899AABBCCDDEEFF",
        ),
        (cv.int_, -42, "-42"),
    ],
)
def test_dump__redacts_sensitive_integer(
    validator: Callable[[int], int], value: int, rendered: str
) -> None:
    """Mask integer credentials without changing their numeric value or format."""
    sensitive = cv.sensitive(validator)(value)
    assert sensitive == value
    assert str(sensitive) == rendered
    out = yaml_util.dump({"credential": sensitive})
    assert f"\\033[8m{rendered}\\033[28m" in out


def test_dump__redacts_sensitive_float() -> None:
    """Mask a float credential and keep it a float."""
    out = yaml_util.dump({"password": SensitiveFloat(1234.5)})
    assert "\\033[8m1234.5\\033[28m" in out


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        (SensitiveStr("hunter2"), "password: hunter2"),
        (cv.sensitive(cv.hex_int)(0x12345678), "password: 0x12345678"),
        (SensitiveFloat(1234.5), "password: 1234.5"),
    ],
)
def test_dump__show_secrets_emits_sensitive_raw(value: object, expected: str) -> None:
    out = yaml_util.dump({"password": value}, show_secrets=True)
    assert out.strip() == expected
    assert "\\033[8m" not in out
    assert "\\033[28m" not in out


def test_dump__plain_str_is_not_redacted() -> None:
    out = yaml_util.dump({"hostname": "myserver"})
    assert "myserver" in out
    assert "\\033[8m" not in out


@pytest.mark.parametrize(
    "value",
    [
        SensitiveStr("hunter2"),
        cv.sensitive(cv.uint32_t)(305419896),
        SensitiveFloat(1234.5),
    ],
)
def test_dump__secret_reference_wins_over_redaction(
    value: object, monkeypatch: pytest.MonkeyPatch
) -> None:
    # If the value also has an entry in _SECRET_VALUES (i.e., it was loaded
    # via !secret), the dump should render it as !secret <name>, not as a
    # redacted scalar. The sensitive marker layered on top must not change that.
    monkeypatch.setitem(yaml_util._SECRET_VALUES, str(value), "my_secret_name")
    out = yaml_util.dump({"password": value})
    assert "!secret" in out
    assert "my_secret_name" in out
    assert "\\033[8m" not in out


def test_dump__redaction_flag_does_not_leak_between_calls() -> None:
    # Per-call _Dumper subclass means show_secrets in one call doesn't
    # affect another. Run them in both orders to catch any leakage.
    redacted = yaml_util.dump({"password": SensitiveStr("hunter2")})
    raw = yaml_util.dump({"password": SensitiveStr("hunter2")}, show_secrets=True)
    redacted_again = yaml_util.dump({"password": SensitiveStr("hunter2")})

    assert "\\033[8m" in redacted
    assert "\\033[8m" not in raw
    assert "\\033[8m" in redacted_again


def test_secret_values_registered_swaps_scalars_in_dump() -> None:
    """Registered value→name mappings make dump() emit `!secret <name>` for
    matching scalars, and are removed again on exit."""
    with yaml_util.secret_values_registered({"hunter2": "wifi_password"}):
        out = yaml_util.dump({"password": make_data_base("hunter2")})
        assert "password: !secret 'wifi_password'" in out
        assert "hunter2" not in out
    out_after = yaml_util.dump({"password": make_data_base("hunter2")})
    assert "hunter2" in out_after
    assert "!secret" not in out_after
    assert yaml_util.is_secret("hunter2") is None


def test_secret_values_registered_collects_emitted_names() -> None:
    """The context yields a set recording exactly the `!secret` names the
    dumper emitted, including real secrets, and not names never swapped."""
    yaml_util._SECRET_VALUES["real_value"] = "real_name"
    with yaml_util.secret_values_registered({"hunter2": "wifi_password"}) as emitted:
        yaml_util.dump(
            {
                "password": make_data_base("hunter2"),
                "key": make_data_base("real_value"),
                "plain": make_data_base("nothing"),
            }
        )
    assert emitted == {"wifi_password", "real_name"}


def test_secret_values_registered_does_not_clobber_real_secrets() -> None:
    """A value already mapped by a real `!secret` keeps its original name."""
    yaml_util._SECRET_VALUES["hunter2"] = "original_name"
    with yaml_util.secret_values_registered({"hunter2": "generated_name"}):
        out = yaml_util.dump({"password": make_data_base("hunter2")})
        assert "!secret 'original_name'" in out
    # The pre-existing mapping survives the context exit.
    assert yaml_util.is_secret("hunter2") == "original_name"


def test_secret_values_registered_keeps_a_real_secret_loaded_meanwhile() -> None:
    """A real `!secret` registered inside the context survives its exit."""
    with yaml_util.secret_values_registered({"hunter2": "generated_name"}):
        yaml_util._SECRET_VALUES["hunter2"] = "real_name"
    assert yaml_util.is_secret("hunter2") == "real_name"


def test_secret_values_registered_nested_keeps_the_outer_collector() -> None:
    """The outer context also collects names emitted inside an inner one."""
    with yaml_util.secret_values_registered({"outer_value": "outer"}) as outer:
        with yaml_util.secret_values_registered({"inner_value": "inner"}) as inner:
            yaml_util.dump({"a": make_data_base("inner_value")})
        yaml_util.dump({"b": make_data_base("outer_value")})
    assert inner == {"inner"}
    assert outer == {"inner", "outer"}


def test_registered_secret_names(tmp_path: Path) -> None:
    """Every loaded name is returned, even two sharing a value, but not names
    registered only for a dump."""
    (tmp_path / "secrets.yaml").write_text("wifi_password: same\nap_password: same\n")
    main = tmp_path / "main.yaml"
    main.write_text("a: !secret wifi_password\nb: !secret ap_password\n")
    yaml_util.load_yaml(main)
    with yaml_util.secret_values_registered({"other": "temp_name"}):
        assert yaml_util.registered_secret_names() == {"wifi_password", "ap_password"}


@pytest.fixture(autouse=True)
def clear_dropped_merge_keys() -> None:
    """Reset the dropped-merge-key queue between tests."""
    core.CORE.data.pop(yaml_util._MERGE_WARNINGS_KEY, None)
    yield
    core.CORE.data.pop(yaml_util._MERGE_WARNINGS_KEY, None)


def test_merge_include_records_dropped_keys(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A `<<` merge that overlaps an existing key records it (shallow first-wins)."""
    (tmp_path / "a.yaml").write_text("api:\n  reboot_timeout: 5min\n")
    (tmp_path / "b.yaml").write_text("api:\n  password: secret\n")
    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text("<<: !include a.yaml\n<<: !include b.yaml\n")

    with patch.object(core.CORE, "config_path", test_yaml):
        result = yaml_util_module.load_yaml(test_yaml)

    # First definition wins; the second `api` block is dropped entirely.
    assert result["api"] == {"reboot_timeout": "5min"}

    dropped = yaml_util_module.take_dropped_merge_keys()
    assert len(dropped) == 1
    key, location = dropped[0]
    assert key == "api"
    assert "b.yaml" in location
    # Queue is drained after being taken.
    assert yaml_util_module.take_dropped_merge_keys() == []


def test_merge_include_no_overlap_records_nothing(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A `<<` merge with distinct top-level keys drops nothing."""
    (tmp_path / "a.yaml").write_text("api:\n  reboot_timeout: 5min\n")
    (tmp_path / "b.yaml").write_text("logger:\n  level: DEBUG\n")
    test_yaml = tmp_path / "test.yaml"
    test_yaml.write_text("<<: !include a.yaml\n<<: !include b.yaml\n")

    with patch.object(core.CORE, "config_path", test_yaml):
        result = yaml_util_module.load_yaml(test_yaml)

    assert result["api"] == {"reboot_timeout": "5min"}
    assert result["logger"] == {"level": "DEBUG"}
    assert yaml_util_module.take_dropped_merge_keys() == []


def test_wrapper_representers_consult_is_secret(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """!extend / !remove payloads and scalar !include paths equal to a
    registered secret are swapped, never written in cleartext, and the lost
    tag is logged."""
    from esphome.config_helpers import Extend, Remove

    with (
        caplog.at_level("WARNING", logger="esphome.yaml_util"),
        yaml_util.secret_values_registered({"hunter2": "the_secret"}),
    ):
        out = yaml_util.dump(
            {
                "a": Extend("hunter2"),
                "b": Remove("hunter2"),
                "c": Extend("plain_id"),
            }
        )
    assert out.count("!secret 'the_secret'") == 2
    assert "hunter2" not in out
    assert "!extend 'plain_id'" in out
    lost = [r.message for r in caplog.records if "dropping the" in r.message]
    assert len(lost) == 2
    assert all("hunter2" not in m for m in lost)


def test_scalar_include_path_equal_to_secret_is_swapped() -> None:
    """A scalar !include whose path equals a registered secret is swapped,
    matching the other wrapper representers."""
    include = yaml_util.IncludeFile(Path("/fake/main.yaml"), "hunter2", lambda _: {})
    with yaml_util.secret_values_registered({"hunter2": "the_secret"}):
        out = yaml_util.dump({"key": include})
    assert out == "key: !secret 'the_secret'\n"


# ---------------------------------------------------------------------------
# track_document_range=False (validated-config-cache fast path)
# ---------------------------------------------------------------------------

FAST_MODE_MAIN_YAML = """\
defaults: &defaults
  port: 6053
  reboot_timeout: 15min

esphome:
  name: !secret devname

api:
  <<: *defaults
  port: 6054

number_value: 42
float_value: 3.5
lambda_value: !lambda 'return x * 2;'
extend_value: !extend some_id
remove_value: !remove some_id
literal_value: !literal keep_me_verbatim
included: !include included.yaml
"""


@pytest.fixture
def fast_mode_config_dir(tmp_path: Path) -> Path:
    _write(tmp_path, "main.yaml", FAST_MODE_MAIN_YAML)
    _write(tmp_path, "included.yaml", "inner_key: inner_value\ninner_num: 7\n")
    _write(tmp_path, "secrets.yaml", "devname: livingroom\n")
    return tmp_path


def _resolve_includes(config: dict, module: ModuleType) -> dict:
    return {
        key: value.load() if isinstance(value, module.IncludeFile) else value
        for key, value in config.items()
    }


def test_load_yaml_fast_mode_matches_default(
    fast_mode_config_dir: Path, yaml_util_module: ModuleType
) -> None:
    """Both modes produce equal values; only the metadata wrapping differs."""
    yaml_file = fast_mode_config_dir / "main.yaml"

    normal = _resolve_includes(yaml_util_module.load_yaml(yaml_file), yaml_util_module)
    fast = _resolve_includes(
        yaml_util_module.load_yaml(yaml_file, track_document_range=False),
        yaml_util_module,
    )

    # Lambda has no __eq__; compare it by value and the rest structurally.
    fast_lambda = fast.pop("lambda_value")
    normal_lambda = normal.pop("lambda_value")
    assert fast == normal
    assert isinstance(fast_lambda, core.Lambda)
    assert fast_lambda.value == normal_lambda.value == "return x * 2;"
    assert fast["esphome"]["name"] == "livingroom"
    assert fast["api"]["port"] == 6054
    assert fast["api"]["reboot_timeout"] == "15min"
    assert fast["extend_value"] == Extend("some_id")
    assert fast["remove_value"] == Remove("some_id")
    # !literal wraps via make_literal, independent of range tracking.
    assert isinstance(fast["literal_value"], yaml_util_module.ESPLiteralValue)
    assert fast["literal_value"] == "keep_me_verbatim"

    # Fast mode returns plain values; default mode keeps the range metadata.
    assert not isinstance(fast["number_value"], yaml_util_module.ESPHomeDataBase)
    assert not isinstance(fast["float_value"], yaml_util_module.ESPHomeDataBase)
    assert all(type(key) is str for key in fast)
    assert isinstance(normal["number_value"], yaml_util_module.ESPHomeDataBase)
    assert normal["number_value"].esp_range is not None
    assert all(isinstance(key, yaml_util_module.ESPHomeDataBase) for key in normal)

    # Nested includes inherit fast mode through the recursive loader.
    included = fast["included"]
    assert not isinstance(included["inner_num"], yaml_util_module.ESPHomeDataBase)
    assert all(type(key) is str for key in included)


def test_load_yaml_fast_mode_survives_pure_python_fallback(
    fast_mode_config_dir: Path, yaml_util_module: ModuleType
) -> None:
    """The ESPHomePurePythonLoader retry must honour fast mode too."""
    yaml_file = fast_mode_config_dir / "main.yaml"

    class _AlwaysFailingLoader(yaml_util_module.ESPHomeLoader):
        def __init__(self, *args, **kwargs) -> None:
            raise EsphomeError("forced fallback to the pure-Python loader")

    with patch.object(yaml_util_module, "ESPHomeLoader", _AlwaysFailingLoader):
        fast = yaml_util_module.load_yaml(yaml_file, track_document_range=False)

    assert not isinstance(fast["number_value"], yaml_util_module.ESPHomeDataBase)
    assert all(type(key) is str for key in fast)


def test_load_yaml_fast_mode_rejects_custom_loader() -> None:
    """A caller-supplied yaml_loader cannot combine with fast mode."""
    with pytest.raises(ValueError, match="default yaml_loader"):
        yaml_util.parse_yaml(
            Path("x.yaml"),
            io.StringIO("a: 1"),
            lambda f: {},
            track_document_range=False,
        )


def test_load_yaml_fast_mode_records_dropped_merge_keys(
    fast_mode_config_dir: Path, yaml_util_module: ModuleType
) -> None:
    """The duplicate-merge-key bookkeeping must not crash on plain str keys.

    With plain keys there is no esp_range, so the recorded location falls
    back to the parent file name.
    """
    yaml_file = fast_mode_config_dir / "main.yaml"

    yaml_util_module.load_yaml(yaml_file, track_document_range=False)
    assert yaml_util_module.take_dropped_merge_keys() == [("port", str(yaml_file))]


def test_find_secret_references_in_flow_collections() -> None:
    """Flow mapping and sequence punctuation is not part of the secret name."""
    text = "a: {password: !secret wifi_pw}\nb: [!secret one, !secret 'two']\n"
    assert yaml_util.find_secret_references(text) == {"wifi_pw", "one", "two"}


@pytest.mark.parametrize("written", ["70°F", "21", "300 K", "0.5°C"])
def test_dumped_temperature_validates_again(written: str) -> None:
    """A parsed temperature dumps as a scalar with its unit, so `esphome config` output is valid input."""
    parsed = cv.temperature_with_unit(written)

    dumped = yaml_util.dump({"target": parsed})
    reloaded = yaml_util.parse_yaml(Path("dump.yaml"), io.StringIO(dumped))

    assert "[" not in dumped
    assert cv.temperature_with_unit(reloaded["target"]) == parsed


@pytest.mark.parametrize(
    ("yaml_text", "expected_offset"),
    [
        ("value: return 42;\n", 0),
        ('value: "return 42;"\n', 0),
        ("value: |-\n  return 42;\n", 1),
        ("value: >-\n  return 42;\n", 1),
    ],
)
def test_content_offset_only_for_block_scalars(
    yaml_text: str, expected_offset: int
) -> None:
    """A one-line lambda starts on its own line; only | and > move it to the next."""
    doc = yaml_util.parse_yaml(Path("test.yaml"), io.StringIO(yaml_text))
    assert doc["value"].content_offset == expected_offset
    assert doc["value"].content_start.line == expected_offset


def test_config_context_copy_to_list_children() -> None:
    """Context on a list is pushed down onto each of its items."""
    tagged = yaml_util.add_context(["a", {"k": "v"}], {"x": 1})
    tagged.copy_context_to_children()
    assert all(isinstance(item, yaml_util.ConfigContext) for item in tagged)
    assert tagged[0].vars == {"x": 1}


@pytest.mark.parametrize("track_document_range", [True, False])
def test_load_binary_and_omap_tags(
    tmp_path: Path, track_document_range: bool, yaml_util_module: ModuleType
) -> None:
    """The !!binary and !!omap tags construct the same values in both modes."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("blob: !!binary aGk=\nordered: !!omap [{a: 1}, {b: 2}]\n")
    config = yaml_util_module.load_yaml(
        yaml_file, track_document_range=track_document_range
    )
    assert bytes(config["blob"]) == b"hi"
    assert config["ordered"] == [("a", 1), ("b", 2)]


def test_load_equals_key_is_a_string(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A bare = key has the value tag and is loaded as a plain string."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("=: 1\n")
    assert yaml_util_module.load_yaml(yaml_file) == {"=": 1}


def test_load_unhashable_key_rejected(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A sequence used as a mapping key is reported as not hashable."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("? [a, b]\n: 1\n")
    with pytest.raises(EsphomeError, match="not hashable"):
        yaml_util_module.load_yaml(yaml_file)


def test_load_duplicate_key_rejected(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A repeated mapping key is an error pointing at the first declaration."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("a: 1\na: 2\n")
    with pytest.raises(EsphomeError, match='Duplicate key "a"'):
        yaml_util_module.load_yaml(yaml_file)


def test_merge_key_empty_list_adds_nothing(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Merging an empty list leaves the mapping as written."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("base:\n  <<: []\n  a: 1\n")
    assert yaml_util_module.load_yaml(yaml_file) == {"base": {"a": 1}}


def test_merge_key_list_item_must_be_mapping(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Every item of a merged sequence has to be a mapping."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("base:\n  <<: [{a: 1}, 5]\n")
    with pytest.raises(EsphomeError, match="Expected a mapping for merging"):
        yaml_util_module.load_yaml(yaml_file)


def test_merge_key_value_must_be_mapping_or_list(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A scalar cannot be merged."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("base:\n  <<: 5\n")
    with pytest.raises(EsphomeError, match="Expected a mapping or list of mappings"):
        yaml_util_module.load_yaml(yaml_file)


def test_env_var_tag(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, yaml_util_module: ModuleType
) -> None:
    """!env_var reads the environment, with an optional default."""
    monkeypatch.setenv("ESPHOME_TEST_SET", "from_env")
    monkeypatch.delenv("ESPHOME_TEST_UNSET", raising=False)
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text(
        "a: !env_var ESPHOME_TEST_SET\n"
        "b: !env_var ESPHOME_TEST_UNSET some default\n"
        "c: !env_var ESPHOME_TEST_UNSET\n"
    )
    with pytest.raises(EsphomeError, match="'ESPHOME_TEST_UNSET' not defined"):
        yaml_util_module.load_yaml(yaml_file)

    yaml_file.write_text(
        "a: !env_var ESPHOME_TEST_SET\nb: !env_var ESPHOME_TEST_UNSET some default\n"
    )
    assert yaml_util_module.load_yaml(yaml_file) == {
        "a": "from_env",
        "b": "some default",
    }


def test_env_var_tag_requires_a_name(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """An empty !env_var tag raises a proper yaml error, not an IndexError."""
    yaml_file = tmp_path / "main.yaml"
    yaml_file.write_text("a: !env_var\n")
    with pytest.raises(EsphomeError, match="requires a variable name"):
        yaml_util_module.load_yaml(yaml_file)


def test_construct_secret_missing_file_in_main_config(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """When the main config itself has no secrets.yaml the error is raised as is."""
    main_yaml = tmp_path / "main.yaml"
    main_yaml.write_text("wifi:\n  password: !secret some_secret\n")
    with (
        patch.object(core.CORE, "config_path", main_yaml),
        pytest.raises(EsphomeError, match="secrets.yaml"),
    ):
        yaml_util_module.load_yaml(main_yaml)


def test_include_dir_merge_list_skips_non_lists(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Files that do not hold a list are ignored by !include_dir_merge_list."""
    inc = tmp_path / "inc"
    inc.mkdir()
    (inc / "a.yaml").write_text("- 1\n- 2\n")
    (inc / "b.yaml").write_text("key: value\n")
    main_yaml = tmp_path / "main.yaml"
    main_yaml.write_text("items: !include_dir_merge_list inc\n")
    assert yaml_util_module.load_yaml(main_yaml) == {"items": [1, 2]}


def test_include_dir_merge_named_skips_non_mappings(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Files that do not hold a mapping are ignored by !include_dir_merge_named."""
    inc = tmp_path / "inc"
    inc.mkdir()
    (inc / "a.yaml").write_text("x: 1\n")
    (inc / "b.yaml").write_text("- 1\n")
    main_yaml = tmp_path / "main.yaml"
    main_yaml.write_text("items: !include_dir_merge_named inc\n")
    assert yaml_util_module.load_yaml(main_yaml) == {"items": {"x": 1}}


def test_construct_literal_of_unknown_node_type() -> None:
    """A node that is not a scalar, sequence or mapping yields no literal value."""
    loader = yaml_util.ESPHomeLoader(
        io.StringIO(""),
        Path("main.yaml"),
        yaml_util.load_yaml,
        track_document_range=True,
    )
    node = yaml.Node("!literal", "x", None, None)
    assert loader.construct_literal(node) is None


def test_dump_aliased_mapping_and_pair_list() -> None:
    """A shared mapping is anchored, and the dumper accepts a list of pairs."""
    shared = {"a": 1}
    dumped = yaml_util.dump({"x": shared, "y": shared})
    assert "&id001" in dumped
    assert "*id001" in dumped

    dumper = yaml_util.ESPHomeDumper(io.StringIO(), default_flow_style=None)
    node = dumper.represent_mapping("tag:yaml.org,2002:map", [("k", 1)])
    assert node.flow_style is True


def test_dump_flow_style_of_nested_mapping() -> None:
    """A mapping whose values are not plain scalars is dumped in block style."""
    dumped = yaml_util.dump({"outer": {"inner": [1, 2]}})
    assert dumped == "outer:\n  inner:\n    - 1\n    - 2\n"


def test_dump_default_flow_style_overrides_best_style() -> None:
    """An explicit default flow style on the dumper is applied to mappings."""
    dumper = yaml_util.ESPHomeDumper(io.StringIO(), default_flow_style=False)
    node = dumper.represent_mapping("tag:yaml.org,2002:map", {"a": 1})
    assert node.flow_style is False


def test_dump_bool_representer() -> None:
    """Booleans use the lowercase YAML spellings."""
    dumper = yaml_util.ESPHomeDumper(io.StringIO())
    assert dumper.represent_bool(True).value == "true"
    assert dumper.represent_bool(False).value == "false"


def test_dump_float_subclass_spellings() -> None:
    """Float subclasses reach the ESPHome float representer and use YAML spellings."""

    class Number(float):
        pass

    dumped = yaml_util.dump(
        {
            "nan": Number("nan"),
            "inf": Number("inf"),
            "ninf": Number("-inf"),
            "big": Number(1e17),
            "plain": Number(1.5),
        }
    )
    assert dumped == ("nan: .nan\ninf: .inf\nninf: -.inf\nbig: 1.0e+17\nplain: 1.5\n")


def test_dump_mapping_with_styled_key_is_block_style() -> None:
    """A key that carries a scalar style rules out the compact flow style."""
    dumper = yaml_util.ESPHomeDumper(io.StringIO(), default_flow_style=None)
    node = dumper.represent_mapping(
        "tag:yaml.org,2002:map", [(core.Lambda("return 1;"), 1)]
    )
    assert node.flow_style is False


def test_config_context_copy_to_children_ignores_strings() -> None:
    """A tagged string has no children to push the context onto."""
    tagged = yaml_util.add_context("text", {"x": 1})
    tagged.copy_context_to_children()
    assert tagged.vars == {"x": 1}


def test_add_data_ref_drains_generator_constructors() -> None:
    """A constructor that is a generator is run to completion, not just started."""
    finished: list[bool] = []

    @yaml_util._add_data_ref
    def construct(loader: object, node: yaml.Node) -> Generator[str]:
        yield "value"
        yield "extra"
        finished.append(True)

    class FakeLoader:
        track_document_range = False

    assert construct(FakeLoader(), yaml.ScalarNode("tag", "v")) == "value"
    assert finished == [True]


def test_dump_secret_valued_float_lambda_and_id() -> None:
    """Float subclasses, lambdas and IDs holding a registered secret are !secret."""

    class SecretFloat(float):
        pass

    values = {"1.5": "float_secret", "return 1;": "lambda_secret", "my_id": "id_secret"}
    with yaml_util.secret_values_registered(values):
        dumped = yaml_util.dump(
            {
                "f": SecretFloat(1.5),
                "l": core.Lambda("return 1;"),
                "i": core.ID("my_id"),
            }
        )
    assert "!secret 'float_secret'" in dumped
    assert "!secret 'lambda_secret'" in dumped
    assert "!secret 'id_secret'" in dumped


def test_named_path_collapses_dotdot_lexically_on_windows(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Windows resolves `..` before following a directory link, so named_path does too."""
    (tmp_path / "real" / "sub").mkdir(parents=True)
    # Nested, so following the link (real) and collapsing `..` (tmp_path) differ
    (tmp_path / "link").symlink_to(tmp_path / "real" / "sub")
    path = tmp_path / "link" / ".." / "x.yaml"
    if os.name != "nt":  # POSIX follows the link first
        assert yaml_util.named_path(path) == tmp_path.resolve() / "real" / "x.yaml"
    # Only yaml_util sees Windows; pathlib keeps resolving with the real os
    monkeypatch.setattr(yaml_util, "os", SimpleNamespace(name="nt", path=os.path))
    assert yaml_util.named_path(path) == tmp_path.resolve() / "x.yaml"


def test_discover_user_yaml_files_loads_an_include_with_a_templated_condition(
    tmp_path: Path,
) -> None:
    """A condition that is not static yet is loaded anyway, so its errors still show."""
    entry = _write(
        tmp_path,
        "entry.yaml",
        'packages:\n  opt: !include {file: missing.yaml, condition: "${enable}"}\n',
    )
    assert discover_user_yaml_files(entry).load_errors


def test_discover_user_yaml_files_records_directory_links(tmp_path: Path) -> None:
    """A file reached through a symlinked directory below the config directory
    records that link and its target."""
    shared = tmp_path / "shared"
    _write(shared, "wifi.yaml", "ssid: x\n")
    config_dir = tmp_path / "config"
    entry = _write(config_dir, "entry.yaml", "wifi: !include linked/wifi.yaml\n")
    (config_dir / "linked").symlink_to(shared)
    discovered = discover_user_yaml_files(entry)
    assert discovered.links == {config_dir.resolve() / "linked": shared.resolve()}


def test_registered_secret_values_maps_a_loaded_secret_to_its_name(
    tmp_path: Path,
) -> None:
    """Values loaded through `!secret` are listed with the name they came from."""
    _write(tmp_path, "secrets.yaml", "wifi_password: hunter2\n")
    entry = _write(tmp_path, "entry.yaml", "wifi:\n  password: !secret wifi_password\n")
    yaml_util.load_yaml(entry)
    assert yaml_util.registered_secret_values()["hunter2"] == "wifi_password"


def test_discover_user_yaml_files_lists_only_existing_files_after_a_load_error(
    tmp_path: Path,
) -> None:
    """A failed top-level load still reports only files that exist."""
    entry = _write(tmp_path, "entry.yaml", "!include missing.yaml\n")
    discovered = discover_user_yaml_files(entry)
    assert discovered.load_errors
    assert discovered.files == [entry.resolve()]
    assert list(discovered.aliases) == [entry.resolve()]


def test_dump_literal_inside_a_shared_container_keeps_the_container() -> None:
    """A literal must not take over the alias of the list that holds it."""
    shared = [yaml_util.make_literal({"x": "y"})]
    out = yaml_util.dump({"a": shared, "b": shared})
    loaded = yaml.load(out.replace("!literal", ""), Loader=yaml.SafeLoader)
    assert loaded == {"a": [{"x": "y"}], "b": [{"x": "y"}]}


@pytest.fixture
def shared_value_secrets_config(tmp_path: Path) -> Path:
    """A device config whose two !secret fields resolve to the same value."""
    (tmp_path / "secrets.yaml").write_text(
        "ap_password: example-password\nremote_shell_password: example-password\n"
    )
    config = tmp_path / "device.yaml"
    config.write_text(
        "wifi:\n"
        "  ap:\n"
        "    password: !secret ap_password\n"
        "remote_shell:\n"
        "  password: !secret remote_shell_password\n"
    )
    return config


def test_dump_distinct_secret_names_for_shared_value(
    shared_value_secrets_config: Path, yaml_util_module: ModuleType
) -> None:
    """Two secrets that share a value keep their own names when dumped.

    Regression test for https://github.com/esphome/esphome/issues/22319:
    _SECRET_VALUES is keyed by resolved value, so the last-loaded name used to
    overwrite earlier ones and dump() emitted the wrong !secret reference.
    """
    with patch.object(core.CORE, "config_path", shared_value_secrets_config):
        data = yaml_util_module.load_yaml(shared_value_secrets_config)
        dumped = yaml_util_module.dump(data)

    assert "password: !secret 'ap_password'" in dumped
    assert "password: !secret 'remote_shell_password'" in dumped


def test_construct_secret_handles_unwrappable_value(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """A secret whose value cannot be wrapped still loads.

    make_data_base() cannot wrap a bool (add_class_to_obj() raises TypeError),
    so the value stays a plain bool and no secret_name is recorded on it.
    """
    (tmp_path / "secrets.yaml").write_text("feature_enabled: true\n")
    config = tmp_path / "device.yaml"
    config.write_text("feature:\n  enabled: !secret feature_enabled\n")

    with patch.object(core.CORE, "config_path", config):
        data = yaml_util_module.load_yaml(config)

    assert data["feature"]["enabled"] is True


def test_sensitive_rewrap_keeps_secret_name(
    shared_value_secrets_config: Path, yaml_util_module: ModuleType
) -> None:
    """cv.sensitive re-wrapping keeps each field's own !secret name.

    The validate output path runs values through cv.sensitive, which builds
    a fresh SensitiveStr; the per-field name must survive that re-wrap, or
    two secrets sharing a value still collide on dump (issue #22319).
    """
    with patch.object(core.CORE, "config_path", shared_value_secrets_config):
        data = yaml_util_module.load_yaml(shared_value_secrets_config)
        # What cv.sensitive(validate_password) does to the loaded value:
        # validate, then re-wrap in a fresh SensitiveStr.
        wrapped = cv.sensitive(cv.string)(data["wifi"]["ap"]["password"])
        dumped = yaml_util_module.dump({"wifi": {"ap": {"password": wrapped}}})

    assert "password: !secret 'ap_password'" in dumped


def test_dump_show_secrets_ignores_per_field_secret_name(
    shared_value_secrets_config: Path, yaml_util_module: ModuleType
) -> None:
    """show_secrets dumps resolved values even when the field keeps its name.

    CORE.config_hash and --show-secrets rely on the resolved content, not on
    !secret references, so per-field names must not leak into that mode.
    """
    with patch.object(core.CORE, "config_path", shared_value_secrets_config):
        data = yaml_util_module.load_yaml(shared_value_secrets_config)
        dumped = yaml_util_module.dump(data, show_secrets=True)

    assert "example-password" in dumped
    assert "!secret" not in dumped


def test_dump_tagged_value_uses_per_field_secret_name() -> None:
    """A tagged value named by its field alone dumps as that !secret.

    The value-keyed registry has no entry, so the tag fallback must not
    look the name up there.
    """
    value = yaml_util.make_data_base("example-password")
    value.secret_name = "ap_password"

    with patch.dict(yaml_util._SECRET_VALUES, clear=True):
        dumped = yaml_util.dump({"id": Extend(value)})

    assert "id: !secret 'ap_password'" in dumped


def test_dump_distinct_secret_names_for_shared_lambda(
    tmp_path: Path, yaml_util_module: ModuleType
) -> None:
    """Two !lambda secrets with the same body keep their own names when dumped."""
    (tmp_path / "secrets.yaml").write_text(
        "first_lambda: !lambda 'return 42;'\nsecond_lambda: !lambda 'return 42;'\n"
    )
    config = tmp_path / "device.yaml"
    config.write_text(
        "first:\n  value: !secret first_lambda\nsecond:\n  value: !secret second_lambda\n"
    )

    with patch.object(core.CORE, "config_path", config):
        data = yaml_util_module.load_yaml(config)
        dumped = yaml_util_module.dump(data)

    assert "value: !secret 'first_lambda'" in dumped
    assert "value: !secret 'second_lambda'" in dumped
