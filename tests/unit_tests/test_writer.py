"""Test writer module functionality."""

from collections.abc import Callable
from contextlib import contextmanager
from dataclasses import dataclass
from datetime import datetime
import json
import logging
import os
from pathlib import Path
import re
import stat
import subprocess
from typing import Any
from unittest.mock import MagicMock, patch

import pytest

from esphome import word_only_features
from esphome.build_helpers.tools_cache import TOOLS_CACHE_SPECS
from esphome.const import (
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import DocumentLocation, EsphomeError, line_directive
from esphome.cpp_generator import LambdaExpression
from esphome.helpers import indent
from esphome.storage_json import StorageJSON
from esphome.writer import (
    CPP_AUTO_GENERATE_BEGIN,
    CPP_AUTO_GENERATE_END,
    CPP_INCLUDE_BEGIN,
    CPP_INCLUDE_END,
    GITIGNORE_CONTENT,
    check_build_tree_not_tracked,
    clean_all,
    clean_build,
    clean_cmake_cache,
    copy_src_tree,
    generate_build_info_data_cpp,
    generate_build_info_data_h,
    get_build_info,
    storage_should_clean,
    storage_should_update_cmake_cache,
    update_storage_json,
    write_cpp,
    write_gitignore,
)


@pytest.fixture(autouse=True)
def _isolate_platformio_paths(tmp_path_factory: pytest.TempPathFactory) -> Any:
    """Sandbox PlatformIO path lookups so tests never touch ~/.platformio.

    `clean_all` and `clean_build` both query ProjectConfig for paths like
    `cache_dir` and `core_dir` and `rmtree` anything that exists. By
    default `core_dir` resolves to ~/.platformio, which is global state
    shared across pytest-xdist workers — multiple workers can each pass
    `is_dir()` and then race inside `shutil.rmtree`, producing
    FileNotFoundError flakes (and trashing developers' local PIO state
    when the suite is run outside CI).

    14 of the 18 `clean_*` tests in this file invoke `clean_all` /
    `clean_build` without installing their own ProjectConfig mock, so
    making the fixture autouse is simpler than tagging each test
    individually.

    Patch ProjectConfig.get_instance to point every PIO dir at a unique
    tmp directory that doesn't actually exist on disk — `is_dir()`
    returns False, so the rmtree loop is skipped entirely. Tests that
    want to verify the PIO-cleanup branch (e.g. test_clean_all,
    test_clean_all_partial_exists) install their own inner patch which
    stacks on top of this one and wins for the duration of their block.

    Also pin every ``TOOLS_CACHE_SPECS`` env override to a nonexistent tmp
    dir, and patch ``platformdirs.user_cache_dir``, for the same reason: ``clean_all`` removes the machine-global toolchain installs
    and their default cache root, which otherwise resolve to the real
    ``~/.cache/esphome``.
    """
    pio_root = tmp_path_factory.mktemp("isolated_pio") / "nonexistent"
    cache_root = tmp_path_factory.mktemp("isolated_cache") / "nonexistent"
    mock_cfg = MagicMock()
    mock_cfg.get.side_effect = lambda section, option: (
        str(pio_root / option) if section == "platformio" else ""
    )
    with (
        patch(
            "platformio.project.config.ProjectConfig.get_instance",
            return_value=mock_cfg,
        ),
        patch.dict(
            "os.environ",
            {
                # Derived from the registry so a new backend's cache can
                # never drift out of the sandbox and hit a real toolchain
                env_var: str(
                    tmp_path_factory.mktemp(f"isolated_{subdir}") / "nonexistent"
                )
                for env_var, subdir in TOOLS_CACHE_SPECS
            },
        ),
        patch("platformdirs.user_cache_dir", return_value=str(cache_root)),
    ):
        yield


@pytest.fixture
def mock_copy_src_tree():
    """Mock copy_src_tree to avoid side effects during tests."""
    with patch("esphome.writer.copy_src_tree"):
        yield


@pytest.fixture
def create_storage() -> Callable[..., StorageJSON]:
    """Factory fixture to create StorageJSON instances."""

    def _create(
        loaded_integrations: list[str] | None = None, **kwargs: Any
    ) -> StorageJSON:
        return StorageJSON(
            storage_version=kwargs.get("storage_version", 1),
            name=kwargs.get("name", "test"),
            friendly_name=kwargs.get("friendly_name", "Test Device"),
            comment=kwargs.get("comment"),
            esphome_version=kwargs.get("esphome_version", "2025.1.0"),
            src_version=kwargs.get("src_version", 1),
            address=kwargs.get("address", "test.local"),
            web_port=kwargs.get("web_port", 80),
            target_platform=kwargs.get("target_platform", "ESP32"),
            build_path=kwargs.get("build_path", "/build"),
            firmware_bin_path=kwargs.get("firmware_bin_path", "/firmware.bin"),
            loaded_integrations=set(loaded_integrations or []),
            loaded_platforms=kwargs.get("loaded_platforms", set()),
            no_mdns=kwargs.get("no_mdns", False),
            framework=kwargs.get("framework", "arduino"),
            core_platform=kwargs.get("core_platform", "esp32"),
            toolchain=kwargs.get("toolchain", "platformio"),
            framework_version=kwargs.get("framework_version"),
        )

    return _create


def test_storage_should_clean_when_old_is_none(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when old storage is None."""
    new = create_storage(loaded_integrations=["api", "wifi"])
    assert storage_should_clean(None, new) is True


def test_storage_should_clean_when_src_version_changes(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when src_version changes."""
    old = create_storage(loaded_integrations=["api", "wifi"], src_version=1)
    new = create_storage(loaded_integrations=["api", "wifi"], src_version=2)
    assert storage_should_clean(old, new) is True


def test_storage_should_clean_when_build_path_changes(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when build_path changes."""
    old = create_storage(loaded_integrations=["api", "wifi"], build_path="/build1")
    new = create_storage(loaded_integrations=["api", "wifi"], build_path="/build2")
    assert storage_should_clean(old, new) is True


def test_storage_should_clean_when_toolchain_changes(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when the build toolchain changes.

    Switching between the PlatformIO and native ESP-IDF toolchains produces
    incompatible build trees (and toolchain-specific idedata), so the build
    must be wiped.
    """
    old = create_storage(loaded_integrations=["api", "wifi"], toolchain="platformio")
    new = create_storage(loaded_integrations=["api", "wifi"], toolchain="esp-idf")
    assert storage_should_clean(old, new) is True


def test_storage_should_clean_when_framework_changes(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when the framework changes.

    Switching between arduino and esp-idf produces incompatible build trees
    even on the same toolchain, so the build must be wiped.
    """
    old = create_storage(loaded_integrations=["api", "wifi"], framework="arduino")
    new = create_storage(loaded_integrations=["api", "wifi"], framework="esp-idf")
    assert storage_should_clean(old, new) is True


def test_storage_should_clean_when_framework_version_changes(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when the framework version changes.

    A different framework/ESP-IDF version compiles against a different SDK, so
    the stale build tree must be wiped.
    """
    old = create_storage(loaded_integrations=["api", "wifi"], framework_version="5.3.1")
    new = create_storage(loaded_integrations=["api", "wifi"], framework_version="5.4.0")
    assert storage_should_clean(old, new) is True


def test_storage_should_clean_when_component_removed(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when a component is removed."""
    old = create_storage(
        loaded_integrations=["api", "wifi", "bluetooth_proxy", "esp32_ble_tracker"]
    )
    new = create_storage(loaded_integrations=["api", "wifi", "esp32_ble_tracker"])
    assert storage_should_clean(old, new) is True


def test_storage_should_clean_when_multiple_components_removed(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is triggered when multiple components are removed."""
    old = create_storage(
        loaded_integrations=["api", "wifi", "ota", "web_server", "logger"]
    )
    new = create_storage(loaded_integrations=["api", "wifi", "logger"])
    assert storage_should_clean(old, new) is True


def test_storage_should_not_clean_when_nothing_changes(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is not triggered when nothing changes."""
    old = create_storage(loaded_integrations=["api", "wifi", "logger"])
    new = create_storage(loaded_integrations=["api", "wifi", "logger"])
    assert storage_should_clean(old, new) is False


def test_storage_should_not_clean_when_component_added(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is not triggered when a component is only added."""
    old = create_storage(loaded_integrations=["api", "wifi"])
    new = create_storage(loaded_integrations=["api", "wifi", "ota"])
    assert storage_should_clean(old, new) is False


def test_storage_should_not_clean_when_other_fields_change(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test that clean is not triggered when non-relevant fields change."""
    old = create_storage(
        loaded_integrations=["api", "wifi"],
        friendly_name="Old Name",
        esphome_version="2024.12.0",
    )
    new = create_storage(
        loaded_integrations=["api", "wifi"],
        friendly_name="New Name",
        esphome_version="2025.1.0",
    )
    assert storage_should_clean(old, new) is False


def test_storage_edge_case_empty_integrations(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test edge case when old has integrations but new has none."""
    old = create_storage(loaded_integrations=["api", "wifi"])
    new = create_storage(loaded_integrations=[])
    assert storage_should_clean(old, new) is True


def test_storage_edge_case_from_empty_integrations(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test edge case when old has no integrations but new has some."""
    old = create_storage(loaded_integrations=[])
    new = create_storage(loaded_integrations=["api", "wifi"])
    assert storage_should_clean(old, new) is False


# Tests for storage_should_update_cmake_cache


@pytest.mark.parametrize("framework", ["arduino", "esp-idf"])
def test_storage_should_update_cmake_cache_when_integration_added_esp32(
    create_storage: Callable[..., StorageJSON],
    framework: str,
) -> None:
    """Test cmake cache update triggered when integration added on ESP32."""
    old = create_storage(
        loaded_integrations=["api", "wifi"],
        core_platform=PLATFORM_ESP32,
        framework=framework,
    )
    new = create_storage(
        loaded_integrations=["api", "wifi", "restart"],
        core_platform=PLATFORM_ESP32,
        framework=framework,
    )
    assert storage_should_update_cmake_cache(old, new) is True


def test_storage_should_update_cmake_cache_when_platform_changed_esp32(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test cmake cache update triggered when platforms change on ESP32."""
    old = create_storage(
        loaded_integrations=["api", "wifi"],
        loaded_platforms={"sensor"},
        core_platform=PLATFORM_ESP32,
        framework="arduino",
    )
    new = create_storage(
        loaded_integrations=["api", "wifi"],
        loaded_platforms={"sensor", "binary_sensor"},
        core_platform=PLATFORM_ESP32,
        framework="arduino",
    )
    assert storage_should_update_cmake_cache(old, new) is True


def test_storage_should_not_update_cmake_cache_when_nothing_changes(
    create_storage: Callable[..., StorageJSON],
) -> None:
    """Test cmake cache not updated when nothing changes."""
    old = create_storage(
        loaded_integrations=["api", "wifi"],
        core_platform=PLATFORM_ESP32,
        framework="arduino",
    )
    new = create_storage(
        loaded_integrations=["api", "wifi"],
        core_platform=PLATFORM_ESP32,
        framework="arduino",
    )
    assert storage_should_update_cmake_cache(old, new) is False


@pytest.mark.parametrize(
    "core_platform",
    [PLATFORM_ESP8266, PLATFORM_RP2, PLATFORM_BK72XX, PLATFORM_RTL87XX],
)
def test_storage_should_not_update_cmake_cache_for_non_esp32(
    create_storage: Callable[..., StorageJSON],
    core_platform: str,
) -> None:
    """Test cmake cache not updated for non-ESP32 platforms."""
    old = create_storage(
        loaded_integrations=["api", "wifi"],
        core_platform=core_platform,
        framework="arduino",
    )
    new = create_storage(
        loaded_integrations=["api", "wifi", "restart"],
        core_platform=core_platform,
        framework="arduino",
    )
    assert storage_should_update_cmake_cache(old, new) is False


@patch("esphome.writer.clean_build")
@patch("esphome.writer.StorageJSON")
@patch("esphome.writer.storage_path")
@patch("esphome.writer.CORE")
def test_update_storage_json_logging_when_old_is_none(
    mock_core: MagicMock,
    mock_storage_path: MagicMock,
    mock_storage_json_class: MagicMock,
    mock_clean_build: MagicMock,
    create_storage: Callable[..., StorageJSON],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test that update_storage_json doesn't crash when old storage is None.

    This is a regression test for the AttributeError that occurred when
    old was None and we tried to access old.loaded_integrations.
    """
    # Setup mocks
    mock_storage_path.return_value = "/test/path"
    mock_storage_json_class.load.return_value = None  # Old storage is None

    new_storage = create_storage(loaded_integrations=["api", "wifi"])
    new_storage.save = MagicMock()  # Mock the save method
    mock_storage_json_class.from_esphome_core.return_value = new_storage

    # Call the function - should not raise AttributeError
    with caplog.at_level("INFO"):
        update_storage_json()

    # Verify clean_build was called with a full wipe (runs before src is written)
    mock_clean_build.assert_called_once_with(clear_pio_cache=False, full=True)

    # Verify the correct log message was used (not the component removal message)
    assert "Core config or version changed, cleaning build files..." in caplog.text
    assert "Components removed" not in caplog.text

    # Verify save was called
    new_storage.save.assert_called_once_with("/test/path")


@patch("esphome.writer.clean_build")
@patch("esphome.writer.StorageJSON")
@patch("esphome.writer.storage_path")
@patch("esphome.writer.CORE")
def test_update_storage_json_logging_components_removed(
    mock_core: MagicMock,
    mock_storage_path: MagicMock,
    mock_storage_json_class: MagicMock,
    mock_clean_build: MagicMock,
    create_storage: Callable[..., StorageJSON],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test that update_storage_json logs removed components correctly."""
    # Setup mocks
    mock_storage_path.return_value = "/test/path"

    old_storage = create_storage(loaded_integrations=["api", "wifi", "bluetooth_proxy"])
    new_storage = create_storage(loaded_integrations=["api", "wifi"])
    new_storage.save = MagicMock()  # Mock the save method

    mock_storage_json_class.load.return_value = old_storage
    mock_storage_json_class.from_esphome_core.return_value = new_storage

    # Call the function
    with caplog.at_level("INFO"):
        update_storage_json()

    # Verify clean_build was called
    mock_clean_build.assert_called_once()

    # Verify the correct log message was used with component names
    assert (
        "Components removed (bluetooth_proxy), cleaning build files..." in caplog.text
    )
    assert "Core config or version changed" not in caplog.text

    # Verify save was called
    new_storage.save.assert_called_once_with("/test/path")


def _mock_cmake_cache_paths(mock_core: MagicMock, tmp_path: Path) -> None:
    """Wire relative_pioenvs_path/relative_build_path to tmp_path subtrees."""
    mock_core.name = "test_device"
    mock_core.relative_pioenvs_path.side_effect = (tmp_path / ".pioenvs").joinpath
    mock_core.relative_build_path.side_effect = tmp_path.joinpath


@patch("esphome.writer.CORE")
def test_clean_cmake_cache_platformio(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_cmake_cache removes the PlatformIO CMakeCache.txt."""
    _mock_cmake_cache_paths(mock_core, tmp_path)
    cmake_cache_file = tmp_path / ".pioenvs" / "test_device" / "CMakeCache.txt"
    cmake_cache_file.parent.mkdir(parents=True)
    cmake_cache_file.write_text("# CMake cache file")

    with caplog.at_level("INFO"):
        clean_cmake_cache()

    assert not cmake_cache_file.exists()
    assert "Deleting" in caplog.text
    assert "CMakeCache.txt" in caplog.text


@patch("esphome.writer.CORE")
def test_clean_cmake_cache_esp_idf(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_cmake_cache removes the native ESP-IDF build/CMakeCache.txt."""
    _mock_cmake_cache_paths(mock_core, tmp_path)
    cmake_cache_file = tmp_path / "build" / "CMakeCache.txt"
    cmake_cache_file.parent.mkdir(parents=True)
    cmake_cache_file.write_text("# CMake cache file")

    with caplog.at_level("INFO"):
        clean_cmake_cache()

    assert not cmake_cache_file.exists()
    assert str(cmake_cache_file) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_cmake_cache_no_cmake_file(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test clean_cmake_cache when no CMakeCache.txt exists -- should not crash."""
    _mock_cmake_cache_paths(mock_core, tmp_path)

    clean_cmake_cache()


@patch("esphome.writer.CORE")
def test_clean_build(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_build removes all build artifacts."""
    # Create directory structure and files
    pioenvs_dir = tmp_path / ".pioenvs"
    pioenvs_dir.mkdir()
    (pioenvs_dir / "test_file.o").write_text("object file")

    piolibdeps_dir = tmp_path / ".piolibdeps"
    piolibdeps_dir.mkdir()
    (piolibdeps_dir / "library").mkdir()

    dependencies_lock = tmp_path / "dependencies.lock"
    dependencies_lock.write_text("lock file")

    # idedata caches live under the data dir, not the build path; the
    # .arduino.json variant is the native esp8266 toolchain's.
    idedata_cache = tmp_path / "idedata" / "test.json"
    idedata_cache.parent.mkdir()
    idedata_cache.write_text("{}")
    arduino_idedata_cache = tmp_path / "idedata" / "test.arduino.json"
    arduino_idedata_cache.write_text("{}")

    # Native ESP-IDF toolchain artifacts.
    idf_build_dir = tmp_path / "build"
    idf_build_dir.mkdir()
    (idf_build_dir / "CMakeCache.txt").write_text("cache")
    managed_components_dir = tmp_path / "managed_components"
    managed_components_dir.mkdir()
    (managed_components_dir / "espressif__arduino-esp32").mkdir()

    # Converted-PIO-library cache (native ESP-IDF), under the data dir.
    pio_components_dir = tmp_path / "pio_components"
    pio_components_dir.mkdir()
    (pio_components_dir / "abc12345").mkdir()

    # Create PlatformIO cache directory
    platformio_cache_dir = tmp_path / ".platformio" / ".cache"
    platformio_cache_dir.mkdir(parents=True)
    (platformio_cache_dir / "downloads").mkdir()
    (platformio_cache_dir / "http").mkdir()
    (platformio_cache_dir / "tmp").mkdir()
    (platformio_cache_dir / "downloads" / "package.tar.gz").write_text("package")

    # Setup mocks
    mock_core.relative_pioenvs_path.return_value = pioenvs_dir
    mock_core.relative_piolibdeps_path.return_value = piolibdeps_dir
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.name = "test"
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    # Verify all exist before
    assert pioenvs_dir.exists()
    assert piolibdeps_dir.exists()
    assert dependencies_lock.exists()
    assert idedata_cache.exists()
    assert idf_build_dir.exists()
    assert managed_components_dir.exists()
    assert pio_components_dir.exists()
    assert platformio_cache_dir.exists()

    # Mock PlatformIO's ProjectConfig cache_dir
    with patch(
        "platformio.project.config.ProjectConfig.get_instance"
    ) as mock_get_instance:
        mock_config = MagicMock()
        mock_get_instance.return_value = mock_config
        mock_config.get.side_effect = lambda section, option: (
            str(platformio_cache_dir)
            if (section, option) == ("platformio", "cache_dir")
            else ""
        )

        # Call the function
        with caplog.at_level("INFO"):
            clean_build()

    # Verify all were removed
    assert not pioenvs_dir.exists()
    assert not piolibdeps_dir.exists()
    assert not dependencies_lock.exists()
    assert not idedata_cache.exists()
    assert not arduino_idedata_cache.exists()
    assert not idf_build_dir.exists()
    assert not managed_components_dir.exists()
    assert not pio_components_dir.exists()
    assert not platformio_cache_dir.exists()

    # Verify logging
    assert "Deleting" in caplog.text
    assert ".pioenvs" in caplog.text
    assert ".piolibdeps" in caplog.text
    assert "dependencies.lock" in caplog.text
    assert str(idedata_cache) in caplog.text
    assert str(idf_build_dir) in caplog.text
    assert str(managed_components_dir) in caplog.text
    assert "PlatformIO cache" in caplog.text


@patch("esphome.writer.CORE")
def test_clean_build_full_wipes_build_dir(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """full=True wipes the whole build dir (incl. src/) but keeps siblings."""
    build_dir = tmp_path / "build" / "test"
    (build_dir / "src").mkdir(parents=True)
    (build_dir / "src" / "main.cpp").write_text("// generated")
    (build_dir / "platformio.ini").write_text("[platformio]")
    (build_dir / ".pioenvs").mkdir()

    idedata_cache = tmp_path / "idedata" / "test.json"
    idedata_cache.parent.mkdir()
    idedata_cache.write_text("{}")

    # A sibling of the build dir (under the data dir) must survive.
    survivor = tmp_path / "keep_me.txt"
    survivor.write_text("keep")

    # build_path may be a str (e.g. set from config); clean_build must coerce.
    mock_core.build_path = str(build_dir)
    mock_core.name = "test"
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    with caplog.at_level("INFO"):
        clean_build(clear_pio_cache=False, full=True)

    assert not build_dir.exists()
    assert not idedata_cache.exists()
    assert survivor.exists()
    assert str(build_dir) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_build_partial_exists(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_build when only some paths exist."""
    # Create only pioenvs directory
    pioenvs_dir = tmp_path / ".pioenvs"
    pioenvs_dir.mkdir()
    (pioenvs_dir / "test_file.o").write_text("object file")

    piolibdeps_dir = tmp_path / ".piolibdeps"
    dependencies_lock = tmp_path / "dependencies.lock"

    # Setup mocks
    mock_core.relative_pioenvs_path.return_value = pioenvs_dir
    mock_core.relative_piolibdeps_path.return_value = piolibdeps_dir
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    # Verify only pioenvs exists
    assert pioenvs_dir.exists()
    assert not piolibdeps_dir.exists()
    assert not dependencies_lock.exists()

    # Call the function
    with caplog.at_level("INFO"):
        clean_build()

    # Verify only existing path was removed
    assert not pioenvs_dir.exists()
    assert not piolibdeps_dir.exists()
    assert not dependencies_lock.exists()

    # Verify logging - only pioenvs should be logged
    assert "Deleting" in caplog.text
    assert ".pioenvs" in caplog.text
    assert ".piolibdeps" not in caplog.text
    assert "dependencies.lock" not in caplog.text


@patch("esphome.writer.CORE")
def test_clean_build_partial_removes_pch_artifacts(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """The PlatformIO pch sidecars live at the project root and must go in
    a partial clean, like the native backend's under .pioenvs."""
    from esphome.build_helpers.pch import (
        PCH_ARTIFACT_DIRS as dirs,
        PCH_ARTIFACT_NAMES as names,
    )

    assert "esphome_pch.h.gch" in names
    for name in names:
        (tmp_path / name).write_text("x")
    for name in dirs:
        (tmp_path / name).mkdir()
        (tmp_path / name / "cc1plus").write_text("x")
    mock_core.relative_pioenvs_path.return_value = tmp_path / ".pioenvs"
    mock_core.relative_piolibdeps_path.return_value = tmp_path / ".piolibdeps"
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    clean_build()

    for name in (*names, *dirs):
        assert not (tmp_path / name).exists()


@patch("esphome.writer.CORE")
def test_clean_build_nothing_exists(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test clean_build when no build artifacts exist."""
    # Setup paths that don't exist
    pioenvs_dir = tmp_path / ".pioenvs"
    piolibdeps_dir = tmp_path / ".piolibdeps"
    dependencies_lock = tmp_path / "dependencies.lock"

    # Setup mocks
    mock_core.relative_pioenvs_path.return_value = pioenvs_dir
    mock_core.relative_piolibdeps_path.return_value = piolibdeps_dir
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    # Verify nothing exists
    assert not pioenvs_dir.exists()
    assert not piolibdeps_dir.exists()
    assert not dependencies_lock.exists()

    # Call the function - should not crash
    clean_build()

    # Verify nothing was created
    assert not pioenvs_dir.exists()
    assert not piolibdeps_dir.exists()
    assert not dependencies_lock.exists()


@patch("esphome.writer.CORE")
def test_clean_build_platformio_not_available(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_build when PlatformIO is not available."""
    # Create directory structure and files
    pioenvs_dir = tmp_path / ".pioenvs"
    pioenvs_dir.mkdir()

    piolibdeps_dir = tmp_path / ".piolibdeps"
    piolibdeps_dir.mkdir()

    dependencies_lock = tmp_path / "dependencies.lock"
    dependencies_lock.write_text("lock file")

    # Setup mocks
    mock_core.relative_pioenvs_path.return_value = pioenvs_dir
    mock_core.relative_piolibdeps_path.return_value = piolibdeps_dir
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    # Verify all exist before
    assert pioenvs_dir.exists()
    assert piolibdeps_dir.exists()
    assert dependencies_lock.exists()

    # Mock import error for platformio
    with (
        patch.dict("sys.modules", {"platformio.project.config": None}),
        caplog.at_level("INFO"),
    ):
        # Call the function
        clean_build()

    # Verify standard paths were removed but no cache cleaning attempted
    assert not pioenvs_dir.exists()
    assert not piolibdeps_dir.exists()
    assert not dependencies_lock.exists()

    # Verify no cache logging
    assert "PlatformIO cache" not in caplog.text


@patch("esphome.writer.CORE")
def test_clean_build_empty_cache_dir(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_build when get_project_cache_dir returns empty/whitespace."""
    # Create directory structure and files
    pioenvs_dir = tmp_path / ".pioenvs"
    pioenvs_dir.mkdir()

    # Setup mocks
    mock_core.relative_pioenvs_path.return_value = pioenvs_dir
    mock_core.relative_piolibdeps_path.return_value = tmp_path / ".piolibdeps"
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    # Verify pioenvs exists before
    assert pioenvs_dir.exists()

    # Mock PlatformIO's ProjectConfig cache_dir to return whitespace
    with patch(
        "platformio.project.config.ProjectConfig.get_instance"
    ) as mock_get_instance:
        mock_config = MagicMock()
        mock_get_instance.return_value = mock_config
        mock_config.get.side_effect = lambda section, option: (
            "   "  # Whitespace only
            if (section, option) == ("platformio", "cache_dir")
            else ""
        )

        # Call the function
        with caplog.at_level("INFO"):
            clean_build()

    # Verify pioenvs was removed
    assert not pioenvs_dir.exists()

    # Verify no cache cleaning was attempted due to empty string
    assert "PlatformIO cache" not in caplog.text


@patch("esphome.writer.CORE")
def test_write_gitignore_creates_new_file(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test write_gitignore creates a new .gitignore file when it doesn't exist."""
    gitignore_path = tmp_path / ".gitignore"

    # Setup mocks
    mock_core.relative_config_path.return_value = gitignore_path

    # Verify file doesn't exist
    assert not gitignore_path.exists()

    # Call the function
    write_gitignore()

    # Verify file was created with correct content
    assert gitignore_path.exists()
    assert gitignore_path.read_text() == GITIGNORE_CONTENT


@patch("esphome.writer.CORE")
def test_write_gitignore_skips_existing_file(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test write_gitignore doesn't overwrite existing .gitignore file."""
    gitignore_path = tmp_path / ".gitignore"
    existing_content = "# Custom gitignore\n/custom_dir/\n"
    gitignore_path.write_text(existing_content)

    # Setup mocks
    mock_core.relative_config_path.return_value = gitignore_path

    # Verify file exists with custom content
    assert gitignore_path.exists()
    assert gitignore_path.read_text() == existing_content

    # Call the function
    write_gitignore()

    # Verify file was not modified
    assert gitignore_path.exists()
    assert gitignore_path.read_text() == existing_content


@patch("esphome.writer.subprocess.run")
def test_check_build_tree_not_tracked_silent_in_ci(
    mock_run: MagicMock,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """CI builds fixture configs, not a user's repo -- skip the git spawn entirely."""
    monkeypatch.setenv("CI", "true")

    check_build_tree_not_tracked()

    mock_run.assert_not_called()


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_warns_when_tracked(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test check_build_tree_not_tracked warns when the build dir is tracked by git."""
    monkeypatch.delenv("CI", raising=False)
    data_dir = tmp_path / ".esphome"
    mock_core.config_dir = tmp_path
    mock_core.data_dir = data_dir
    mock_run.return_value = MagicMock(
        returncode=0,
        stdout=b".esphome/build/node/main.cpp\0.esphome/node.json\0",
        stderr=b"",
    )

    with (
        patch.dict(os.environ, {"GIT_DIR": "/somewhere/else/.git"}),
        caplog.at_level("WARNING"),
    ):
        check_build_tree_not_tracked()

    assert "is tracked by git" in caplog.text
    assert "2 files" in caplog.text
    assert "secrets" in caplog.text
    assert ".gitkeep" in caplog.text
    # The remediation command must use the absolute path so it also works
    # when pasted from the repository root of a nested config layout.
    assert f"git rm -r --cached {data_dir}" in caplog.text

    mock_run.assert_called_once()
    args, kwargs = mock_run.call_args
    assert args[0] == ["git", "ls-files", "-z", "--", ".esphome"]
    assert kwargs["cwd"] == tmp_path
    assert kwargs["capture_output"] is True
    assert kwargs["check"] is False
    assert kwargs["timeout"] == 5
    # Repo-scoping env vars must be stripped so a hook/CI wrapper can't
    # redirect this read-only query to a different repository.
    assert "GIT_DIR" not in kwargs["env"]


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_when_gitkeep_present(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test check_build_tree_not_tracked is skipped when .gitkeep opts in."""
    monkeypatch.delenv("CI", raising=False)
    data_dir = tmp_path / ".esphome"
    data_dir.mkdir()
    (data_dir / ".gitkeep").touch()
    mock_core.config_dir = tmp_path
    mock_core.data_dir = data_dir

    with caplog.at_level("WARNING"):
        check_build_tree_not_tracked()

    mock_run.assert_not_called()
    assert "tracked by git" not in caplog.text


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_when_untracked(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test check_build_tree_not_tracked stays silent when nothing is tracked."""
    monkeypatch.delenv("CI", raising=False)
    mock_core.config_dir = tmp_path
    mock_core.data_dir = tmp_path / ".esphome"
    mock_run.return_value = MagicMock(returncode=0, stdout=b"", stderr=b"")

    with caplog.at_level("WARNING"):
        check_build_tree_not_tracked()

    assert "tracked by git" not in caplog.text


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_outside_git_repo(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test check_build_tree_not_tracked stays silent when not inside a git repo."""
    monkeypatch.delenv("CI", raising=False)
    mock_core.config_dir = tmp_path
    mock_core.data_dir = tmp_path / ".esphome"
    mock_run.return_value = MagicMock(
        returncode=128, stdout=b"", stderr=b"fatal: not a git repository\n"
    )

    with caplog.at_level("WARNING"):
        check_build_tree_not_tracked()

    assert "tracked by git" not in caplog.text


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_on_failure_without_stderr(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """A non-zero exit with no stderr must not raise trying to log the reason."""
    monkeypatch.delenv("CI", raising=False)
    mock_core.config_dir = tmp_path
    mock_core.data_dir = tmp_path / ".esphome"
    mock_run.return_value = MagicMock(returncode=1, stdout=b"", stderr=b"")

    with caplog.at_level("WARNING"):
        check_build_tree_not_tracked()

    assert "tracked by git" not in caplog.text


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_when_git_missing(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test check_build_tree_not_tracked stays silent when git isn't installed."""
    monkeypatch.delenv("CI", raising=False)
    mock_core.config_dir = tmp_path
    mock_core.data_dir = tmp_path / ".esphome"
    mock_run.side_effect = FileNotFoundError()

    with caplog.at_level("DEBUG"):
        check_build_tree_not_tracked()

    assert caplog.text == ""


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_on_other_os_error(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """A non-executable git on PATH (PermissionError) must not abort the build."""
    monkeypatch.delenv("CI", raising=False)
    mock_core.config_dir = tmp_path
    mock_core.data_dir = tmp_path / ".esphome"
    mock_run.side_effect = PermissionError("git is not executable")

    with caplog.at_level("DEBUG"):
        check_build_tree_not_tracked()

    assert not [r for r in caplog.records if r.levelno >= logging.WARNING]
    assert "Could not check whether" in caplog.text


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_on_timeout(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """A hung git process must not block the build indefinitely."""
    monkeypatch.delenv("CI", raising=False)
    mock_core.config_dir = tmp_path
    mock_core.data_dir = tmp_path / ".esphome"
    mock_run.side_effect = subprocess.TimeoutExpired(cmd="git", timeout=5)

    with caplog.at_level("DEBUG"):
        check_build_tree_not_tracked()

    assert not [r for r in caplog.records if r.levelno >= logging.WARNING]
    assert "Could not check whether" in caplog.text


@patch("esphome.writer.subprocess.run")
@patch("esphome.writer.CORE")
def test_check_build_tree_not_tracked_silent_when_data_dir_outside_config_dir(
    mock_core: MagicMock,
    mock_run: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test check_build_tree_not_tracked skips the check for an external data dir.

    Covers the Home Assistant add-on (/data) and ESPHOME_DATA_DIR cases, where
    the build directory can't be part of the config's git repository.
    """
    monkeypatch.delenv("CI", raising=False)
    mock_core.config_dir = tmp_path / "config"
    mock_core.data_dir = tmp_path / "data"

    with caplog.at_level("WARNING"):
        check_build_tree_not_tracked()

    mock_run.assert_not_called()
    assert "tracked by git" not in caplog.text


@patch("esphome.writer.write_file_if_changed")  # Mock to capture output
@patch("esphome.writer.copy_src_tree")  # Keep this mock as it's complex
@patch("esphome.writer.CORE")
def test_write_cpp_with_existing_file(
    mock_core: MagicMock,
    mock_copy_src_tree: MagicMock,
    mock_write_file: MagicMock,
    tmp_path: Path,
) -> None:
    """Test write_cpp when main.cpp already exists."""
    # Create a real file with markers
    main_cpp = tmp_path / "main.cpp"
    existing_content = f"""#include "esphome.h"
{CPP_INCLUDE_BEGIN}
// Old includes
{CPP_INCLUDE_END}
void setup() {{
{CPP_AUTO_GENERATE_BEGIN}
// Old code
{CPP_AUTO_GENERATE_END}
}}
void loop() {{}}"""
    main_cpp.write_text(existing_content)

    # Setup mocks
    mock_core.relative_src_path.return_value = main_cpp
    mock_core.cpp_global_section = "// Global section"

    # Call the function
    test_code = "  // New generated code"
    write_cpp(test_code)

    # Verify copy_src_tree was called
    mock_copy_src_tree.assert_called_once()

    # Get the content that would be written
    mock_write_file.assert_called_once()
    written_path, written_content = mock_write_file.call_args[0]

    # Check that markers are preserved and content is updated
    assert CPP_INCLUDE_BEGIN in written_content
    assert CPP_INCLUDE_END in written_content
    assert CPP_AUTO_GENERATE_BEGIN in written_content
    assert CPP_AUTO_GENERATE_END in written_content
    assert test_code in written_content
    assert "// Global section" in written_content


@patch("esphome.writer.write_file_if_changed")  # Mock to capture output
@patch("esphome.writer.copy_src_tree")  # Keep this mock as it's complex
@patch("esphome.writer.CORE")
def test_write_cpp_creates_new_file(
    mock_core: MagicMock,
    mock_copy_src_tree: MagicMock,
    mock_write_file: MagicMock,
    tmp_path: Path,
) -> None:
    """Test write_cpp when main.cpp doesn't exist."""
    # Setup path for new file
    main_cpp = tmp_path / "main.cpp"

    # Setup mocks
    mock_core.relative_src_path.return_value = main_cpp
    mock_core.cpp_global_section = "// Global section"

    # Verify file doesn't exist
    assert not main_cpp.exists()

    # Call the function
    test_code = "  // Generated code"
    write_cpp(test_code)

    # Verify copy_src_tree was called
    mock_copy_src_tree.assert_called_once()

    # Get the content that would be written
    mock_write_file.assert_called_once()
    written_path, written_content = mock_write_file.call_args[0]
    assert written_path == main_cpp

    # Check that all necessary parts are in the new file
    assert '#include "esphome.h"' in written_content
    assert CPP_INCLUDE_BEGIN in written_content
    assert CPP_INCLUDE_END in written_content
    assert CPP_AUTO_GENERATE_BEGIN in written_content
    assert CPP_AUTO_GENERATE_END in written_content
    assert test_code in written_content
    assert "void setup()" in written_content
    assert "void loop()" in written_content
    assert "App.setup();" in written_content
    assert "App.loop();" in written_content


@pytest.mark.usefixtures("mock_copy_src_tree")
@patch("esphome.writer.write_file_if_changed")
@patch("esphome.writer.CORE")
def test_write_cpp_resets_line_after_lambda(
    mock_core: MagicMock,
    mock_write_file: MagicMock,
    tmp_path: Path,
) -> None:
    """The code after a YAML lambda is reported against main.cpp again."""
    main_cpp = tmp_path / "main.cpp"
    mock_core.relative_src_path.return_value = main_cpp
    mock_core.cpp_global_section = ""
    lambda_ = LambdaExpression(
        ("foo();",), (), source=DocumentLocation("test.yaml", 4, 0)
    )

    write_cpp(indent(f"bar({lambda_});\nbaz();") + "\n")

    lines = mock_write_file.call_args[0][1].split("\n")
    closing = lines.index("  });")
    assert lines[closing - 3].strip() == '#line 5 "test.yaml"'
    # The directive names the line after it, which is closing + 1 (1-based)
    assert lines[closing - 1].strip() == line_directive(str(main_cpp), closing + 1)
    assert lines[closing + 1] == "  baz();"


@pytest.mark.usefixtures("mock_copy_src_tree")
@patch("esphome.writer.CORE")
def test_write_cpp_with_missing_end_marker(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test write_cpp raises error when end marker is missing."""
    # Create a file with begin marker but no end marker
    main_cpp = tmp_path / "main.cpp"
    existing_content = f"""#include "esphome.h"
{CPP_AUTO_GENERATE_BEGIN}
// Code without end marker"""
    main_cpp.write_text(existing_content)

    # Setup mocks
    mock_core.relative_src_path.return_value = main_cpp

    # Call should raise an error
    with pytest.raises(EsphomeError, match="Could not find auto generated code end"):
        write_cpp("// New code")


@pytest.mark.usefixtures("mock_copy_src_tree")
@patch("esphome.writer.CORE")
def test_write_cpp_with_duplicate_markers(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test write_cpp raises error when duplicate markers exist."""
    # Create a file with duplicate begin markers
    main_cpp = tmp_path / "main.cpp"
    existing_content = f"""#include "esphome.h"
{CPP_AUTO_GENERATE_BEGIN}
// First section
{CPP_AUTO_GENERATE_END}
{CPP_AUTO_GENERATE_BEGIN}
// Duplicate section
{CPP_AUTO_GENERATE_END}"""
    main_cpp.write_text(existing_content)

    # Setup mocks
    mock_core.relative_src_path.return_value = main_cpp

    # Call should raise an error
    with pytest.raises(EsphomeError, match="Found multiple auto generate code begins"):
        write_cpp("// New code")


@patch("esphome.writer.CORE")
def test_clean_all_with_yaml_file(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all with a .yaml file uses parent directory."""
    # Create config directory with yaml file
    config_dir = tmp_path / "config"
    config_dir.mkdir()
    yaml_file = config_dir / "test.yaml"
    yaml_file.write_text("esphome:\n  name: test\n")

    build_dir = config_dir / ".esphome"
    build_dir.mkdir()
    (build_dir / "dummy.txt").write_text("x")

    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(yaml_file)])

    # Verify .esphome directory still exists but contents cleaned
    assert build_dir.exists()
    assert not (build_dir / "dummy.txt").exists()

    # Verify logging mentions the build dir
    assert "Cleaning" in caplog.text
    assert str(build_dir) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_removes_global_idf_install(
    mock_core: MagicMock,
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """clean_all removes the machine-global native ESP-IDF install dir."""
    idf_install = tmp_path / "idf_install"
    (idf_install / "frameworks").mkdir(parents=True)
    monkeypatch.setenv("ESPHOME_ESP_IDF_PREFIX", str(idf_install))

    config_dir = tmp_path / "config"
    config_dir.mkdir()

    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(config_dir)])

    assert not idf_install.exists()
    assert str(idf_install.resolve()) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_removes_global_sdk_nrf_install(
    mock_core: MagicMock,
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """clean_all removes the machine-global native sdk-nrf install dir."""
    sdk_nrf_install = tmp_path / "sdk_nrf_install"
    (sdk_nrf_install / "frameworks").mkdir(parents=True)
    monkeypatch.setenv("ESPHOME_SDK_NRF_PREFIX", str(sdk_nrf_install))

    config_dir = tmp_path / "config"
    config_dir.mkdir()

    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(config_dir)])

    assert not sdk_nrf_install.exists()
    assert str(sdk_nrf_install.resolve()) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_removes_global_arduino8266_install(
    mock_core: MagicMock,
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """clean_all removes the machine-global native arduino8266 install dir."""
    arduino8266_install = tmp_path / "arduino8266_install"
    (arduino8266_install / "frameworks").mkdir(parents=True)
    monkeypatch.setenv("ESPHOME_ARDUINO8266_PREFIX", str(arduino8266_install))

    config_dir = tmp_path / "config"
    config_dir.mkdir()

    with caplog.at_level("INFO"):
        clean_all([str(config_dir)])

    assert not arduino8266_install.exists()
    assert str(arduino8266_install.resolve()) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_removes_platformio_ccache(
    mock_core: MagicMock,
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """clean_all removes the PlatformIO ccache dir the containers relocate."""
    ccache_dir = tmp_path / "platformio-ccache"
    (ccache_dir / "0").mkdir(parents=True)
    monkeypatch.setenv("ESPHOME_PLATFORMIO_CCACHE_DIR", str(ccache_dir))

    config_dir = tmp_path / "config"
    config_dir.mkdir()

    with caplog.at_level("INFO"):
        clean_all([str(config_dir)])

    assert not ccache_dir.exists()
    assert str(ccache_dir.resolve()) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_removes_default_cache_root(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """clean_all removes the default cache root (stale/orphaned installs)."""
    cache_root = tmp_path / "cache_root"
    (cache_root / "some-old-toolchain").mkdir(parents=True)

    config_dir = tmp_path / "config"
    config_dir.mkdir()

    from esphome.writer import clean_all

    with (
        patch("platformdirs.user_cache_dir", return_value=str(cache_root)),
        caplog.at_level("INFO"),
    ):
        clean_all([str(config_dir)])

    assert not cache_root.exists()
    assert str(cache_root.resolve()) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_with_yaml_build_path(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all cleans absolute build_path specified in YAML config."""
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    # Create an absolute custom build path directory with contents
    custom_build = tmp_path / "custom_build"
    custom_build.mkdir()
    (custom_build / "firmware.bin").write_text("x")
    sub = custom_build / "subdir"
    sub.mkdir()
    (sub / "file.txt").write_text("x")

    yaml_file = config_dir / "test.yaml"
    # Absolute build_path: data_dir / absolute = absolute (Python Path behavior)
    yaml_file.write_text(f"esphome:\n  name: test\n  build_path: {custom_build}\n")

    # Also create the normal .esphome dir
    build_dir = config_dir / ".esphome"
    build_dir.mkdir()
    (build_dir / "dummy.txt").write_text("x")

    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(yaml_file)])

    # Both .esphome and custom build_path should be cleaned
    assert build_dir.exists()
    assert not (build_dir / "dummy.txt").exists()
    assert custom_build.exists()
    assert not (custom_build / "firmware.bin").exists()
    assert not sub.exists()


@patch("esphome.writer.CORE")
def test_clean_all_with_yaml_parse_error(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all still cleans .esphome when YAML parse fails."""
    config_dir = tmp_path / "config"
    config_dir.mkdir()
    yaml_file = config_dir / "test.yaml"
    yaml_file.write_text("invalid: yaml: content: [")

    build_dir = config_dir / ".esphome"
    build_dir.mkdir()
    (build_dir / "dummy.txt").write_text("x")

    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(yaml_file)])

    # .esphome should still be cleaned despite YAML parse failure
    assert build_dir.exists()
    assert not (build_dir / "dummy.txt").exists()


@patch("esphome.writer.CORE")
def test_clean_all_with_env_build_path(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all cleans ESPHOME_BUILD_PATH directory."""
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    build_dir = config_dir / ".esphome"
    build_dir.mkdir()
    (build_dir / "dummy.txt").write_text("x")

    # Create env build path directory
    env_build = tmp_path / "env_build"
    env_build.mkdir()
    (env_build / "firmware.bin").write_text("x")

    from esphome.writer import clean_all

    with (
        caplog.at_level("INFO"),
        patch.dict(os.environ, {"ESPHOME_BUILD_PATH": str(env_build)}),
    ):
        clean_all([str(config_dir)])

    # Both should be cleaned
    assert not (build_dir / "dummy.txt").exists()
    assert env_build.exists()
    assert not (env_build / "firmware.bin").exists()


@patch("esphome.writer.CORE")
def test_clean_all_ignores_empty_env_vars(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test clean_all ignores empty ESPHOME_BUILD_PATH/ESPHOME_DATA_DIR."""
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    # Create a file in cwd that must NOT be cleaned
    marker = tmp_path / "important.txt"
    marker.write_text("do not delete")

    from esphome.writer import clean_all

    with patch.dict(
        os.environ,
        {"ESPHOME_BUILD_PATH": "", "ESPHOME_DATA_DIR": ""},
    ):
        clean_all([str(config_dir)])

    # Empty env vars must not cause cwd to be cleaned
    assert marker.exists()


@patch("esphome.writer.CORE")
def test_clean_all_no_args_with_esphome_dir(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all with no args cleans .esphome in cwd."""
    esphome_dir = tmp_path / ".esphome"
    esphome_dir.mkdir()
    (esphome_dir / "dummy.txt").write_text("x")

    from esphome.writer import clean_all

    with (
        caplog.at_level("INFO"),
        patch("esphome.writer.Path.cwd", return_value=tmp_path),
    ):
        clean_all([])

    assert esphome_dir.exists()
    assert not (esphome_dir / "dummy.txt").exists()


@patch("esphome.writer.CORE")
def test_clean_all_no_args_no_esphome_dir(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all with no args and no .esphome dir warns."""
    from esphome.writer import clean_all

    with (
        caplog.at_level("WARNING"),
        patch("esphome.writer.Path.cwd", return_value=tmp_path),
    ):
        clean_all([])

    assert "No configuration files specified" in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all removes build and PlatformIO dirs."""
    # Create build directories for multiple configurations
    config1_dir = tmp_path / "config1"
    config2_dir = tmp_path / "config2"
    config1_dir.mkdir()
    config2_dir.mkdir()

    build_dir1 = config1_dir / ".esphome"
    build_dir2 = config2_dir / ".esphome"
    build_dir1.mkdir()
    build_dir2.mkdir()
    (build_dir1 / "dummy.txt").write_text("x")
    (build_dir2 / "dummy.txt").write_text("x")
    (build_dir1 / ".gitkeep").touch()

    # Create PlatformIO directories
    pio_cache = tmp_path / "pio_cache"
    pio_packages = tmp_path / "pio_packages"
    pio_platforms = tmp_path / "pio_platforms"
    pio_core = tmp_path / "pio_core"
    for d in (pio_cache, pio_packages, pio_platforms, pio_core):
        d.mkdir()
        (d / "keep").write_text("x")

    # Mock ProjectConfig
    with patch(
        "platformio.project.config.ProjectConfig.get_instance"
    ) as mock_get_instance:
        mock_config = MagicMock()
        mock_get_instance.return_value = mock_config

        def cfg_get(section: str, option: str) -> str:
            mapping = {
                ("platformio", "cache_dir"): str(pio_cache),
                ("platformio", "packages_dir"): str(pio_packages),
                ("platformio", "platforms_dir"): str(pio_platforms),
                ("platformio", "core_dir"): str(pio_core),
            }
            return mapping.get((section, option), "")

        mock_config.get.side_effect = cfg_get

        # Call
        from esphome.writer import clean_all

        with caplog.at_level("INFO"):
            clean_all([str(config1_dir), str(config2_dir)])

    # Verify deletions - .esphome directories remain but contents are cleaned
    # The .esphome directory itself is not removed because it may contain storage
    assert build_dir1.exists()
    assert build_dir2.exists()

    # Verify that files in .esphome were removed
    assert not (build_dir1 / "dummy.txt").exists()
    assert not (build_dir2 / "dummy.txt").exists()

    # .gitkeep is the opt-out check_build_tree_not_tracked() advertises; it
    # must survive clean-all or the warning comes right back on next compile.
    assert (build_dir1 / ".gitkeep").exists()
    assert not pio_cache.exists()
    assert not pio_packages.exists()
    assert not pio_platforms.exists()
    assert not pio_core.exists()

    # Verify logging mentions each
    assert "Cleaning" in caplog.text
    assert str(build_dir1) in caplog.text
    assert str(build_dir2) in caplog.text
    assert "PlatformIO cache" in caplog.text
    assert "PlatformIO packages" in caplog.text
    assert "PlatformIO platforms" in caplog.text
    assert "PlatformIO core" in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_preserves_storage(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all preserves storage directory."""
    # Create build directory with storage subdirectory
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    build_dir = config_dir / ".esphome"
    build_dir.mkdir()
    (build_dir / "dummy.txt").write_text("x")
    (build_dir / "other_file.txt").write_text("y")

    # Create storage directory with content
    storage_dir = build_dir / "storage"
    storage_dir.mkdir()
    (storage_dir / "storage.json").write_text('{"test": "data"}')
    (storage_dir / "other_storage.txt").write_text("storage content")

    # Call clean_all
    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(config_dir)])

    # Verify .esphome directory still exists
    assert build_dir.exists()

    # Verify storage directory still exists with its contents
    assert storage_dir.exists()
    assert (storage_dir / "storage.json").exists()
    assert (storage_dir / "other_storage.txt").exists()

    # Verify storage contents are intact
    assert (storage_dir / "storage.json").read_text() == '{"test": "data"}'
    assert (storage_dir / "other_storage.txt").read_text() == "storage content"

    # Verify other files were removed
    assert not (build_dir / "dummy.txt").exists()
    assert not (build_dir / "other_file.txt").exists()

    # Verify logging mentions deletion
    assert "Cleaning" in caplog.text
    assert str(build_dir) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_platformio_not_available(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all when PlatformIO is not available."""
    # Build dirs
    config_dir = tmp_path / "config"
    config_dir.mkdir()
    build_dir = config_dir / ".esphome"
    build_dir.mkdir()

    # PlatformIO dirs that should remain untouched
    pio_cache = tmp_path / "pio_cache"
    pio_cache.mkdir()

    from esphome.writer import clean_all

    with (
        patch.dict("sys.modules", {"platformio.project.config": None}),
        caplog.at_level("INFO"),
    ):
        clean_all([str(config_dir)])

        # Build dir contents cleaned, PlatformIO dirs remain
        assert build_dir.exists()
    assert pio_cache.exists()

    # No PlatformIO-specific logs
    assert "PlatformIO" not in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_partial_exists(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test clean_all when only some build dirs exist."""
    config_dir = tmp_path / "config"
    config_dir.mkdir()
    build_dir = config_dir / ".esphome"
    build_dir.mkdir()

    with patch(
        "platformio.project.config.ProjectConfig.get_instance"
    ) as mock_get_instance:
        mock_config = MagicMock()
        mock_get_instance.return_value = mock_config
        # Return non-existent dirs
        mock_config.get.side_effect = lambda *_args, **_kw: str(
            tmp_path / "does_not_exist"
        )

        from esphome.writer import clean_all

        clean_all([str(config_dir)])

        assert build_dir.exists()


@patch("esphome.writer.CORE")
def test_clean_all_removes_non_storage_directories(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all removes directories other than storage."""
    # Create build directory with various subdirectories
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    build_dir = config_dir / ".esphome"
    build_dir.mkdir()

    # Create files
    (build_dir / "file1.txt").write_text("content1")
    (build_dir / "file2.txt").write_text("content2")

    # Create storage directory (should be preserved)
    storage_dir = build_dir / "storage"
    storage_dir.mkdir()
    (storage_dir / "storage.json").write_text('{"test": "data"}')

    # Create other directories (should be removed)
    cache_dir = build_dir / "cache"
    cache_dir.mkdir()
    (cache_dir / "cache_file.txt").write_text("cache content")

    logs_dir = build_dir / "logs"
    logs_dir.mkdir()
    (logs_dir / "log1.txt").write_text("log content")

    temp_dir = build_dir / "temp"
    temp_dir.mkdir()
    (temp_dir / "temp_file.txt").write_text("temp content")

    # Call clean_all
    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(config_dir)])

    # Verify .esphome directory still exists
    assert build_dir.exists()

    # Verify storage directory and its contents are preserved
    assert storage_dir.exists()
    assert (storage_dir / "storage.json").exists()
    assert (storage_dir / "storage.json").read_text() == '{"test": "data"}'

    # Verify files were removed
    assert not (build_dir / "file1.txt").exists()
    assert not (build_dir / "file2.txt").exists()

    # Verify non-storage directories were removed
    assert not cache_dir.exists()
    assert not logs_dir.exists()
    assert not temp_dir.exists()

    # Verify logging mentions cleaning
    assert "Cleaning" in caplog.text
    assert str(build_dir) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_all_preserves_json_files(
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test clean_all preserves .json files."""
    # Create build directory with various files
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    build_dir = config_dir / ".esphome"
    build_dir.mkdir()

    # Create .json files (should be preserved)
    (build_dir / "config.json").write_text('{"config": "data"}')
    (build_dir / "metadata.json").write_text('{"metadata": "info"}')

    # Create non-.json files (should be removed)
    (build_dir / "dummy.txt").write_text("x")
    (build_dir / "other.log").write_text("log content")

    # Call clean_all
    from esphome.writer import clean_all

    with caplog.at_level("INFO"):
        clean_all([str(config_dir)])

    # Verify .esphome directory still exists
    assert build_dir.exists()

    # Verify .json files are preserved
    assert (build_dir / "config.json").exists()
    assert (build_dir / "config.json").read_text() == '{"config": "data"}'
    assert (build_dir / "metadata.json").exists()
    assert (build_dir / "metadata.json").read_text() == '{"metadata": "info"}'

    # Verify non-.json files were removed
    assert not (build_dir / "dummy.txt").exists()
    assert not (build_dir / "other.log").exists()

    # Verify logging mentions cleaning
    assert "Cleaning" in caplog.text
    assert str(build_dir) in caplog.text


@patch("esphome.writer.CORE")
def test_clean_build_handles_readonly_files(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test clean_build handles read-only files (e.g., git pack files on Windows)."""
    # Create directory structure with read-only files
    pioenvs_dir = tmp_path / ".pioenvs"
    pioenvs_dir.mkdir()
    git_dir = pioenvs_dir / ".git" / "objects" / "pack"
    git_dir.mkdir(parents=True)

    # Create a read-only file (simulating git pack files on Windows)
    readonly_file = git_dir / "pack-abc123.pack"
    readonly_file.write_text("pack data")
    readonly_file.chmod(stat.S_IRUSR)  # Read-only

    # Setup mocks
    mock_core.relative_pioenvs_path.return_value = pioenvs_dir
    mock_core.relative_piolibdeps_path.return_value = tmp_path / ".piolibdeps"
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    # Verify file is read-only
    assert not os.access(readonly_file, os.W_OK)

    # Call the function - should not crash
    clean_build()

    # Verify directory was removed despite read-only files
    assert not pioenvs_dir.exists()


@patch("esphome.writer.CORE")
def test_clean_all_handles_readonly_files(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test clean_all handles read-only files."""
    # Create config directory
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    build_dir = config_dir / ".esphome"
    build_dir.mkdir()

    # Create a subdirectory with read-only files
    subdir = build_dir / "subdir"
    subdir.mkdir()
    readonly_file = subdir / "readonly.txt"
    readonly_file.write_text("content")
    readonly_file.chmod(stat.S_IRUSR)  # Read-only

    # Verify file is read-only
    assert not os.access(readonly_file, os.W_OK)

    # Call the function - should not crash
    clean_all([str(config_dir)])

    # Verify directory was removed despite read-only files
    assert not subdir.exists()
    assert build_dir.exists()  # .esphome dir itself is preserved


@patch("esphome.writer.CORE")
def test_clean_build_reraises_for_other_errors(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test clean_build re-raises errors that are not read-only permission issues."""
    # Create directory structure with a read-only subdirectory
    # This prevents file deletion and triggers the error handler
    pioenvs_dir = tmp_path / ".pioenvs"
    pioenvs_dir.mkdir()
    subdir = pioenvs_dir / "subdir"
    subdir.mkdir()
    test_file = subdir / "test.txt"
    test_file.write_text("content")

    # Make subdir read-only so files inside can't be deleted
    subdir.chmod(stat.S_IRUSR | stat.S_IXUSR)

    # Setup mocks
    mock_core.relative_pioenvs_path.return_value = pioenvs_dir
    mock_core.relative_piolibdeps_path.return_value = tmp_path / ".piolibdeps"
    mock_core.relative_build_path.side_effect = lambda name: tmp_path / name
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath

    try:
        # Mock os.access in writer module to return True (writable)
        # This simulates a case where the error is NOT due to read-only permissions
        # so the error handler should re-raise instead of trying to fix permissions
        with (
            patch("esphome.writer.os.access", return_value=True),
            pytest.raises(PermissionError),
        ):
            clean_build()
    finally:
        # Cleanup - restore write permission so tmp_path cleanup works
        subdir.chmod(stat.S_IRWXU)


# Tests for get_build_info()


@patch("esphome.writer.CORE")
def test_get_build_info_new_build(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test get_build_info returns new build_time when no existing build_info.json."""
    build_info_path = tmp_path / "build_info.json"
    mock_core.relative_build_path.return_value = build_info_path
    mock_core.config_hash = 0x12345678
    mock_core.comment = "Test comment"

    config_hash, build_time, build_time_str, comment = get_build_info()

    assert config_hash == 0x12345678
    assert isinstance(build_time, int)
    assert build_time > 0
    assert isinstance(build_time_str, str)
    # Verify build_time_str format matches expected pattern
    assert len(build_time_str) >= 19  # e.g., "2025-12-15 16:27:44 +0000"
    assert comment == "Test comment"


@patch("esphome.writer.CORE")
def test_get_build_info_always_returns_current_time(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test get_build_info always returns current build_time."""
    build_info_path = tmp_path / "build_info.json"
    mock_core.relative_build_path.return_value = build_info_path
    mock_core.config_hash = 0x12345678
    mock_core.comment = ""

    # Create existing build_info.json with matching config_hash and version
    existing_build_time = 1700000000
    existing_build_time_str = "2023-11-14 22:13:20 +0000"
    build_info_path.write_text(
        json.dumps(
            {
                "config_hash": 0x12345678,
                "build_time": existing_build_time,
                "build_time_str": existing_build_time_str,
                "esphome_version": "2025.1.0-dev",
            }
        )
    )

    with patch("esphome.writer.__version__", "2025.1.0-dev"):
        config_hash, build_time, build_time_str, comment = get_build_info()

    assert config_hash == 0x12345678
    # get_build_info now always returns current time
    assert build_time != existing_build_time
    assert build_time > existing_build_time
    assert build_time_str != existing_build_time_str


@patch("esphome.writer.CORE")
def test_get_build_info_config_changed(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test get_build_info returns new build_time when config hash changed."""
    build_info_path = tmp_path / "build_info.json"
    mock_core.relative_build_path.return_value = build_info_path
    mock_core.config_hash = 0xABCDEF00  # Different from existing
    mock_core.comment = ""

    # Create existing build_info.json with different config_hash
    existing_build_time = 1700000000
    build_info_path.write_text(
        json.dumps(
            {
                "config_hash": 0x12345678,  # Different
                "build_time": existing_build_time,
                "build_time_str": "2023-11-14 22:13:20 +0000",
                "esphome_version": "2025.1.0-dev",
            }
        )
    )

    with patch("esphome.writer.__version__", "2025.1.0-dev"):
        config_hash, build_time, build_time_str, comment = get_build_info()

    assert config_hash == 0xABCDEF00
    assert build_time != existing_build_time  # New time generated
    assert build_time > existing_build_time


@patch("esphome.writer.CORE")
def test_get_build_info_version_changed(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test get_build_info returns new build_time when ESPHome version changed."""
    build_info_path = tmp_path / "build_info.json"
    mock_core.relative_build_path.return_value = build_info_path
    mock_core.config_hash = 0x12345678
    mock_core.comment = ""

    # Create existing build_info.json with different version
    existing_build_time = 1700000000
    build_info_path.write_text(
        json.dumps(
            {
                "config_hash": 0x12345678,
                "build_time": existing_build_time,
                "build_time_str": "2023-11-14 22:13:20 +0000",
                "esphome_version": "2024.12.0",  # Old version
            }
        )
    )

    with patch("esphome.writer.__version__", "2025.1.0-dev"):  # New version
        config_hash, build_time, build_time_str, comment = get_build_info()

    assert config_hash == 0x12345678
    assert build_time != existing_build_time  # New time generated
    assert build_time > existing_build_time


@patch("esphome.writer.CORE")
def test_get_build_info_invalid_json(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test get_build_info handles invalid JSON gracefully."""
    build_info_path = tmp_path / "build_info.json"
    mock_core.relative_build_path.return_value = build_info_path
    mock_core.config_hash = 0x12345678
    mock_core.comment = ""

    # Create invalid JSON file
    build_info_path.write_text("not valid json {{{")

    config_hash, build_time, build_time_str, comment = get_build_info()

    assert config_hash == 0x12345678
    assert isinstance(build_time, int)
    assert build_time > 0


@patch("esphome.writer.CORE")
def test_get_build_info_missing_keys(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test get_build_info handles missing keys gracefully."""
    build_info_path = tmp_path / "build_info.json"
    mock_core.relative_build_path.return_value = build_info_path
    mock_core.config_hash = 0x12345678
    mock_core.comment = ""

    # Create JSON with missing keys
    build_info_path.write_text(json.dumps({"config_hash": 0x12345678}))

    with patch("esphome.writer.__version__", "2025.1.0-dev"):
        config_hash, build_time, build_time_str, comment = get_build_info()

    assert config_hash == 0x12345678
    assert isinstance(build_time, int)
    assert build_time > 0


@patch("esphome.writer.CORE")
def test_get_build_info_build_time_str_format(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test get_build_info returns correctly formatted build_time_str."""
    build_info_path = tmp_path / "build_info.json"
    mock_core.relative_build_path.return_value = build_info_path
    mock_core.config_hash = 0x12345678
    mock_core.comment = ""

    config_hash, build_time, build_time_str, comment = get_build_info()

    # Verify the format matches "%Y-%m-%d %H:%M:%S %z"
    # e.g., "2025-12-15 16:27:44 +0000"
    parsed = datetime.strptime(build_time_str, "%Y-%m-%d %H:%M:%S %z")
    assert parsed.year >= 2024


def test_generate_build_info_data_h_format() -> None:
    """Test generate_build_info_data_h produces correct header content."""
    result = generate_build_info_data_h()

    assert "#pragma once" in result
    assert "extern const uint32_t ESPHOME_CONFIG_HASH;" in result
    assert "extern const uint32_t ESPHOME_CONFIG_VERSION_HASH;" in result
    assert "extern const time_t ESPHOME_BUILD_TIME;" in result
    assert "extern const size_t ESPHOME_COMMENT_SIZE;" in result
    assert "extern const char ESPHOME_BUILD_TIME_STR[]" in result
    assert "extern const char ESPHOME_COMMENT_STR[]" in result


def test_generate_build_info_data_h_esp8266_progmem() -> None:
    """Test generate_build_info_data_h includes PROGMEM for ESP8266."""
    result = generate_build_info_data_h()

    # Should have ESP8266 PROGMEM conditional
    assert "#ifdef USE_ESP8266" in result
    assert "#include <pgmspace.h>" in result
    assert "PROGMEM" in result


def test_generate_build_info_data_cpp_config_version_hash() -> None:
    """The config version hash is folded from the config hash and ESPHOME_VERSION."""
    result = generate_build_info_data_cpp(0x12345678, 1700000000, "", "")
    assert "fnv1a_hash_extend(0x12345678U, ESPHOME_VERSION);" in result
    assert "ESPHOME_CONFIG_VERSION_HASH = CONFIG_VERSION_HASH;" in result


def test_generate_build_info_data_cpp_format() -> None:
    """Test generate_build_info_data_cpp produces correct data definitions."""
    result = generate_build_info_data_cpp(
        0x12345678, 1700000000, "2023-11-14 22:13:20 +0000", "Test comment"
    )

    assert '#include "esphome/core/build_info_data.h"' in result
    assert "const uint32_t ESPHOME_CONFIG_HASH = 0x12345678U;" in result
    assert "const time_t ESPHOME_BUILD_TIME = 1700000000;" in result
    assert "const size_t ESPHOME_COMMENT_SIZE = 13;" in result
    assert 'ESPHOME_BUILD_TIME_STR[] = "2023-11-14 22:13:20 +0000"' in result
    assert 'ESPHOME_COMMENT_STR[] = "Test comment"' in result


def test_generate_build_info_data_cpp_esp8266_progmem() -> None:
    """Test generate_build_info_data_cpp includes PROGMEM definitions."""
    result = generate_build_info_data_cpp(0xABCDEF01, 1700000000, "test", "comment")

    assert "#ifdef USE_ESP8266" in result
    assert 'ESPHOME_BUILD_TIME_STR[] PROGMEM = "test"' in result
    assert 'ESPHOME_COMMENT_STR[] PROGMEM = "comment"' in result


def test_generate_build_info_data_cpp_hash_formatting() -> None:
    """Test generate_build_info_data_cpp formats hash with leading zeros."""
    # Test with small hash value that needs leading zeros
    result = generate_build_info_data_cpp(0x00000001, 0, "test", "")
    assert "const uint32_t ESPHOME_CONFIG_HASH = 0x00000001U;" in result

    # Test with larger hash value
    result = generate_build_info_data_cpp(0xFFFFFFFF, 0, "test", "")
    assert "const uint32_t ESPHOME_CONFIG_HASH = 0xffffffffU;" in result


def test_generate_build_info_data_cpp_comment_escaping() -> None:
    r"""Test generate_build_info_data_cpp properly escapes special characters in comment.

    Uses cpp_string_escape which outputs octal escapes for special characters:
    - backslash (ASCII 92) -> \134
    - double quote (ASCII 34) -> \042
    - newline (ASCII 10) -> \012
    """
    # Test backslash escaping (ASCII 92 = octal 134)
    result = generate_build_info_data_cpp(0, 0, "test", "backslash\\here")
    assert 'ESPHOME_COMMENT_STR[] = "backslash\\134here"' in result

    # Test quote escaping (ASCII 34 = octal 042)
    result = generate_build_info_data_cpp(0, 0, "test", 'has "quotes"')
    assert 'ESPHOME_COMMENT_STR[] = "has \\042quotes\\042"' in result

    # Test newline escaping (ASCII 10 = octal 012)
    result = generate_build_info_data_cpp(0, 0, "test", "line1\nline2")
    assert 'ESPHOME_COMMENT_STR[] = "line1\\012line2"' in result


def test_generate_build_info_data_cpp_empty_comment() -> None:
    """Test generate_build_info_data_cpp handles empty comment."""
    result = generate_build_info_data_cpp(0, 0, "test", "")

    assert "const size_t ESPHOME_COMMENT_SIZE = 1;" in result  # Just null terminator
    assert 'ESPHOME_COMMENT_STR[] = ""' in result


def test_generate_build_info_data_cpp_comment_size_counts_utf8_bytes() -> None:
    """Comment size is in encoded UTF-8 bytes, not characters."""
    # "héllo" = 6 UTF-8 bytes + NUL.
    result = generate_build_info_data_cpp(0, 0, "test", "héllo")
    assert "const size_t ESPHOME_COMMENT_SIZE = 7;" in result


def test_generate_build_info_data_cpp_comment_clamped_to_buffer() -> None:
    """Generator clamps at byte level and never truncates mid-codepoint."""
    # 100 thermometer-with-VS-16 sequences = 700 bytes, past the 256 buffer.
    result = generate_build_info_data_cpp(0, 0, "test", "🌡️" * 100)

    match = re.search(r"ESPHOME_COMMENT_SIZE = (\d+);", result)
    assert match is not None
    size = int(match.group(1))
    assert 1 < size <= 256

    lit_match = re.search(r'ESPHOME_COMMENT_STR\[\] = "([^"]*)"', result)
    assert lit_match is not None
    raw = re.sub(
        r"\\([0-7]{3})", lambda m: chr(int(m.group(1), 8)), lit_match.group(1)
    ).encode("latin-1")
    raw.decode("utf-8")  # raises if truncation left a partial UTF-8 sequence
    assert len(raw) == size - 1


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_writes_build_info_files(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test copy_src_tree writes build_info_data.h and build_info.json."""
    # Setup directory structure
    src_path = tmp_path / "src"
    src_path.mkdir()
    esphome_core_path = src_path / "esphome" / "core"
    esphome_core_path.mkdir(parents=True)
    build_path = tmp_path / "build"
    build_path.mkdir()

    # Create mock source files for defines.h and version.h
    mock_defines_h = esphome_core_path / "defines.h"
    mock_defines_h.write_text("// mock defines.h")
    mock_version_h = esphome_core_path / "version.h"
    mock_version_h.write_text("// mock version.h")

    # Create mock FileResource that returns our temp files
    @dataclass(frozen=True)
    class MockFileResource:
        package: str
        resource: str
        _path: Path

        @contextmanager
        def path(self):
            yield self._path

    # Create mock resources for defines.h and version.h (required by copy_src_tree)
    mock_resources = [
        MockFileResource(
            package="esphome.core",
            resource="defines.h",
            _path=mock_defines_h,
        ),
        MockFileResource(
            package="esphome.core",
            resource="version.h",
            _path=mock_version_h,
        ),
    ]

    # Create mock component with resources
    mock_component = MagicMock()
    mock_component.resources = mock_resources

    # Setup mocks
    mock_core.relative_src_path.side_effect = src_path.joinpath
    mock_core.relative_build_path.side_effect = build_path.joinpath
    mock_core.defines = []
    mock_core.config_hash = 0xDEADBEEF
    mock_core.comment = "Test comment"
    mock_core.target_platform = "test_platform"
    mock_core.config = {}
    mock_iter_components.return_value = [("core", mock_component)]
    mock_walk_files.return_value = []

    # Create mock module without copy_files attribute (causes AttributeError which is caught)
    mock_module = MagicMock(spec=[])  # Empty spec = no copy_files attribute

    with (
        patch("esphome.writer.__version__", "2025.1.0-dev"),
        patch("esphome.writer.importlib.import_module", return_value=mock_module),
    ):
        copy_src_tree()

    # Verify build_info_data.h declarations and build_info_data.cpp values were written
    build_info_h_path = esphome_core_path / "build_info_data.h"
    assert build_info_h_path.exists()
    build_info_h_content = build_info_h_path.read_text()
    assert "extern const uint32_t ESPHOME_CONFIG_HASH;" in build_info_h_content
    assert "ESPHOME_BUILD_TIME_STR" in build_info_h_content
    assert "extern const size_t ESPHOME_COMMENT_SIZE;" in build_info_h_content
    assert "ESPHOME_COMMENT_STR" in build_info_h_content
    build_info_cpp_path = esphome_core_path / "build_info_data.cpp"
    assert build_info_cpp_path.exists()
    build_info_cpp_content = build_info_cpp_path.read_text()
    assert "const uint32_t ESPHOME_CONFIG_HASH = 0xdeadbeefU;" in build_info_cpp_content
    assert "const time_t ESPHOME_BUILD_TIME" in build_info_cpp_content
    assert "const size_t ESPHOME_COMMENT_SIZE" in build_info_cpp_content
    assert "ESPHOME_COMMENT_STR" in build_info_cpp_content

    # Verify build_info.json was written
    build_info_json_path = build_path / "build_info.json"
    assert build_info_json_path.exists()
    build_info_json = json.loads(build_info_json_path.read_text())
    assert build_info_json["config_hash"] == 0xDEADBEEF
    assert "build_time" in build_info_json
    assert "build_time_str" in build_info_json
    assert build_info_json["esphome_version"] == "2025.1.0-dev"


def _setup_build_info_mocks(
    mock_core: MagicMock,
    mock_iter_components: MagicMock,
    mock_walk_files: MagicMock,
    tmp_path: Path,
) -> Path:
    """Point CORE at tmp_path and return the build_info.json path."""
    src_path = tmp_path / "src"
    (src_path / "esphome" / "core").mkdir(parents=True)
    build_path = tmp_path / "build"
    build_path.mkdir()
    mock_core.relative_src_path.side_effect = src_path.joinpath
    mock_core.relative_build_path.side_effect = build_path.joinpath
    mock_core.defines = []
    mock_core.config_hash = 0xDEADBEEF
    mock_core.comment = ""
    mock_core.target_platform = "test_platform"
    mock_core.config = {}
    mock_iter_components.return_value = []
    mock_walk_files.return_value = []
    return build_path / "build_info.json"


def _run_copy_src_tree(version: str = "2025.1.0-dev") -> None:
    with (
        patch("esphome.writer.__version__", version),
        patch("esphome.writer.importlib.import_module") as mock_import,
    ):
        mock_import.side_effect = AttributeError
        copy_src_tree()


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_detects_config_hash_change(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """A changed config_hash regenerates build_info after a steady-state run."""
    build_info_json_path = _setup_build_info_mocks(
        mock_core, mock_iter_components, mock_walk_files, tmp_path
    )
    _run_copy_src_tree()
    assert json.loads(build_info_json_path.read_text())["config_hash"] == 0xDEADBEEF

    # Second run only regenerates if the hash comparison detects the change
    mock_core.config_hash = 0xC0FFEE
    _run_copy_src_tree()
    assert json.loads(build_info_json_path.read_text())["config_hash"] == 0xC0FFEE


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_detects_version_change(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """A changed esphome_version regenerates build_info after a steady-state run."""
    build_info_json_path = _setup_build_info_mocks(
        mock_core, mock_iter_components, mock_walk_files, tmp_path
    )
    # Pin version.h so only the build_info comparison can see the bump
    with patch("esphome.writer.generate_version_h", return_value="// version.h\n"):
        _run_copy_src_tree(version="2024.12.0")
        _run_copy_src_tree(version="2025.1.0-dev")
    new_json = json.loads(build_info_json_path.read_text())
    assert new_json["esphome_version"] == "2025.1.0-dev"


@pytest.mark.parametrize(
    "damage",
    (b"invalid json {{{", b"[]", b'\xff{"config_hash": 1}'),
    ids=("invalid-json", "non-object", "non-utf8"),
)
@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_regenerates_damaged_build_info(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
    damage: bytes,
) -> None:
    """A damaged build_info.json reads as stale and is regenerated, not left in place."""
    build_info_json_path = _setup_build_info_mocks(
        mock_core, mock_iter_components, mock_walk_files, tmp_path
    )
    _run_copy_src_tree()
    build_info_json_path.write_bytes(damage)
    # Second run only rewrites the file if the damage branch fires
    _run_copy_src_tree()
    new_json = json.loads(build_info_json_path.read_text())
    assert new_json["config_hash"] == 0xDEADBEEF


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_missing_build_info_rebuilds_quietly(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """An absent build_info.json regenerates without claiming damage."""
    build_info_json_path = _setup_build_info_mocks(
        mock_core, mock_iter_components, mock_walk_files, tmp_path
    )
    _run_copy_src_tree()
    build_info_json_path.unlink()
    _run_copy_src_tree()
    assert json.loads(build_info_json_path.read_text())["config_hash"] == 0xDEADBEEF
    assert "unreadable" not in caplog.text


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_unremovable_damaged_build_info_is_logged(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A failed unlink of the damaged file names the real cause."""
    build_info_json_path = _setup_build_info_mocks(
        mock_core, mock_iter_components, mock_walk_files, tmp_path
    )
    _run_copy_src_tree()
    build_info_json_path.write_text("invalid json {{{")
    real_unlink = Path.unlink

    def fail_on_build_info(self: Path, missing_ok: bool = False) -> None:
        if self.name == "build_info.json":
            raise OSError("simulated EACCES")
        real_unlink(self, missing_ok=missing_ok)

    with patch.object(Path, "unlink", fail_on_build_info):
        _run_copy_src_tree()
    assert "Could not remove unreadable build_info.json" in caplog.text
    assert json.loads(build_info_json_path.read_text())["config_hash"] == 0xDEADBEEF


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_build_info_timestamp_behavior(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test build_info behaviour: regenerated on change, preserved when unchanged."""
    # Setup directory structure
    src_path = tmp_path / "src"
    src_path.mkdir()
    esphome_core_path = src_path / "esphome" / "core"
    esphome_core_path.mkdir(parents=True)
    esphome_components_path = src_path / "esphome" / "components"
    esphome_components_path.mkdir(parents=True)
    build_path = tmp_path / "build"
    build_path.mkdir()

    # Create a source file
    source_file = tmp_path / "source" / "test.cpp"
    source_file.parent.mkdir()
    source_file.write_text("// version 1")

    # Create destination file in build tree
    dest_file = esphome_components_path / "test.cpp"

    # Create mock FileResource
    @dataclass(frozen=True)
    class MockFileResource:
        package: str
        resource: str
        _path: Path

        @contextmanager
        def path(self):
            yield self._path

    mock_resources = [
        MockFileResource(
            package="esphome.components",
            resource="test.cpp",
            _path=source_file,
        ),
    ]

    mock_component = MagicMock()
    mock_component.resources = mock_resources

    # Setup mocks
    mock_core.relative_src_path.side_effect = src_path.joinpath
    mock_core.relative_build_path.side_effect = build_path.joinpath
    mock_core.defines = []
    mock_core.config_hash = 0xDEADBEEF
    mock_core.comment = ""
    mock_core.target_platform = "test_platform"
    mock_core.config = {}
    mock_iter_components.return_value = [("test", mock_component)]

    build_info_json_path = build_path / "build_info.json"

    # First run: initial setup, should create build_info
    mock_walk_files.return_value = []
    with (
        patch("esphome.writer.__version__", "2025.1.0-dev"),
        patch("esphome.writer.importlib.import_module") as mock_import,
    ):
        mock_import.side_effect = AttributeError
        copy_src_tree()

    # Manually set an old timestamp for testing
    old_timestamp = 1700000000
    old_timestamp_str = "2023-11-14 22:13:20 +0000"
    build_info_json_path.write_text(
        json.dumps(
            {
                "config_hash": 0xDEADBEEF,
                "build_time": old_timestamp,
                "build_time_str": old_timestamp_str,
                "esphome_version": "2025.1.0-dev",
            }
        )
    )

    # Second run: no changes, should NOT regenerate build_info
    mock_walk_files.return_value = [str(dest_file)]
    with (
        patch("esphome.writer.__version__", "2025.1.0-dev"),
        patch("esphome.writer.importlib.import_module") as mock_import,
    ):
        mock_import.side_effect = AttributeError
        copy_src_tree()

    second_json = json.loads(build_info_json_path.read_text())
    second_timestamp = second_json["build_time"]

    # Verify timestamp was NOT changed
    assert second_timestamp == old_timestamp, (
        f"build_info should not be regenerated when no files change: "
        f"{old_timestamp} != {second_timestamp}"
    )

    # Third run: change source file, should regenerate build_info with new timestamp
    source_file.write_text("// version 2")
    with (
        patch("esphome.writer.__version__", "2025.1.0-dev"),
        patch("esphome.writer.importlib.import_module") as mock_import,
    ):
        mock_import.side_effect = AttributeError
        copy_src_tree()

    third_json = json.loads(build_info_json_path.read_text())
    third_timestamp = third_json["build_time"]

    # Verify timestamp WAS changed
    assert third_timestamp != old_timestamp, (
        f"build_info should be regenerated when source file changes: "
        f"{old_timestamp} == {third_timestamp}"
    )
    assert third_timestamp > old_timestamp


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_detects_removed_source_file(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test copy_src_tree detects when a non-generated source file is removed."""
    # Setup directory structure
    src_path = tmp_path / "src"
    src_path.mkdir()
    esphome_components_path = src_path / "esphome" / "components"
    esphome_components_path.mkdir(parents=True)
    build_path = tmp_path / "build"
    build_path.mkdir()

    # Create an existing source file in the build tree
    existing_file = esphome_components_path / "test.cpp"
    existing_file.write_text("// test file")

    # Setup mocks - no components, so the file should be removed
    mock_core.relative_src_path.side_effect = src_path.joinpath
    mock_core.relative_build_path.side_effect = build_path.joinpath
    mock_core.defines = []
    mock_core.config_hash = 0xDEADBEEF
    mock_core.comment = ""
    mock_core.target_platform = "test_platform"
    mock_core.config = {}
    mock_iter_components.return_value = []  # No components = file should be removed
    mock_walk_files.return_value = [str(existing_file)]

    # Create existing build_info.json
    build_info_json_path = build_path / "build_info.json"
    old_timestamp = 1700000000
    build_info_json_path.write_text(
        json.dumps(
            {
                "config_hash": 0xDEADBEEF,
                "build_time": old_timestamp,
                "build_time_str": "2023-11-14 22:13:20 +0000",
                "esphome_version": "2025.1.0-dev",
            }
        )
    )

    with (
        patch("esphome.writer.__version__", "2025.1.0-dev"),
        patch("esphome.writer.importlib.import_module") as mock_import,
    ):
        mock_import.side_effect = AttributeError
        copy_src_tree()

    # Verify file was removed
    assert not existing_file.exists()

    # Verify build_info was regenerated due to source file removal
    new_json = json.loads(build_info_json_path.read_text())
    assert new_json["build_time"] != old_timestamp


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_ignores_removed_generated_file(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """Test copy_src_tree doesn't mark sources_changed when only generated file removed."""
    # Setup directory structure
    src_path = tmp_path / "src"
    src_path.mkdir()
    esphome_core_path = src_path / "esphome" / "core"
    esphome_core_path.mkdir(parents=True)
    build_path = tmp_path / "build"
    build_path.mkdir()

    # Create existing build_info_data.h (a generated file)
    build_info_h = esphome_core_path / "build_info_data.h"
    build_info_h.write_text("// old generated file")

    # Setup mocks
    mock_core.relative_src_path.side_effect = src_path.joinpath
    mock_core.relative_build_path.side_effect = build_path.joinpath
    mock_core.defines = []
    mock_core.config_hash = 0xDEADBEEF
    mock_core.comment = ""
    mock_core.target_platform = "test_platform"
    mock_core.config = {}
    mock_iter_components.return_value = []
    # walk_files returns the generated file, but it's not in source_files_copy
    mock_walk_files.return_value = [str(build_info_h)]

    # Create existing build_info.json with old timestamp
    build_info_json_path = build_path / "build_info.json"
    old_timestamp = 1700000000
    build_info_json_path.write_text(
        json.dumps(
            {
                "config_hash": 0xDEADBEEF,
                "build_time": old_timestamp,
                "build_time_str": "2023-11-14 22:13:20 +0000",
                "esphome_version": "2025.1.0-dev",
            }
        )
    )

    with (
        patch("esphome.writer.__version__", "2025.1.0-dev"),
        patch("esphome.writer.importlib.import_module") as mock_import,
    ):
        mock_import.side_effect = AttributeError
        copy_src_tree()

    # Verify build_info_data.h was regenerated (not removed)
    assert build_info_h.exists()

    # Note: build_info.json will have a new timestamp because get_build_info()
    # always returns current time. The key test is that the old build_info_data.h
    # file was removed and regenerated, not that it triggered sources_changed.
    new_json = json.loads(build_info_json_path.read_text())
    assert new_json["config_hash"] == 0xDEADBEEF


@pytest.mark.parametrize(
    ("case", "content", "expected"),
    [
        ("files missing", None, True),
        ("json missing", "ABSENT", True),
        ("json unreadable", "not json", True),
        # Valid JSON that is not an object is stale, not an AttributeError
        ("json not an object", "[]", True),
        ("hash mismatch", {"config_hash": 2, "esphome_version": "CURRENT"}, True),
        ("version mismatch", {"config_hash": 1, "esphome_version": "0.0.0"}, True),
        ("matching record", {"config_hash": 1, "esphome_version": "CURRENT"}, False),
    ],
)
def test_build_info_stale_branches(
    tmp_path: Path, case: str, content, expected: bool
) -> None:
    """Missing files, an unreadable JSON, a hash or version mismatch each
    regenerate; a matching record does not."""
    from esphome.const import __version__
    from esphome.writer import _build_info_stale

    h = tmp_path / "build_info_data.h"
    cpp = tmp_path / "build_info_data.cpp"
    info = tmp_path / "build_info.json"
    if content is not None:
        h.write_text("")
        cpp.write_text("")
    if isinstance(content, dict):
        if content.get("esphome_version") == "CURRENT":
            content["esphome_version"] = __version__
        info.write_text(json.dumps(content))
    elif isinstance(content, str) and content != "ABSENT":
        info.write_text(content)
    assert _build_info_stale(h, cpp, info, 1) is expected, case


def test_get_flags_unions_component_flags() -> None:
    """get_flags merges the flag set from every component with the key."""
    from esphome.writer import get_flags

    comp_a = MagicMock()
    comp_a.build_flags.return_value = {"-DA"}
    comp_b = MagicMock()
    comp_b.build_flags.return_value = {"-DB", "-DA"}
    with (
        patch("esphome.writer.CORE"),
        patch(
            "esphome.writer.iter_component_configs",
            return_value=[("a", comp_a, {"x": 1}), ("b", comp_b, {})],
        ),
    ):
        assert get_flags("build_flags") == {"-DA", "-DB"}

    comp_a.build_flags.assert_called_once_with({"x": 1})


def test_get_include_text_collects_component_includes() -> None:
    """get_include_text handles missing, callable, list and empty includes."""
    from esphome.writer import get_include_text

    no_includes = MagicMock(spec=[])
    callable_includes = MagicMock()
    callable_includes.includes = lambda conf: f'#include "{conf["name"]}.h"'
    none_includes = MagicMock()
    none_includes.includes = None
    list_includes = MagicMock()
    list_includes.includes = ['#include "one.h"', '#include "two.h"']
    empty_includes = MagicMock()
    empty_includes.includes = ""
    configs = [
        ("a", no_includes, {}),
        ("b", callable_includes, {"name": "dyn"}),
        ("c", none_includes, {}),
        ("d", list_includes, {}),
        ("e", empty_includes, {}),
    ]
    with (
        patch("esphome.writer.CORE"),
        patch("esphome.writer.iter_component_configs", return_value=configs),
    ):
        text = get_include_text()

    assert text == (
        '#include "esphome.h"\nusing namespace esphome;\n'
        '#include "dyn.h"\n'
        '#include "one.h"\n#include "two.h"\n'
    )


def test_replace_file_content() -> None:
    """replace_file_content substitutes per line and reports the count."""
    from esphome.writer import replace_file_content

    new, count = replace_file_content("a=1\nb=2\na=3\n", r"^a=\d", "a=0")
    assert new == "a=0\nb=2\na=0\n"
    assert count == 2


@patch("esphome.writer.save_compiled_config")
@patch("esphome.writer.clean_build")
@patch("esphome.writer.StorageJSON")
@patch("esphome.writer.storage_path")
@patch("esphome.writer.CORE")
def test_update_storage_json_unchanged_does_nothing(
    mock_core: MagicMock,
    mock_storage_path: MagicMock,
    mock_storage_json_class: MagicMock,
    mock_clean_build: MagicMock,
    mock_save_compiled_config: MagicMock,
    create_storage: Callable[..., StorageJSON],
) -> None:
    """With no config to cache and identical storage, nothing is written."""
    mock_core.config = None
    mock_storage_path.return_value = "/test/path"
    old_storage = create_storage(loaded_integrations=["api"])
    new_storage = create_storage(loaded_integrations=["api"])
    new_storage.save = MagicMock()
    mock_storage_json_class.load.return_value = old_storage
    mock_storage_json_class.from_esphome_core.return_value = new_storage

    update_storage_json()

    mock_save_compiled_config.assert_not_called()
    mock_clean_build.assert_not_called()
    new_storage.save.assert_not_called()


@patch("esphome.writer.clean_cmake_cache")
@patch("esphome.writer.clean_build")
@patch("esphome.writer.StorageJSON")
@patch("esphome.writer.storage_path")
@patch("esphome.writer.CORE")
def test_update_storage_json_cleans_cmake_cache_when_integrations_added(
    mock_core: MagicMock,
    mock_storage_path: MagicMock,
    mock_storage_json_class: MagicMock,
    mock_clean_build: MagicMock,
    mock_clean_cmake_cache: MagicMock,
    create_storage: Callable[..., StorageJSON],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Adding an integration on ESP32 cleans only the cmake cache."""
    mock_core.config = None
    mock_storage_path.return_value = "/test/path"
    old_storage = create_storage(
        loaded_integrations=["api"], core_platform=PLATFORM_ESP32
    )
    new_storage = create_storage(
        loaded_integrations=["api", "wifi"], core_platform=PLATFORM_ESP32
    )
    new_storage.save = MagicMock()
    mock_storage_json_class.load.return_value = old_storage
    mock_storage_json_class.from_esphome_core.return_value = new_storage

    with caplog.at_level("INFO"):
        update_storage_json()

    mock_clean_build.assert_not_called()
    mock_clean_cmake_cache.assert_called_once_with()
    assert "Integrations changed, cleaning cmake cache..." in caplog.text
    new_storage.save.assert_called_once_with("/test/path")


def test_find_begin_end_errors() -> None:
    """find_begin_end rejects a missing begin and duplicate end markers."""
    from esphome.writer import find_begin_end

    with pytest.raises(EsphomeError, match="Could not find auto generated code begin"):
        find_begin_end("no markers", "BEGIN", "END")

    with pytest.raises(EsphomeError, match="Found multiple auto generate code endings"):
        find_begin_end("BEGIN x END y END", "BEGIN", "END")

    assert find_begin_end("pre BEGIN x END post", "BEGIN", "END") == ("pre ", " post")


def _setup_copy_src_core(mock_core: MagicMock, tmp_path: Path) -> Path:
    """Point a mocked CORE at tmp_path trees for copy_src_tree; return src dir."""
    src_path = tmp_path / "src"
    src_path.mkdir()
    build_path = tmp_path / "build"
    build_path.mkdir()
    mock_core.relative_src_path.side_effect = src_path.joinpath
    mock_core.relative_build_path.side_effect = build_path.joinpath
    mock_core.defines = []
    mock_core.config_hash = 0xDEADBEEF
    mock_core.comment = ""
    mock_core.target_platform = "test_platform"
    mock_core.config = {}
    return src_path


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
def test_copy_src_tree_skips_unchanged_non_source_resource(
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """A non-source resource is ignored by the tree walk and copied only once."""
    src_path = _setup_copy_src_core(mock_core, tmp_path)
    resource_src = tmp_path / "data.txt"
    resource_src.write_text("payload")

    @contextmanager
    def _path() -> Any:
        yield resource_src

    resource = MagicMock()
    resource.package = "esphome.components.foo"
    resource.resource = "data.txt"
    resource.path = _path
    component = MagicMock()
    component.resources = [resource]
    mock_iter_components.return_value = [("foo", component)]

    with patch("esphome.writer.importlib.import_module", side_effect=AttributeError):
        copy_src_tree()
        copy_src_tree()

    copied = src_path / "esphome" / "components" / "foo" / "data.txt"
    assert copied.read_text() == "payload"


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
def test_copy_src_tree_calls_platform_copy_files(
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """The target platform module's copy_files hook is invoked."""
    _setup_copy_src_core(mock_core, tmp_path)
    mock_iter_components.return_value = []

    with patch("esphome.writer.importlib.import_module") as mock_import:
        copy_src_tree()

    mock_import.assert_called_once_with("esphome.components.test_platform")
    mock_import.return_value.copy_files.assert_called_once_with()


def test_generate_version_h_rejects_unparseable_version() -> None:
    """An unparseable version string raises a clear error."""
    from esphome.writer import generate_version_h

    with (
        patch("esphome.writer.__version__", "not-a-version"),
        pytest.raises(EsphomeError, match="Could not parse version not-a-version"),
    ):
        generate_version_h()


@patch("esphome.writer.CORE")
def test_clean_build_full_without_build_path(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """full=True with no build path set only clears the idedata caches."""
    mock_core.build_path = None
    mock_core.name = "test"
    mock_core.relative_internal_path.side_effect = tmp_path.joinpath
    idedata_cache = tmp_path / "idedata" / "test.json"
    idedata_cache.parent.mkdir()
    idedata_cache.write_text("{}")

    clean_build(clear_pio_cache=False, full=True)

    assert not idedata_cache.exists()


@pytest.mark.parametrize(
    "yaml_text",
    ["- just\n- a list\n", "esphome: not-a-dict\n"],
)
def test_get_custom_build_dir_ignores_non_mapping(
    tmp_path: Path, yaml_text: str
) -> None:
    """YAML that is not a mapping, or has a non-mapping esphome key, has no build dir."""
    from esphome.writer import _get_custom_build_dir

    yaml_file = tmp_path / "test.yaml"
    yaml_file.write_text(yaml_text)

    assert _get_custom_build_dir(yaml_file, tmp_path / ".esphome") is None


@patch("esphome.writer.CORE")
def test_clean_all_includes_ha_addon_and_data_dir_env(
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """clean_all cleans the add-on data dir and ESPHOME_DATA_DIR when set."""
    config_dir = tmp_path / "config"
    config_dir.mkdir()
    env_data = tmp_path / "env_data"
    env_data.mkdir()
    (env_data / "leftover.txt").write_text("x")

    real_is_dir = Path.is_dir

    def _is_dir(self: Path) -> bool:
        # Never touch a real /data on the machine running the tests
        return False if self == Path("/data") else real_is_dir(self)

    with (
        patch("esphome.writer.is_ha_addon", return_value=True),
        patch.object(Path, "is_dir", _is_dir),
        patch.dict(os.environ, {"ESPHOME_DATA_DIR": str(env_data)}),
    ):
        clean_all([str(config_dir)])

    assert env_data.exists()
    assert not (env_data / "leftover.txt").exists()


@patch("esphome.writer.clean_cmake_cache")
@patch("esphome.writer.clean_build")
@patch("esphome.writer.StorageJSON")
@patch("esphome.writer.storage_path")
@patch("esphome.writer.CORE")
def test_update_storage_json_saves_without_cleaning_for_minor_change(
    mock_core: MagicMock,
    mock_storage_path: MagicMock,
    mock_storage_json_class: MagicMock,
    mock_clean_build: MagicMock,
    mock_clean_cmake_cache: MagicMock,
    create_storage: Callable[..., StorageJSON],
) -> None:
    """A change that needs no cleaning is saved without any clean."""
    mock_core.config = None
    mock_storage_path.return_value = "/test/path"
    old_storage = create_storage(friendly_name="Old")
    new_storage = create_storage(friendly_name="New")
    new_storage.save = MagicMock()
    mock_storage_json_class.load.return_value = old_storage
    mock_storage_json_class.from_esphome_core.return_value = new_storage

    update_storage_json()

    mock_clean_build.assert_not_called()
    mock_clean_cmake_cache.assert_not_called()
    new_storage.save.assert_called_once_with("/test/path")


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_writes_word_only_features(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
) -> None:
    """The writer generates the word-only features header and keeps the last decision."""
    _setup_build_info_mocks(mock_core, mock_iter_components, mock_walk_files, tmp_path)
    header = tmp_path / "src" / "esphome" / "core" / "word_only_features.h"
    _run_copy_src_tree()
    assert "#define" not in header.read_text()

    word_only_features.add_feature("USE_TEST_FEATURE", 100)
    _run_copy_src_tree()
    assert "#define USE_TEST_FEATURE" in header.read_text()
    header.write_text("// USE_TEST_FEATURE: off\n")
    _run_copy_src_tree()
    assert "#define USE_TEST_FEATURE" not in header.read_text()


@patch("esphome.writer.CORE")
@patch("esphome.writer.iter_components")
@patch("esphome.writer.walk_files")
def test_copy_src_tree_warns_on_an_unreadable_word_only_features_header(
    mock_walk_files: MagicMock,
    mock_iter_components: MagicMock,
    mock_core: MagicMock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A damaged header is replaced, with a warning, and every feature starts on again."""
    _setup_build_info_mocks(mock_core, mock_iter_components, mock_walk_files, tmp_path)
    header = tmp_path / "src" / "esphome" / "core" / "word_only_features.h"
    header.write_bytes(b"// USE_TEST_FEATURE: off\n\xff\xfe")
    word_only_features.add_feature("USE_TEST_FEATURE", 100)
    with caplog.at_level(logging.WARNING):
        _run_copy_src_tree()
    assert "#define USE_TEST_FEATURE" in header.read_text()
    assert any("word_only_features.h" in r.message for r in caplog.records)
