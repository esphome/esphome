"""
ESPHome Unittests
~~~~~~~~~~~~~~~~~

Configuration file for unit tests.

If adding unit tests ensure that they are fast. Slower integration tests should
not be part of a unit test suite.

"""

from collections.abc import Callable, Generator
import os
from pathlib import Path
import sys
from unittest.mock import Mock, patch

from hypothesis import settings
import pytest

from esphome import yaml_util
from esphome.core import CORE
from esphome.espidf import toolchain

here = Path(__file__).parent

# Configure location of package root
package_root = here.parent.parent
sys.path.insert(0, package_root.as_posix())

# No per-example deadline: a loaded CI runner trips it, and HealthCheck.too_slow then
# allows 30 s of generation instead of 1 s (5 x the deadline, at least 1 s)
settings.register_profile("esphome", deadline=None)
settings.load_profile("esphome")


@pytest.fixture(autouse=True)
def _no_idf_install(monkeypatch: pytest.MonkeyPatch) -> None:
    """Fail any test that would install ESP-IDF for real.

    An unmocked ``_get_idf_env`` reaches ``check_esp_idf_install``, which
    downloads the framework on a bare CI runner (minutes on Windows). The
    install path's own tests call it through ``esphome.espidf.framework``.
    """

    def refuse(*args: object, **kwargs: object) -> None:
        raise AssertionError("test would install ESP-IDF; mock _get_idf_env")

    monkeypatch.setattr(toolchain, "check_esp_idf_install", refuse)


@pytest.fixture(autouse=True)
def reset_core():
    """Reset CORE after each test."""
    yield
    CORE.reset()
    CORE.testing_mode = False  # reset() leaves it, so a test enabling it would leak


@pytest.fixture(autouse=True)
def clear_yaml_secrets() -> Generator[None]:
    """Isolate the yaml_util secrets registry between tests."""
    yaml_util._SECRET_VALUES.clear()
    yaml_util._SECRET_CACHE.clear()
    yaml_util._LOADED_SECRET_NAMES.clear()
    yield
    yaml_util._SECRET_VALUES.clear()
    yaml_util._SECRET_CACHE.clear()
    yaml_util._LOADED_SECRET_NAMES.clear()


@pytest.fixture
def fixture_path() -> Path:
    """
    Location of all fixture files.
    """
    return here / "fixtures"


@pytest.fixture
def probe_env() -> dict[str, str]:
    """Environment for running fixture probe scripts as subprocesses.

    Running a script file drops the cwd from sys.path, so prepend the
    repo root for the child.
    """
    python_path = str(package_root)
    if ambient := os.environ.get("PYTHONPATH"):
        python_path = os.pathsep.join((python_path, ambient))
    return os.environ | {"PYTHONPATH": python_path}


@pytest.fixture
def setup_core(tmp_path: Path) -> Path:
    """Set up CORE with test paths."""
    CORE.config_path = tmp_path / "test.yaml"
    return tmp_path


@pytest.fixture
def mock_check_permissions() -> Generator[Mock]:
    """Mock check_permissions for testing."""
    with (
        patch("esphome.__main__.check_permissions") as mock,
        patch("esphome.cli.upload.check_permissions", mock),
    ):
        yield mock


@pytest.fixture
def mock_upload_using_esptool() -> Generator[Mock]:
    """Mock upload_using_esptool for testing."""
    with patch("esphome.cli.upload.upload_using_esptool") as mock:
        yield mock


@pytest.fixture
def mock_get_port_type() -> Generator[Mock]:
    """Mock get_port_type for testing."""
    with (
        patch("esphome.__main__.get_port_type") as mock,
        patch("esphome.cli.upload.get_port_type", mock),
    ):
        yield mock


@pytest.fixture
def mock_run_ota() -> Generator[Mock]:
    """Mock espota2.run_ota for testing."""
    with patch("esphome.espota2.run_ota") as mock:
        yield mock


@pytest.fixture
def mock_run_web_server_ota() -> Generator[Mock]:
    """Mock web_server_ota.run_ota for testing."""
    with patch("esphome.web_server_ota.run_ota") as mock:
        yield mock


@pytest.fixture
def mock_mqtt_get_ip() -> Generator[Mock]:
    """Mock mqtt_get_ip for testing."""
    with patch("esphome.__main__.mqtt_get_ip") as mock:
        yield mock


@pytest.fixture
def mock_write_file_if_changed() -> Generator[Mock, None, None]:
    """Mock write_file_if_changed for storage_json."""
    with patch("esphome.storage_json.write_file_if_changed") as mock:
        yield mock


@pytest.fixture
def mock_copy_file_if_changed() -> Generator[Mock, None, None]:
    """Mock copy_file_if_changed for core.config."""
    with patch("esphome.core.config.copy_file_if_changed") as mock:
        mock.return_value = True
        yield mock


@pytest.fixture
def mock_run_platformio_cli() -> Generator[Mock, None, None]:
    """Mock run_platformio_cli for platformio toolchain."""
    with patch("esphome.platformio.toolchain.run_platformio_cli") as mock:
        yield mock


@pytest.fixture
def mock_run_platformio_cli_run() -> Generator[Mock, None, None]:
    """Mock run_platformio_cli_run for platformio toolchain."""
    with patch("esphome.platformio.toolchain.run_platformio_cli_run") as mock:
        yield mock


@pytest.fixture
def mock_esp32_decode_pc() -> Generator[Mock, None, None]:
    """Mock _decode_pc for esp32."""
    with patch("esphome.components.esp32._decode_pc") as mock:
        yield mock


@pytest.fixture
def mock_esp8266_decode_pc() -> Generator[Mock, None, None]:
    """Mock _decode_pc for esp8266."""
    with patch("esphome.components.esp8266._decode_pc") as mock:
        yield mock


@pytest.fixture
def mock_run_external_process() -> Generator[Mock, None, None]:
    """Mock run_external_process for platformio toolchain."""
    with patch("esphome.platformio.toolchain.run_external_process") as mock:
        yield mock


@pytest.fixture
def mock_run_git_command() -> Generator[Mock, None, None]:
    """Mock run_git_command for git module."""
    with patch("esphome.git.run_git_command") as mock:
        yield mock


@pytest.fixture
def mock_subprocess_run() -> Generator[Mock, None, None]:
    """Mock subprocess.run for testing."""
    with patch("subprocess.run") as mock:
        yield mock


@pytest.fixture
def mock_get_idedata() -> Generator[Mock, None, None]:
    """Mock get_idedata for platformio toolchain."""
    with patch("esphome.platformio.toolchain.get_idedata") as mock:
        yield mock


@pytest.fixture
def mock_get_component() -> Generator[Mock, None, None]:
    """Mock get_component for config module."""
    with patch("esphome.config.get_component") as mock:
        yield mock


@pytest.fixture
def held_lock() -> Callable[..., Callable[..., None]]:
    """Factory for a ``FileLock.acquire`` fake held by another downloader.

    Each poll writes the next chunk to ``part`` (or runs it, for a callable)
    and raises ``Timeout``; when the chunks run out the part is removed,
    ``land()`` runs, and the acquire succeeds (also for any later job, so
    ``land`` must be idempotent).
    """
    from filelock import Timeout

    def make(
        part: Path,
        chunks: list[bytes | Callable[[], None]],
        land: Callable[[], None],
    ) -> Callable[..., None]:
        polls = iter(chunks)

        def acquire(*args, **kwargs) -> None:
            try:
                chunk = next(polls)
            except StopIteration:
                part.unlink(missing_ok=True)
                land()
                return
            if callable(chunk):
                chunk()
            else:
                part.parent.mkdir(parents=True, exist_ok=True)
                part.write_bytes(chunk)
            raise Timeout("held")

        return acquire

    return make


@pytest.fixture(autouse=True)
def _default_pch_knobs(monkeypatch: pytest.MonkeyPatch) -> None:
    """The knob changes what the generators emit: no ambient value, and on,
    so the Windows runner asks no compiler."""
    monkeypatch.setenv("ESPHOME_PCH_ENABLE", "1")


@pytest.fixture(autouse=True)
def _no_ambient_ccache(monkeypatch: pytest.MonkeyPatch) -> None:
    """The ccache on this machine does not decide the pch, and no cached
    ccache probe crosses tests."""
    from esphome.build_helpers import ccache, pch

    monkeypatch.setattr(pch, "ccache_breaks_pch", lambda: False)
    ccache._ccache_probe.cache_clear()
    ccache._ccache_too_old_for_pch.cache_clear()


@pytest.fixture
def windows_gcc_rule(monkeypatch: pytest.MonkeyPatch) -> None:
    """Windows host, knob unset: the compiler version decides."""
    from esphome.build_helpers import pch

    monkeypatch.delenv("ESPHOME_PCH_ENABLE")
    monkeypatch.setattr(pch.sys, "platform", "win32")
