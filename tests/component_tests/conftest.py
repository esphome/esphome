"""Fixtures for component tests."""

from __future__ import annotations

from collections.abc import Callable, Collection, Generator
from pathlib import Path
import sys
from typing import Any
from unittest import mock

import pytest

from esphome import config, final_validate
from esphome.const import (
    KEY_CORE,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    PlatformFramework,
)
from esphome.types import ConfigType
from esphome.util import OrderedDict

# Add package root to python path
here = Path(__file__).parent
package_root = here.parent.parent
sys.path.insert(0, package_root.as_posix())

from esphome.__main__ import generate_cpp_contents  # noqa: E402
from esphome.config import Config, read_config  # noqa: E402
from esphome.core import CORE  # noqa: E402

from .types import SetCoreConfigCallable  # noqa: E402


@pytest.fixture(scope="package", autouse=True)
def idf_tools_in_tmp(tmp_path_factory: pytest.TempPathFactory) -> Generator[Path]:
    """Point the machine-wide ESP-IDF tools path at a temporary directory, so
    codegen that installs files there (the esp32 PSA header) stays out of the
    real cache. Package scope covers module-scoped codegen fixtures and ends
    with the component tests, before any other test package runs."""
    idf_tools = tmp_path_factory.mktemp("idf")
    with mock.patch(
        "esphome.espidf.framework.get_idf_tools_path", return_value=idf_tools
    ):
        yield idf_tools


@pytest.fixture(autouse=True)
def config_path(request: pytest.FixtureRequest) -> Generator[None]:
    """Set CORE.config_path to the component's config directory and reset it after the test."""
    original_path = CORE.config_path
    config_dir = Path(request.fspath).parent / "config"

    # Check if config directory exists, if not use parent directory
    if config_dir.exists():
        # Set config_path to a dummy yaml file in the config directory
        # This ensures CORE.config_dir points to the config directory
        CORE.config_path = config_dir / "dummy.yaml"
    else:
        CORE.config_path = Path(request.fspath).parent / "dummy.yaml"

    yield
    CORE.config_path = original_path


@pytest.fixture(autouse=True)
def reset_core() -> Generator[None]:
    """Reset CORE after each test."""
    yield
    CORE.reset()
    CORE.testing_mode = False  # reset() leaves it, so a test enabling it would leak


@pytest.fixture(autouse=True)
def reset_full_config() -> Generator[None]:
    """Give each test a clean final-validate config and restore it after."""
    token = final_validate.full_config.set(Config())
    yield
    final_validate.full_config.reset(token)


@pytest.fixture
def set_core_config() -> Generator[SetCoreConfigCallable]:
    """Fixture to set up the core configuration for tests."""

    def setter(
        platform_framework: PlatformFramework,
        /,
        *,
        core_data: ConfigType | None = None,
        platform_data: ConfigType | None = None,
        full_config: dict[str, ConfigType] | Config | None = None,
    ) -> None:
        platform, framework = platform_framework.value

        # Set base core configuration
        CORE.data[KEY_CORE] = {
            KEY_TARGET_PLATFORM: platform.value,
            KEY_TARGET_FRAMEWORK: framework.value,
        }

        # Update with any additional core data
        if core_data:
            CORE.data[KEY_CORE].update(core_data)

        # Set platform-specific data
        if platform_data:
            CORE.data[platform.value] = platform_data

        config.path_context.set([])
        # Production always installs a Config (a FinalValidateConfig), never a plain dict.
        if not isinstance(full_config, Config):
            full = Config()
            full.update(full_config or {})
            full_config = full
        final_validate.full_config.set(full_config)

    yield setter


@pytest.fixture
def set_component_config() -> Callable[[str, Any], None]:
    """
    Fixture to set a component configuration in the mock config.
    This must be used after the core configuration has been set up.
    """

    def setter(name: str, value: Any) -> None:
        final_validate.full_config.get()[name] = value

    return setter


@pytest.fixture
def choose_variant_with_pins() -> Generator[Callable[[list], None]]:
    """Set the ESP32 variant to the first one on which all internal pins are valid.

    For ESP32 only, since the other platforms do not have variants. The core
    configuration must already have been set up for an ESP32 target.
    Pins supplied by external components are validated by the caller's component
    schema and do not affect ESP32 variant selection.
    Using local imports to avoid importing when ESP32 is not the target.
    """
    from esphome import config_validation as cv
    from esphome.components.esp32 import KEY_ESP32, KEY_VARIANT, VARIANTS
    from esphome.components.esp32.gpio import validate_gpio_pin
    from esphome.const import CONF_INPUT, CONF_OUTPUT
    from esphome.pins import PIN_SCHEMA_REGISTRY, gpio_pin_schema

    def chooser(pins: list, variants: Collection[str] | None = None) -> None:
        # A model can name the variants it is on; only those are tried, in the usual order
        for variant in (v for v in VARIANTS if not variants or v in variants):
            try:
                CORE.data[KEY_ESP32][KEY_VARIANT] = variant
                for pin in pins:
                    if pin is not None:
                        # Pins provided by external components do not constrain
                        # the ESP32 variant. Their own schemas are exercised by
                        # the component configuration test.
                        if (
                            isinstance(pin, dict)
                            and PIN_SCHEMA_REGISTRY.get_key(pin) != CORE.target_platform
                        ):
                            continue
                        pin = gpio_pin_schema(
                            {
                                CONF_INPUT: True,
                                CONF_OUTPUT: True,
                            },
                            internal=True,
                        )(pin)
                        validate_gpio_pin(pin)
                return
            except cv.Invalid:
                continue
        raise cv.Invalid(
            f"No compatible variant found for pins: {', '.join(map(str, pins))}"
        )

    yield chooser


@pytest.fixture
def component_fixture_path(request: pytest.FixtureRequest) -> Callable[[str], Path]:
    """Return a function to get absolute paths relative to the component's fixtures directory."""

    def _get_path(file_name: str) -> Path:
        """Get the absolute path of a file relative to the component's fixtures directory."""
        return (Path(request.fspath).parent / "fixtures" / file_name).absolute()

    return _get_path


@pytest.fixture
def component_config_path(request: pytest.FixtureRequest) -> Callable[[str], Path]:
    """Return a function to get absolute paths relative to the component's config directory."""

    def _get_path(file_name: str) -> Path:
        """Get the absolute path of a file relative to the component's config directory."""
        return (Path(request.fspath).parent / "config" / file_name).absolute()

    return _get_path


@pytest.fixture
def generate_main() -> Generator[Callable[[str | Path], str]]:
    """Generates the C++ main.cpp from a given yaml file and returns it in string form."""

    def generator(path: str | Path) -> str:
        CORE.config_path = Path(path)
        CORE.config = read_config({})
        generate_cpp_contents(CORE.config)
        return CORE.cpp_global_section + CORE.cpp_main_section

    yield generator


@pytest.fixture
def generate_defines(
    tmp_path: Path, generate_main: Callable[[str | Path], str]
) -> Callable[[str], set[str]]:
    """Generate an ESP8266 config with the given YAML body and return the names of its defines."""

    def generator(body: str) -> set[str]:
        path = tmp_path / "test.yaml"
        path.write_text(
            "esphome:\n  name: test\nesp8266:\n  board: d1_mini\nlogger:\n" + body
        )
        generate_main(path)
        return {define.name for define in CORE.defines}

    return generator


@pytest.fixture
def mock_clone_or_update() -> Generator[Any]:
    """Mock git.clone_or_update for testing."""
    with mock.patch("esphome.git.clone_or_update") as mock_func:
        # Default return value
        mock_func.return_value = (Path("/tmp/test"), None)
        yield mock_func


@pytest.fixture
def mock_load_yaml() -> Generator[Any]:
    """Mock yaml_util.load_yaml for testing."""

    with mock.patch("esphome.yaml_util.load_yaml") as mock_func:
        # Default return value
        mock_func.return_value = OrderedDict({"sensor": []})
        yield mock_func


@pytest.fixture
def mock_install_meta_finder() -> Generator[Any]:
    """Mock loader.install_meta_finder for testing."""
    with mock.patch("esphome.loader.install_meta_finder") as mock_func:
        yield mock_func
