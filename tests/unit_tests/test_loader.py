"""Unit tests for esphome.loader module."""

import ast
import logging
from pathlib import Path
import sys
import textwrap
from types import ModuleType
from unittest.mock import MagicMock, patch

import pytest

from esphome.component_aliases import COMPONENT_ALIASES
from esphome.loader import (
    _COMPONENT_CACHE,
    CORE_COMPONENTS_PATH,
    AliasMeta,
    ComponentManifest,
    ComponentMetaFinder,
    FileResource,
    _AliasFinder,
    _AliasLoader,
    _build_alias_map,
    _install_alias_finder,
    _read_aliases,
    _replace_component_manifest,
    clear_component_meta_finders,
    get_alias_metadata,
    get_component,
    get_platform,
    install_meta_finder,
)
from tests.testing_helpers import ComponentManifestOverride

# ---------------------------------------------------------------------------
# ComponentManifestOverride
# ---------------------------------------------------------------------------


def _make_manifest(*, to_code=None, dependencies=None) -> ComponentManifest:
    """Return a ComponentManifest backed by a minimal mock module."""
    mod = MagicMock()
    mod.to_code = to_code
    mod.DEPENDENCIES = dependencies or []
    return ComponentManifest(mod)


def test_testing_manifest_delegates_to_wrapped() -> None:
    """Unoverridden attributes fall through to the wrapped manifest."""
    inner = _make_manifest(dependencies=["wifi"])
    tm = ComponentManifestOverride(inner)
    assert tm.dependencies == ["wifi"]


def test_testing_manifest_override_shadows_wrapped() -> None:
    """An assigned attribute shadows the wrapped value."""
    inner = _make_manifest(dependencies=["wifi"])
    tm = ComponentManifestOverride(inner)
    tm.dependencies = ["ble"]
    assert tm.dependencies == ["ble"]
    # Wrapped value unchanged
    assert inner.dependencies == ["wifi"]


def test_testing_manifest_to_code_suppression() -> None:
    """Setting to_code=None suppresses code generation."""

    async def real_to_code(config):
        pass

    inner = _make_manifest(to_code=real_to_code)
    tm = ComponentManifestOverride(inner)
    tm.to_code = None
    assert tm.to_code is None


def test_testing_manifest_enable_codegen_removes_suppression() -> None:
    """enable_codegen() removes the to_code override, restoring the original."""

    async def real_to_code(config):
        pass

    inner = _make_manifest(to_code=real_to_code)
    tm = ComponentManifestOverride(inner)
    tm.to_code = None
    assert tm.to_code is None

    tm.enable_codegen()
    assert tm.to_code is real_to_code


def test_testing_manifest_enable_codegen_preserves_other_overrides() -> None:
    """enable_codegen() only removes to_code; other overrides survive."""
    inner = _make_manifest(dependencies=["wifi"])
    tm = ComponentManifestOverride(inner)
    tm.to_code = None
    tm.dependencies = ["ble"]

    tm.enable_codegen()

    assert tm.to_code is inner.to_code
    assert tm.dependencies == ["ble"]


def test_testing_manifest_restore_clears_all_overrides() -> None:
    """restore() removes every override, reverting all attributes to wrapped values."""

    async def real_to_code(config):
        pass

    inner = _make_manifest(to_code=real_to_code, dependencies=["wifi"])
    tm = ComponentManifestOverride(inner)
    tm.to_code = None
    tm.dependencies = ["ble"]

    tm.restore()

    assert tm.to_code is real_to_code
    assert tm.dependencies == ["wifi"]


def test_replace_component_manifest_installs_override() -> None:
    """_replace_component_manifest replaces the cached manifest for a domain."""
    inner = _make_manifest()
    override = ComponentManifestOverride(inner)

    _replace_component_manifest("_test_dummy_domain", override)

    assert get_component("_test_dummy_domain") is override


def test_component_manifest_resources_with_filter_source_files() -> None:
    """Test that ComponentManifest.resources correctly filters out excluded files."""
    # Create a mock module with FILTER_SOURCE_FILES function
    mock_module = MagicMock()
    mock_module.FILTER_SOURCE_FILES = lambda: [
        "platform_esp32.cpp",
        "platform_esp8266.cpp",
    ]
    mock_module.__package__ = "esphome.components.test_component"

    # Create ComponentManifest instance
    manifest = ComponentManifest(mock_module)

    # Mock the files in the package
    def create_mock_file(filename: str) -> MagicMock:
        mock_file = MagicMock()
        mock_file.name = filename
        mock_file.is_file.return_value = True
        return mock_file

    mock_files = [
        create_mock_file("test.cpp"),
        create_mock_file("test.h"),
        create_mock_file("platform_esp32.cpp"),
        create_mock_file("platform_esp8266.cpp"),
        create_mock_file("common.cpp"),
        create_mock_file("README.md"),  # Should be excluded by extension
    ]

    # Mock importlib.resources
    with patch("importlib.resources.files") as mock_files_func:
        mock_package_files = MagicMock()
        mock_package_files.iterdir.return_value = mock_files
        mock_package_files.joinpath = lambda name: MagicMock(is_file=lambda: True)
        mock_files_func.return_value = mock_package_files

        # Get resources
        resources = manifest.resources

        # Convert to list of filenames for easier testing
        resource_names = [r.resource for r in resources]

        # Check that platform files are excluded
        assert "platform_esp32.cpp" not in resource_names
        assert "platform_esp8266.cpp" not in resource_names

        # Check that other source files are included
        assert "test.cpp" in resource_names
        assert "test.h" in resource_names
        assert "common.cpp" in resource_names

        # Check that non-source files are excluded
        assert "README.md" not in resource_names

        # Verify the correct number of resources
        assert len(resources) == 3  # test.cpp, test.h, common.cpp


# ---------------------------------------------------------------------------
# recursive_sources — used only by the core "esphome" manifest so that files
# in esphome/core/<subdir>/*.cpp (e.g. esphome/core/wake/wake_host.cpp) are
# discovered without promoting <subdir>/ to a Python subpackage.
# ---------------------------------------------------------------------------


def _mock_file(filename: str) -> MagicMock:
    m = MagicMock()
    m.name = filename
    m.is_file.return_value = True
    m.is_dir.return_value = False
    return m


def _mock_component_module(package: str) -> MagicMock:
    """Mock a component's ``__init__`` module without ``FILTER_SOURCE_FILES``."""
    m = MagicMock()
    m.__package__ = m.__name__ = package
    del m.FILTER_SOURCE_FILES
    return m


def _mock_dir(dirname: str, children: list, has_init: bool = False) -> MagicMock:
    """Mock a directory entry with an iterdir() and joinpath('__init__.py')."""
    d = MagicMock()
    d.name = dirname
    d.is_file.return_value = False
    d.is_dir.return_value = True
    d.iterdir.return_value = children
    init_marker = MagicMock()
    init_marker.is_file.return_value = has_init
    d.joinpath.return_value = init_marker
    return d


def test_component_manifest_resources_non_recursive_skips_subdirs() -> None:
    """Default (recursive_sources=False) does not descend into subdirectories."""
    mock_module = _mock_component_module("esphome.components.test_component")

    manifest = ComponentManifest(mock_module)  # recursive_sources defaults to False

    top_level = [
        _mock_file("top.cpp"),
        _mock_dir("subdir", [_mock_file("nested.cpp")]),
    ]
    with patch("importlib.resources.files") as mock_files_func:
        pkg = MagicMock()
        pkg.iterdir.return_value = top_level
        mock_files_func.return_value = pkg

        names = [r.resource for r in manifest.resources]

    assert names == ["top.cpp"]


def test_component_manifest_resources_recursive_walks_non_subpackage_subdirs() -> None:
    """With recursive_sources=True, a subdir without __init__.py is walked."""
    mock_module = _mock_component_module("esphome.core")

    manifest = ComponentManifest(mock_module, recursive_sources=True)

    wake_dir = _mock_dir(
        "wake",
        [
            _mock_file("wake_host.cpp"),
            _mock_file("wake_host.h"),
            _mock_file("README.md"),  # wrong suffix, excluded
        ],
        has_init=False,
    )
    top_level = [
        _mock_file("wake.h"),
        wake_dir,
    ]
    with patch("importlib.resources.files") as mock_files_func:
        pkg = MagicMock()
        pkg.iterdir.return_value = top_level
        mock_files_func.return_value = pkg

        names = sorted(r.resource for r in manifest.resources)

    assert names == ["wake.h", "wake/wake_host.cpp", "wake/wake_host.h"]


def test_component_manifest_resources_recursive_skips_subpackages() -> None:
    """Subdirectories that ARE Python subpackages (contain __init__.py) are
    skipped even with recursive_sources=True — those load as their own
    ComponentManifest and would otherwise be double-counted."""
    mock_module = _mock_component_module("esphome.components.haier")

    manifest = ComponentManifest(mock_module, recursive_sources=True)

    button_pkg = _mock_dir(
        "button",
        [_mock_file("self_cleaning.cpp")],
        has_init=True,  # Python subpackage — must be skipped.
    )
    top_level = [
        _mock_file("haier.cpp"),
        button_pkg,
    ]
    with patch("importlib.resources.files") as mock_files_func:
        pkg = MagicMock()
        pkg.iterdir.return_value = top_level
        mock_files_func.return_value = pkg

        names = [r.resource for r in manifest.resources]

    assert names == ["haier.cpp"]


def test_component_manifest_resources_recursive_skips_pycache() -> None:
    """__pycache__ inside a recursive walk must never be descended into."""
    mock_module = _mock_component_module("esphome.core")

    manifest = ComponentManifest(mock_module, recursive_sources=True)

    # __pycache__ is_dir=True but must be skipped without checking __init__.py
    # or calling iterdir (would yield compiled artifacts).
    pycache = _mock_dir("__pycache__", [_mock_file("wake.cpython-314.pyc")])
    top_level = [
        _mock_file("wake.h"),
        pycache,
    ]
    with patch("importlib.resources.files") as mock_files_func:
        pkg = MagicMock()
        pkg.iterdir.return_value = top_level
        mock_files_func.return_value = pkg

        names = [r.resource for r in manifest.resources]

    assert names == ["wake.h"]


def test_component_manifest_resources_recursive_filter_source_files_supports_subpaths() -> (
    None
):
    """FILTER_SOURCE_FILES entries using '/'-joined subpaths exclude files
    inside a recursively-walked subdir."""
    mock_module = MagicMock()
    mock_module.__package__ = "esphome.core"
    mock_module.FILTER_SOURCE_FILES = lambda: ["wake/wake_host.cpp"]

    manifest = ComponentManifest(mock_module, recursive_sources=True)

    wake_dir = _mock_dir(
        "wake",
        [
            _mock_file("wake_host.cpp"),  # excluded
            _mock_file("wake_freertos.cpp"),  # kept
        ],
    )
    with patch("importlib.resources.files") as mock_files_func:
        pkg = MagicMock()
        pkg.iterdir.return_value = [wake_dir]
        mock_files_func.return_value = pkg

        names = [r.resource for r in manifest.resources]

    assert names == ["wake/wake_freertos.cpp"]


@pytest.mark.parametrize(
    ("package_platform", "platform_filter", "expected"),
    [
        (False, None, ["hub.cpp"]),
        (False, ["hub.cpp"], ["hub_extra.cpp"]),
        (True, None, ["hub.cpp", "hub_extra.cpp"]),
    ],
    ids=["inherits_parent_filter", "keeps_own_filter", "package_ignores_parent"],
)
def test_component_manifest_resources_platform_filter(
    package_platform: bool, platform_filter: list[str] | None, expected: list[str]
) -> None:
    """A module platform (sensor.py) without its own filter uses its component's;
    a package platform (sensor/__init__.py) has its own directory and does not."""
    parent = ModuleType("esphome.components._test_parent")
    parent.FILTER_SOURCE_FILES = lambda: ["hub_extra.cpp"]
    platform = ModuleType("esphome.components._test_parent.sensor")
    platform.__package__ = platform.__name__ if package_platform else parent.__name__
    if platform_filter is not None:
        platform.FILTER_SOURCE_FILES = lambda: platform_filter
    with (
        patch.dict(sys.modules, {parent.__name__: parent}),
        patch("importlib.resources.files") as mock_files_func,
    ):
        mock_files_func.return_value.iterdir.return_value = [
            _mock_file("hub.cpp"),
            _mock_file("hub_extra.cpp"),
        ]
        names = [r.resource for r in ComponentManifest(platform).resources]

    assert names == expected


# ---------------------------------------------------------------------------
# Component aliases (renamed-platform back-compat)
# ---------------------------------------------------------------------------
#
# The framework here is the substrate behind `ALIASES = [...]` on component
# `__init__.py` files. These tests pin down the AST scanner, the resulting
# global alias map, the Python-import `sys.meta_path` finder, and the
# integration with `get_component`. The rp2 → rp2040 actual mapping in this
# repo is used as a real-world fixture; other cases use temp dirs / mocks so
# the framework's behavior is testable in isolation.


def _write_component(root: Path, name: str, body: str) -> None:
    """Write a fake component package at ``root/<name>/__init__.py``."""
    pkg = root / name
    pkg.mkdir()
    (pkg / "__init__.py").write_text(body)


def test_read_aliases_extracts_list_literal(tmp_path: Path) -> None:
    """AST scan should pick up ``ALIASES = ["legacy"]`` without executing."""
    init = tmp_path / "__init__.py"
    init.write_text("ALIASES = ['legacy_name']\n")
    aliases, removal = _read_aliases(init, ast)
    assert aliases == ["legacy_name"]
    assert removal is None


def test_read_aliases_extracts_removal_version(tmp_path: Path) -> None:
    """``ALIAS_REMOVAL_VERSION`` should be paired with the alias list."""
    init = tmp_path / "__init__.py"
    init.write_text(
        textwrap.dedent("""\
            ALIASES = ['old']
            ALIAS_REMOVAL_VERSION = "2027.7.0"
            """)
    )
    aliases, removal = _read_aliases(init, ast)
    assert aliases == ["old"]
    assert removal == "2027.7.0"


def test_read_aliases_skips_dynamic_forms(tmp_path: Path) -> None:
    """A call-expression / non-literal ALIASES shouldn't surface — the
    scanner deliberately ignores anything non-static to keep behavior
    predictable (and avoid executing component code)."""
    init = tmp_path / "__init__.py"
    init.write_text("ALIASES = list_helper()\nALIASES = ['caught'] if False else []\n")
    aliases, _ = _read_aliases(init, ast)
    assert aliases == []


def test_read_aliases_returns_empty_for_missing_declaration(tmp_path: Path) -> None:
    init = tmp_path / "__init__.py"
    init.write_text("CODEOWNERS = ['@me']\n")
    aliases, removal = _read_aliases(init, ast)
    assert aliases == []
    assert removal is None


def test_read_aliases_handles_syntax_error(tmp_path: Path) -> None:
    """A broken __init__.py shouldn't crash the alias scanner — it'll
    surface as an ImportError elsewhere, but the scanner just yields
    nothing so other components keep working.

    The source must contain the substring ``ALIASES`` so the scanner
    actually attempts to parse the file; otherwise the early-return
    optimization would short-circuit before reaching the parser and
    this test would not exercise the syntax-error branch.
    """
    init = tmp_path / "__init__.py"
    init.write_text("ALIASES = ['oops'\ndef broken( :\n")
    assert _read_aliases(init, ast) == ([], None)


def test_build_alias_map_aggregates_components(tmp_path: Path) -> None:
    """End-to-end map build over a fake components dir."""
    _write_component(tmp_path, "newcomp", "ALIASES = ['oldcomp']\n")
    _write_component(tmp_path, "other", "")

    with patch("esphome.loader.CORE_COMPONENTS_PATH", tmp_path):
        alias_map, meta_map = _build_alias_map()

    assert alias_map == {"oldcomp": "newcomp"}
    assert meta_map == {"oldcomp": AliasMeta(canonical="newcomp", removal_version=None)}


def test_build_alias_map_carries_removal_version(tmp_path: Path) -> None:
    _write_component(
        tmp_path,
        "newcomp",
        "ALIASES = ['oldcomp']\nALIAS_REMOVAL_VERSION = '2028.1.0'\n",
    )

    with patch("esphome.loader.CORE_COMPONENTS_PATH", tmp_path):
        _, meta_map = _build_alias_map()

    assert meta_map["oldcomp"].removal_version == "2028.1.0"


def test_build_alias_map_rejects_duplicate_alias(tmp_path: Path) -> None:
    """If two canonical components both claim the same legacy alias,
    routing becomes ambiguous — the build must refuse to start so the
    conflict surfaces immediately at import time, not later as a
    'mysterious wrong component' bug."""
    _write_component(tmp_path, "comp_a", "ALIASES = ['shared']\n")
    _write_component(tmp_path, "comp_b", "ALIASES = ['shared']\n")

    from esphome.core import EsphomeError

    with (
        patch("esphome.loader.CORE_COMPONENTS_PATH", tmp_path),
        pytest.raises(EsphomeError, match="shared"),
    ):
        _build_alias_map()


def test_build_alias_map_handles_missing_dir(tmp_path: Path) -> None:
    """If the components directory doesn't exist (unlikely in production,
    but possible in some test contexts), we want an empty map rather than
    a crash — the rest of the loader can still function."""
    fake = tmp_path / "does-not-exist"
    assert not fake.exists()
    with patch("esphome.loader.CORE_COMPONENTS_PATH", fake):
        alias_map, meta_map = _build_alias_map()
    assert alias_map == {}
    assert meta_map == {}


# ---- Live integration against the real rp2/rp2040 mapping in this repo ----


def test_real_alias_map_includes_rp2040() -> None:
    """The rp2 component declares ``ALIASES = ['rp2040']`` in this repo;
    the live alias map should surface it. This guards against future
    refactors silently dropping the declaration."""
    meta = get_alias_metadata()
    assert "rp2040" in meta
    assert meta["rp2040"].canonical == "rp2"
    assert meta["rp2040"].removal_version == "2027.7.0"


def test_alias_registry_matches_component_tree() -> None:
    """The checked-in registry must match a live scan of the component tree."""
    _, meta_map = _build_alias_map()
    expected = {
        alias: (meta.canonical, meta.removal_version)
        for alias, meta in meta_map.items()
    }
    assert expected == COMPONENT_ALIASES, (
        "esphome/component_aliases.py is out of date; "
        "run script/build_alias_registry.py"
    )


def test_alias_map_built_from_registry() -> None:
    """The runtime alias map comes from the generated registry, not a scan."""
    with (
        patch(
            "esphome.component_aliases.COMPONENT_ALIASES",
            {"legacy": ("modern", "2099.1.0")},
        ),
        patch("esphome.loader._ALIAS_META_CACHE", None),
    ):
        assert get_alias_metadata() == {
            "legacy": AliasMeta(canonical="modern", removal_version="2099.1.0")
        }


def test_get_component_resolves_alias() -> None:
    """``get_component('rp2040')`` should return the rp2 manifest — every
    caller of the loader (dep checker, schema validator, codegen) hits
    the canonical component without knowing about the alias."""
    rp2 = get_component("rp2")
    rp2040 = get_component("rp2040")
    assert rp2 is not None
    assert rp2040 is rp2


def test_alias_finder_resolves_top_level_import() -> None:
    """``import esphome.components.rp2040`` resolves to the canonical
    module via the meta-path finder."""
    # Remove any cached entry so we exercise the finder, not sys.modules cache.
    sys.modules.pop("esphome.components.rp2040", None)
    finder = _AliasFinder()
    spec = finder.find_spec("esphome.components.rp2040", None)
    assert spec is not None

    import esphome.components.rp2
    import esphome.components.rp2040

    assert esphome.components.rp2040 is esphome.components.rp2


def test_alias_finder_resolves_submodule_import() -> None:
    """``from esphome.components.rp2040 import boards`` routes through to
    ``esphome.components.rp2.boards`` — same submodule object on both
    paths."""
    sys.modules.pop("esphome.components.rp2040.boards", None)
    finder = _AliasFinder()
    spec = finder.find_spec("esphome.components.rp2040.boards", None)
    assert spec is not None

    from esphome.components.rp2 import boards as rp2_boards
    from esphome.components.rp2040 import boards as rp2040_boards

    assert rp2040_boards is rp2_boards


def test_alias_finder_ignores_non_components_path() -> None:
    """The finder must scope itself to ``esphome.components.<X>`` —
    everything else (other esphome submodules, third-party packages) is
    left for the normal import machinery."""
    finder = _AliasFinder()
    assert finder.find_spec("esphome.core", None) is None
    assert finder.find_spec("os.path", None) is None
    # `esphome.components` itself (no domain segment) is not a candidate.
    assert finder.find_spec("esphome.components", None) is None


# ---------------------------------------------------------------------------
# YAML pre-pass: top-level key rename + centralized deprecation warning
# ---------------------------------------------------------------------------
#
# The companion to the loader-side alias map: ``esphome.config`` runs a
# pre-pass over the user's parsed YAML that rewrites legacy top-level keys
# to their canonical names, surfacing a one-shot deprecation warning. These
# tests pin down the rewrite behavior, the warning text, and the
# both-keys-present conflict.


def test_resolve_component_aliases_renames_legacy_key(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A legacy alias key ``rp2040:`` should be renamed to the canonical
    ``rp2:`` and a deprecation warning citing the removal version logged."""
    import logging

    from esphome.config import _ALIAS_WARNED_KEY, _resolve_component_aliases
    from esphome.core import CORE

    CORE.data.pop(_ALIAS_WARNED_KEY, None)  # ensure the warning fires
    config = {"esphome": {"name": "test"}, "rp2040": {"board": "rpipicow"}}

    with caplog.at_level(logging.WARNING, logger="esphome.config"):
        _resolve_component_aliases(config)

    assert "rp2040" not in config
    assert config["rp2"] == {"board": "rpipicow"}
    assert any(
        "'rp2040:' top-level key is deprecated" in record.message
        and "rename it to 'rp2:'" in record.message
        and "2027.7.0" in record.message
        for record in caplog.records
    )


def test_resolve_component_aliases_dedupes_warning_within_a_run(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Schema validators can run twice (auto-load discovery + final pass)
    so the rename pass must emit the warning only once per alias per run.
    Deduped via ``CORE.data``; cleared between runs."""
    import logging

    from esphome.config import _ALIAS_WARNED_KEY, _resolve_component_aliases
    from esphome.core import CORE

    CORE.data.pop(_ALIAS_WARNED_KEY, None)
    with caplog.at_level(logging.WARNING, logger="esphome.config"):
        _resolve_component_aliases({"rp2040": {"board": "rpipicow"}})
        _resolve_component_aliases({"rp2040": {"board": "rpipico2w"}})

    matches = [
        r
        for r in caplog.records
        if "'rp2040:' top-level key is deprecated" in r.message
    ]
    assert len(matches) == 1


def test_resolve_component_aliases_rejects_both_keys_present() -> None:
    """If the user has BOTH legacy and canonical keys, silently dropping
    one would hide a real misconfiguration. Raise instead."""
    import voluptuous as vol

    from esphome.config import _ALIAS_WARNED_KEY, _resolve_component_aliases
    from esphome.core import CORE

    CORE.data.pop(_ALIAS_WARNED_KEY, None)
    config = {
        "rp2": {"board": "rpipicow"},
        "rp2040": {"board": "rpipicow"},
    }
    with pytest.raises(vol.Invalid, match="Both 'rp2040:'"):
        _resolve_component_aliases(config)


def test_resolve_component_aliases_no_op_when_no_legacy_keys() -> None:
    """The pre-pass must be a no-op (no warning, no mutation) for configs
    that already use canonical keys."""
    import logging

    from esphome.config import _ALIAS_WARNED_KEY, _resolve_component_aliases
    from esphome.core import CORE

    CORE.data.pop(_ALIAS_WARNED_KEY, None)
    config = {"esphome": {"name": "test"}, "rp2": {"board": "rpipicow"}}
    original = dict(config)

    with caplog_at_warning() as records:
        _resolve_component_aliases(config)

    assert config == original
    assert not any("deprecated" in r.message for r in records)
    _ = logging  # silence unused-import in branches that don't read records


# Helper context manager — small enough to inline rather than pull in
# caplog for the simple "did anything warn?" case above.
import contextlib  # noqa: E402


@contextlib.contextmanager
def caplog_at_warning():
    """Minimal in-test caplog substitute: collect WARNING records on a
    dedicated handler attached to ``esphome.config``."""
    import logging

    logger = logging.getLogger("esphome.config")
    records: list[logging.LogRecord] = []

    class _Handler(logging.Handler):
        def emit(self, record):  # noqa: D401
            records.append(record)

    handler = _Handler(level=logging.WARNING)
    logger.addHandler(handler)
    prev_level = logger.level
    logger.setLevel(logging.WARNING)
    try:
        yield records
    finally:
        logger.removeHandler(handler)
        logger.setLevel(prev_level)


def test_component_version_absent_by_default() -> None:
    """A component declaring no COMPONENT_VERSION reports None rather than raising.

    Declaring one is optional, so the common case must stay silent.
    """
    mod = ModuleType("esphome.components.no_version")
    assert ComponentManifest(mod).component_version is None


def test_component_version_read_from_module() -> None:
    mod = ModuleType("esphome.components.has_version")
    mod.COMPONENT_VERSION = "1.2.3"
    assert ComponentManifest(mod).component_version == "1.2.3"


def test_component_version_coerced_to_str() -> None:
    """A non-string COMPONENT_VERSION is coerced rather than rejected."""
    mod = ModuleType("esphome.components.odd_version")
    mod.COMPONENT_VERSION = 7
    assert ComponentManifest(mod).component_version == "7"


def test_file_resource_path_yields_real_file() -> None:
    """``FileResource.path`` resolves a packaged resource to a real path."""
    resource = FileResource("esphome.core", "config.py")
    with resource.path() as path:
        assert path.is_file()
        assert path.name == "config.py"


def test_component_manifest_metadata_properties() -> None:
    """Metadata properties read their module-level declarations."""
    instance_type = object()
    module = ModuleType("esphome.components.fake")
    module.CODEOWNERS = ["@owner"]
    module.ALIASES = ["legacy"]
    module.ALIAS_REMOVAL_VERSION = "2099.1.0"
    module.INSTANCE_TYPE = instance_type
    manifest = ComponentManifest(module)
    assert manifest.codeowners == ["@owner"]
    assert manifest.aliases == ["legacy"]
    assert manifest.alias_removal_version == "2099.1.0"
    assert manifest.instance_type is instance_type


def test_component_manifest_metadata_defaults() -> None:
    """Missing declarations fall back to their defaults."""
    manifest = ComponentManifest(ModuleType("esphome.components.fake"))
    assert manifest.codeowners == []
    assert manifest.aliases == []
    assert manifest.alias_removal_version is None
    assert manifest.instance_type is None


def test_component_manifest_resources_recursive_skips_non_file_entries() -> None:
    """Nested directories inside a walked subdirectory are ignored."""
    mock_module = _mock_component_module("esphome.core")
    manifest = ComponentManifest(mock_module, recursive_sources=True)

    group = _mock_dir(
        "group", [_mock_dir("deeper", []), _mock_file("real.cpp")], has_init=False
    )
    with patch("importlib.resources.files") as mock_files_func:
        pkg = MagicMock()
        pkg.iterdir.return_value = [group]
        mock_files_func.return_value = pkg
        names = [r.resource for r in manifest.resources]

    assert names == ["group/real.cpp"]


@pytest.fixture
def meta_finder_root(tmp_path: Path) -> Path:
    """A components directory holding one real component package."""
    _write_component(tmp_path, "metacomp", "VALUE = 1\n")
    return tmp_path


def test_component_meta_finder_finds_component(meta_finder_root: Path) -> None:
    """A direct component present on disk resolves to a spec."""
    finder = ComponentMetaFinder(meta_finder_root)
    spec = finder.find_spec("esphome.components.metacomp", None)
    assert spec is not None
    assert spec.name == "esphome.components.metacomp"


def test_component_meta_finder_returns_none_when_not_found(
    meta_finder_root: Path,
) -> None:
    """A component absent from the directory is left to other finders."""
    finder = ComponentMetaFinder(meta_finder_root)
    assert finder.find_spec("esphome.components.absentcomp", None) is None


@pytest.mark.parametrize("contents", [[], ["__pycache__"]])
def test_component_meta_finder_skips_directory_without_init(
    tmp_path: Path, contents: list[str]
) -> None:
    """A directory without ``__init__.py`` must not shadow a core component."""
    stale = tmp_path / "json"
    stale.mkdir()
    for name in contents:
        (stale / name).mkdir()
    finder = ComponentMetaFinder(tmp_path)
    assert finder.find_spec("esphome.components.json", None) is None


def test_directory_without_init_does_not_shadow_core_component(tmp_path: Path) -> None:
    """With the finder installed, the core component still loads and its files resolve."""
    (tmp_path / "json" / "__pycache__").mkdir(parents=True)
    saved = list(sys.meta_path)
    with patch.dict(sys.modules), patch.dict(_COMPONENT_CACHE):
        sys.modules.pop("esphome.components.json", None)
        _COMPONENT_CACHE.pop("json", None)
        try:
            install_meta_finder(tmp_path)
            manifest = get_component("json")
            assert manifest is not None
            assert manifest.resources
        finally:
            sys.meta_path[:] = saved
    assert Path(manifest.module.__file__).parent == CORE_COMPONENTS_PATH / "json"


def test_component_meta_finder_ignores_other_names(meta_finder_root: Path) -> None:
    """Non-component names and platform submodules are not handled."""
    finder = ComponentMetaFinder(meta_finder_root)
    assert finder.find_spec("os.path", None) is None
    assert finder.find_spec("esphome.components.metacomp.sensor", None) is None


def test_component_meta_finder_respects_allowed_components(
    meta_finder_root: Path,
) -> None:
    """Components outside the allow list are skipped."""
    finder = ComponentMetaFinder(meta_finder_root, allowed_components=["other"])
    assert finder.find_spec("esphome.components.metacomp", None) is None
    allowed = ComponentMetaFinder(meta_finder_root, allowed_components=["metacomp"])
    assert allowed.find_spec("esphome.components.metacomp", None) is not None


def test_install_and_clear_component_meta_finders(meta_finder_root: Path) -> None:
    """Installing adds a finder to ``sys.meta_path`` and clearing removes it."""
    saved = list(sys.meta_path)
    try:
        install_meta_finder(meta_finder_root, ["metacomp"])
        assert isinstance(sys.meta_path[0], ComponentMetaFinder)
        clear_component_meta_finders()
        assert not any(isinstance(f, ComponentMetaFinder) for f in sys.meta_path)
    finally:
        sys.meta_path[:] = saved


def test_lookup_module_import_error_missing_module_returns_none(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A missing component is logged at info level and returns ``None``."""
    with caplog.at_level(logging.INFO, logger="esphome.loader"):
        assert get_component("definitely_missing_component_xyz") is None
    assert "Unable to import component definitely_missing_component_xyz" in caplog.text
    assert "definitely_missing_component_xyz" not in _COMPONENT_CACHE


def test_lookup_module_missing_platform_returns_none(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A platform file that does not exist is "not found", not an error."""
    with caplog.at_level(logging.INFO, logger="esphome.loader"):
        assert get_platform("definitely_missing_platform_xyz", "template") is None
    assert "Unable to import component template.definitely_missing_platform_xyz" in (
        caplog.text
    )
    assert not [r for r in caplog.records if r.levelno >= logging.ERROR]


def test_lookup_module_missing_dependency_is_logged_as_error(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A component that exists but imports a missing package reports that
    package as an error, instead of looking like a missing component."""
    comp = tmp_path / "depfailcomp"
    comp.mkdir()
    (comp / "__init__.py").write_text("import definitely_missing_package_xyz\n")
    saved = list(sys.meta_path)
    try:
        install_meta_finder(tmp_path)
        with caplog.at_level(logging.INFO, logger="esphome.loader"):
            assert get_component("depfailcomp") is None
    finally:
        sys.meta_path[:] = saved
        for name in [
            m for m in sys.modules if m.startswith("esphome.components.depfailcomp")
        ]:
            del sys.modules[name]
    errors = [r for r in caplog.records if r.levelno >= logging.ERROR]
    assert len(errors) == 1
    assert errors[0].getMessage() == "Unable to import component depfailcomp:"
    assert errors[0].exc_info is not None
    assert errors[0].exc_info[1].name == "definitely_missing_package_xyz"


def test_lookup_module_missing_module_raises_when_requested() -> None:
    """With ``exception=True`` the ImportError propagates."""
    with pytest.raises(ImportError):
        get_component("definitely_missing_component_xyz", exception=True)


def test_lookup_module_other_import_error_is_logged(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """An ImportError that is not "No module named" is logged as an exception."""
    with (
        patch(
            "esphome.loader.importlib.import_module", side_effect=ImportError("boom")
        ),
        caplog.at_level(logging.ERROR, logger="esphome.loader"),
    ):
        assert get_component("importfailcomp") is None
        with pytest.raises(ImportError, match="boom"):
            get_component("importfailcomp", exception=True)
    assert "Unable to import component importfailcomp:" in caplog.text


def test_lookup_module_generic_exception_is_logged(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A non-import error while loading a component is logged and swallowed."""
    with (
        patch(
            "esphome.loader.importlib.import_module", side_effect=RuntimeError("bad")
        ),
        caplog.at_level(logging.ERROR, logger="esphome.loader"),
    ):
        assert get_component("crashingcomp") is None
        with pytest.raises(RuntimeError, match="bad"):
            get_component("crashingcomp", exception=True)
    assert "Unable to load component crashingcomp:" in caplog.text


def test_lookup_module_alias_to_missing_canonical_returns_none() -> None:
    """An alias whose canonical component cannot load yields ``None``, uncached."""
    meta = {"legacyzz": AliasMeta(canonical="missingcanonicalzz", removal_version=None)}
    with patch("esphome.loader.get_alias_metadata", return_value=meta):
        assert get_component("legacyzz") is None
    assert "legacyzz" not in _COMPONENT_CACHE


def test_build_alias_map_skips_dirs_without_init(tmp_path: Path) -> None:
    """Directories lacking an ``__init__.py`` are not components."""
    (tmp_path / "not_a_package").mkdir()
    _write_component(tmp_path, "real", "ALIASES = ['old']\n")
    with patch("esphome.loader.CORE_COMPONENTS_PATH", tmp_path):
        alias_map, _ = _build_alias_map()
    assert alias_map == {"old": "real"}


def test_build_alias_map_rejects_alias_shadowing_component(tmp_path: Path) -> None:
    """An alias may not name a component package that still exists."""
    from esphome.core import EsphomeError

    _write_component(tmp_path, "newcomp", "ALIASES = ['oldcomp']\n")
    _write_component(tmp_path, "oldcomp", "")
    with (
        patch("esphome.loader.CORE_COMPONENTS_PATH", tmp_path),
        pytest.raises(EsphomeError, match="shadows an existing component"),
    ):
        _build_alias_map()


def test_read_aliases_handles_unreadable_file(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A file that cannot be read is skipped with a warning."""
    missing = tmp_path / "__init__.py"
    with caplog.at_level(logging.WARNING, logger="esphome.loader"):
        assert _read_aliases(missing, ast) == ([], None)
    assert "Could not read" in caplog.text


def test_read_aliases_ignores_non_name_targets(tmp_path: Path) -> None:
    """Attribute or subscript assignment targets are skipped."""
    init = tmp_path / "__init__.py"
    init.write_text("obj.ALIASES = ['x']\nd['ALIASES'] = ['y']\nALIASES = ['z']\n")
    assert _read_aliases(init, ast) == (["z"], None)


def test_alias_finder_returns_none_for_missing_canonical() -> None:
    """If the canonical module does not exist, defer to normal import errors."""
    meta = {"legacyzz": AliasMeta(canonical="missingcanonicalzz", removal_version=None)}
    with patch("esphome.loader.get_alias_metadata", return_value=meta):
        assert _AliasFinder().find_spec("esphome.components.legacyzz", None) is None


def test_alias_finder_reraises_unrelated_missing_module() -> None:
    """A missing dependency inside the canonical module is not masked."""
    meta = {"legacyzz": AliasMeta(canonical="brokencanon", removal_version=None)}
    err = ModuleNotFoundError("No module named 'dep'", name="dep")
    with (
        patch("esphome.loader.get_alias_metadata", return_value=meta),
        patch("esphome.loader.importlib.import_module", side_effect=err),
        pytest.raises(ModuleNotFoundError, match="dep"),
    ):
        _AliasFinder().find_spec("esphome.components.legacyzz", None)


def test_install_alias_finder_is_idempotent() -> None:
    """Re-running the installer leaves exactly one finder in place."""
    before = [f for f in sys.meta_path if isinstance(f, _AliasFinder)]
    assert len(before) == 1
    _install_alias_finder()
    after = [f for f in sys.meta_path if isinstance(f, _AliasFinder)]
    assert after == before


def test_install_alias_finder_adds_when_absent() -> None:
    """With no finder registered, one is appended."""
    saved = list(sys.meta_path)
    try:
        sys.meta_path[:] = [f for f in saved if not isinstance(f, _AliasFinder)]
        _install_alias_finder()
        assert sum(isinstance(f, _AliasFinder) for f in sys.meta_path) == 1
    finally:
        sys.meta_path[:] = saved


def test_alias_loader_returns_canonical_module() -> None:
    """The loader hands back the resolved module and executes nothing."""
    module = ModuleType("canon")
    loader = _AliasLoader(module)
    assert loader.create_module(MagicMock()) is module
    assert loader.exec_module(module) is None
