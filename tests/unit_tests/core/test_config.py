"""Unit tests for core config functionality including areas and devices."""

from collections.abc import Callable
import os
from pathlib import Path
from typing import Any
from unittest.mock import MagicMock, Mock, patch

import pytest

from esphome import config_validation as cv, core
import esphome.codegen as cg
from esphome.components.esp32.const import KEY_TASK_WDT_TIMEOUT_MS
from esphome.components.safe_mode import to_code as safe_mode_to_code
from esphome.const import (
    CONF_AREA,
    CONF_AREAS,
    CONF_BUILD_PATH,
    CONF_DEBUG_SCHEDULER,
    CONF_DEVICES,
    CONF_ESPHOME,
    CONF_FRIENDLY_NAME,
    CONF_INCLUDES,
    CONF_INCLUDES_C,
    CONF_NAME,
    CONF_NAME_ADD_MAC_SUFFIX,
    KEY_CORE,
    KEY_ESP32,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    Toolchain,
)
from esphome.core import CORE, ID, KEY_CONTROLLER_REGISTRY_CONTROLLERS, config
from esphome.core.config import (
    CONF_FRIENDLY_NAME_SEPARATOR,
    CONF_LOOP_INTERVAL,
    CONF_RELATION,
    CONF_SUSPEND_LOOP,
    DEFAULT_LOOP_INTERVAL,
    DEVICE_RELATIONS,
    NO_LIMIT_MS,
    SBOM_SCHEMA,
    SHARED_DEVICE_RELATION_DEFINES,
    Area,
    debug_scheduler_enabled,
    get_loop_interval,
    loop_wdt_limits_ms,
    make_app_name_cpp,
    preload_core_config,
    suspend_loop_enabled,
    valid_include,
    valid_project_name,
    validate_area_config,
    validate_friendly_name_with_suffix,
    validate_hostname,
)
from esphome.cpp_generator import ExternTableDefinitionExpression
import esphome.final_validate as fv

from .common import load_config_from_fixture, load_config_from_yaml

FIXTURES_DIR = Path(__file__).parent.parent / "fixtures" / "core" / "config"


@pytest.fixture
def mock_cg_with_include_capture() -> tuple[Mock, list[str]]:
    """Mock code generation with include capture."""
    includes_added: list[str] = []

    with patch("esphome.core.config.cg") as mock_cg:
        mock_raw_statement = MagicMock()

        def capture_include(text: str) -> MagicMock:
            includes_added.append(text)
            return mock_raw_statement

        mock_cg.RawStatement.side_effect = capture_include
        yield mock_cg, includes_added


def test_validate_area_config_with_string() -> None:
    """Test that string area config is converted to structured format."""
    result = validate_area_config("Living Room")

    assert isinstance(result, dict)
    assert "id" in result
    assert "name" in result
    assert result["name"] == "Living Room"
    assert isinstance(result["id"], core.ID)
    assert result["id"].is_declaration
    assert not result["id"].is_manual


def test_validate_area_config_with_dict() -> None:
    """Test that structured area config passes through unchanged."""
    area_id = cv.declare_id(Area)("test_area")
    input_config: dict[str, Any] = {
        "id": area_id,
        "name": "Test Area",
    }

    result = validate_area_config(input_config)

    assert result == input_config
    assert result["id"] == area_id
    assert result["name"] == "Test Area"


def test_device_with_valid_area_id(yaml_file: Callable[[str], str]) -> None:
    """Test that device with valid area_id works correctly."""
    result = load_config_from_fixture(yaml_file, "valid_area_device.yaml", FIXTURES_DIR)
    assert result is not None

    esphome_config = result["esphome"]

    # Verify areas were parsed correctly
    assert CONF_AREAS in esphome_config
    areas = esphome_config[CONF_AREAS]
    assert len(areas) == 1
    assert areas[0]["id"].id == "bedroom_area"
    assert areas[0]["name"] == "Bedroom"

    # Verify devices were parsed correctly
    assert CONF_DEVICES in esphome_config
    devices = esphome_config[CONF_DEVICES]
    assert len(devices) == 1
    assert devices[0]["id"].id == "test_device"
    assert devices[0]["name"] == "Test Device"
    assert devices[0]["area_id"].id == "bedroom_area"


def test_multiple_areas_and_devices(yaml_file: Callable[[str], str]) -> None:
    """Test multiple areas and devices configuration."""
    result = load_config_from_fixture(
        yaml_file, "multiple_areas_devices.yaml", FIXTURES_DIR
    )
    assert result is not None

    esphome_config = result["esphome"]

    # Verify main area
    assert CONF_AREA in esphome_config
    main_area = esphome_config[CONF_AREA]
    assert main_area["id"].id == "main_area"
    assert main_area["name"] == "Main Area"

    # Verify additional areas
    assert CONF_AREAS in esphome_config
    areas = esphome_config[CONF_AREAS]
    assert len(areas) == 2
    area_ids = {area["id"].id for area in areas}
    assert area_ids == {"area1", "area2"}

    # Verify devices
    assert CONF_DEVICES in esphome_config
    devices = esphome_config[CONF_DEVICES]
    assert len(devices) == 3

    # Check device-area associations
    device_area_map = {dev["id"].id: dev["area_id"].id for dev in devices}
    assert device_area_map == {
        "device1": "main_area",
        "device2": "area1",
        "device3": "area2",
    }


@pytest.mark.asyncio
@pytest.mark.filterwarnings("ignore::RuntimeWarning")
@pytest.mark.parametrize(
    ("fixture", "expected_area"),
    [
        ("legacy_string_area.yaml", "Living Room"),
        ("multiple_areas_devices.yaml", "Main Area"),
    ],
)
async def test_core_area_recorded_at_config_load(
    yaml_file: Callable[[str], Path],
    fixture: str,
    expected_area: str,
) -> None:
    """The node's area name is recorded on CORE for StorageJSON.

    It must be set during config load (preload_core_config), not deferred to
    to_code(): storage.json is written before to_code() runs, so a late
    assignment left the area as null in storage.json (regression #17218).
    """
    result = load_config_from_fixture(yaml_file, fixture, FIXTURES_DIR)
    assert result is not None
    # Recorded already at config-load time, before any code generation.
    assert CORE.area == expected_area

    with (
        patch("esphome.core.config.cg") as mock_cg,
        patch("esphome.core.config.app_lists"),
    ):
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda *args, **kwargs: MagicMock()
        await config.to_code(result[CONF_ESPHOME])

    assert CORE.area == expected_area


@pytest.mark.asyncio
async def test_app_is_default_initialized(
    yaml_file: Callable[[str], Path],
) -> None:
    """App is constructed with `new (&App) Application`, no parentheses.

    `Application()` would value-initialize and memset the whole object into
    storage that is already zero."""
    result = load_config_from_fixture(yaml_file, "valid_area_device.yaml", FIXTURES_DIR)
    assert result is not None

    with (
        patch("esphome.core.config.cg") as mock_cg,
        patch("esphome.core.config.app_lists"),
    ):
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda *args, **kwargs: MagicMock()
        await config.to_code(result[CONF_ESPHOME])

    raw_expressions = [c.args[0] for c in mock_cg.RawExpression.call_args_list]
    assert "new (&App) Application" in raw_expressions
    assert "new (&App) Application()" not in raw_expressions


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("toolchain", "expected"),
    [
        (Toolchain.PLATFORMIO, True),
        (Toolchain.ESP_IDF, False),
        (Toolchain.SDK_NRF, False),
    ],
)
async def test_no_exceptions_flag_skipped_on_native_cmake_builds(
    yaml_file: Callable[[str], Path],
    toolchain: Toolchain,
    expected: bool,
) -> None:
    """Native ESP-IDF and Zephyr drop -fno-exceptions from build_flags and
    set it themselves, so core does not add it there."""
    result = load_config_from_fixture(yaml_file, "valid_area_device.yaml", FIXTURES_DIR)
    assert result is not None
    CORE.toolchain = toolchain

    with (
        patch("esphome.core.config.cg") as mock_cg,
        patch("esphome.core.config.app_lists"),
    ):
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda *args, **kwargs: MagicMock()
        await config.to_code(result[CONF_ESPHOME])

    flags = [c.args[0] for c in mock_cg.add_build_flag.call_args_list]
    assert ("-fno-exceptions" in flags) is expected


def test_config_load_without_area_clears_stale_core_area(
    yaml_file: Callable[[str], Path],
) -> None:
    """A config without an area must not inherit a stale CORE.area.

    preload_core_config assigns CORE.area unconditionally, so the area from a
    previous load in a long-running process cannot leak into a config that
    omits it.
    """
    CORE.area = "Stale Area From Previous Load"
    result = load_config_from_fixture(
        yaml_file, "device_without_area.yaml", FIXTURES_DIR
    )
    assert result is not None
    assert CORE.area is None


def test_legacy_string_area(
    yaml_file: Callable[[str], str], caplog: pytest.LogCaptureFixture
) -> None:
    """Test legacy string area configuration with deprecation warning."""
    result = load_config_from_fixture(
        yaml_file, "legacy_string_area.yaml", FIXTURES_DIR
    )
    assert result is not None

    esphome_config = result["esphome"]

    # Verify the string was converted to structured format
    assert CONF_AREA in esphome_config
    area = esphome_config[CONF_AREA]
    assert isinstance(area, dict)
    assert area["name"] == "Living Room"
    assert isinstance(area["id"], core.ID)
    assert area["id"].is_declaration
    assert not area["id"].is_manual


def test_area_id_collision(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that duplicate area IDs are detected."""
    result = load_config_from_fixture(yaml_file, "area_id_collision.yaml", FIXTURES_DIR)
    assert result is None

    # Check for the specific error message in stdout
    captured = capsys.readouterr()
    # Exact duplicates are now caught by IDPassValidationStep
    assert "ID duplicate_id redefined! Check esphome->area->id." in captured.out


@pytest.mark.parametrize(
    ("fixture", "expected_platform"),
    [
        ("suspend_loop_host.yaml", "host"),
        ("suspend_loop_rp2.yaml", "rp2"),
    ],
)
def test_suspend_loop_fail(
    yaml_file: Callable[[str], str],
    capsys: pytest.CaptureFixture[str],
    fixture: str,
    expected_platform: str,
) -> None:
    """Test that suspend_loop fails."""
    result = load_config_from_fixture(yaml_file, fixture, FIXTURES_DIR)
    assert result is None

    # Check for the specific error message in stdout
    captured = capsys.readouterr()
    assert (
        f"Suspend loop is not available on {expected_platform} platform" in captured.out
    )


def test_loop_interval_warn_esp32(
    yaml_file: Callable[[str], str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test that too high loop_interval prints warning."""
    result = load_config_from_fixture(
        yaml_file, "loop_interval_esp32.yaml", FIXTURES_DIR
    )
    assert result is not None

    assert (
        "loop_interval of 7s exceeds the 2400ms maximum sleep on this platform; the loop will still "
        "wake every 2400ms. Raise esp32.watchdog_timeout to sleep longer."
        in caplog.text
    )


def test_loop_interval_no_warn_esp32_watchdog_disabled(
    yaml_file: Callable[[str], str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """With the task watchdog disabled the loop sleep is not capped."""
    result = load_config_from_fixture(
        yaml_file, "loop_interval_esp32_watchdog_disabled.yaml", FIXTURES_DIR
    )
    assert result is not None

    assert "maximum sleep" not in caplog.text


@pytest.mark.parametrize("enabled", [False, True])
def test_debug_scheduler_enabled(enabled: bool) -> None:
    """Components ask core whether debug_scheduler is on instead of reading its config."""
    CORE.config = {CONF_ESPHOME: {CONF_DEBUG_SCHEDULER: enabled}}
    assert debug_scheduler_enabled() is enabled


@pytest.mark.parametrize("enabled", [False, True])
def test_suspend_loop_enabled(enabled: bool) -> None:
    """Components ask core whether suspend_loop is on instead of reading its config."""
    CORE.config = {CONF_ESPHOME: {CONF_SUSPEND_LOOP: enabled}}
    assert suspend_loop_enabled() is enabled


@pytest.mark.parametrize(
    ("esphome_config", "expected_ms"),
    [
        ({}, DEFAULT_LOOP_INTERVAL.total_milliseconds),
        ({CONF_LOOP_INTERVAL: cv.positive_time_period_milliseconds("100ms")}, 100),
    ],
)
def test_get_loop_interval(esphome_config: dict[str, Any], expected_ms: int) -> None:
    """The configured loop_interval, or Application's default when none is set."""
    token = fv.full_config.set({CONF_ESPHOME: esphome_config})
    try:
        assert get_loop_interval().total_milliseconds == expected_ms
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize(
    ("fixture", "interval", "max_loop"),
    [
        ("loop_interval_bk72xx.yaml", "5000ms", "4000"),
        ("loop_interval_nrf52.yaml", "700ms", "600"),
    ],
)
def test_loop_interval_warn(
    yaml_file: Callable[[str], str],
    caplog: pytest.LogCaptureFixture,
    fixture: str,
    interval: str,
    max_loop: str,
) -> None:
    """Test that too high loop_interval prints warning."""
    result = load_config_from_fixture(yaml_file, fixture, FIXTURES_DIR)
    assert result is not None

    assert (
        f"loop_interval of {interval} exceeds the {max_loop}ms maximum sleep on this platform; the loop will still "
        f"wake every {max_loop}ms." in caplog.text
    )


@pytest.mark.parametrize(
    ("platform", "watchdog_timeout", "expected"),
    [
        ("esp8266", None, (100, 0x68D7A3)),
        ("esp32", "5s", (1000, 2000)),
        ("esp32", "12s", (2400, 4800)),
        ("esp32", "0s", (NO_LIMIT_MS, NO_LIMIT_MS)),
        ("bk72xx", None, (2000, 4000)),
        ("host", None, (300, NO_LIMIT_MS)),
        ("rp2040", None, (300, 600)),
        ("nrf52", None, (300, 600)),
    ],
)
def test_loop_wdt_limits_ms(
    platform: str,
    watchdog_timeout: str | None,
    expected: tuple[int, int],
) -> None:
    """Each platform's watchdog feed interval and loop sleep cap."""
    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: platform}
    if watchdog_timeout is not None:
        # Recorded by esp32's set_core_data during validation
        CORE.data[KEY_ESP32] = {
            KEY_TASK_WDT_TIMEOUT_MS: cv.positive_time_period_seconds(
                watchdog_timeout
            ).total_milliseconds
        }
    assert loop_wdt_limits_ms() == expected


@pytest.mark.asyncio
@pytest.mark.filterwarnings("ignore::RuntimeWarning")
async def test_suspend_loop_and_loop_interval(
    yaml_file: Callable[[str], Path],
) -> None:
    """Test suspend_loop and loop_interval on esp32"""
    result = load_config_from_fixture(
        yaml_file, "suspend_loop_esp32.yaml", FIXTURES_DIR
    )
    assert result is not None

    esphome_config = result["esphome"]
    assert esphome_config.get(CONF_SUSPEND_LOOP)

    with patch("esphome.core.config.cg") as mock_cg:
        # Call through so the setter assertion below checks what is emitted.
        mock_cg.add_optional.side_effect = lambda setter, value: (
            None if value is None else setter(value)
        )
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda *args, **kwargs: MagicMock()
        await config.to_code(result[CONF_ESPHOME])

    mock_cg.add_define.assert_any_call("ESPHOME_SUSPEND_LOOP")
    mock_cg.add_define.assert_any_call("ESPHOME_DEBUG_SCHEDULER")
    mock_cg.add_define.assert_any_call("ESPHOME_WDT_FEED_INTERVAL_MS", 1200)
    mock_cg.add_define.assert_any_call("ESPHOME_LOOP_MAX_SLEEP_MS", 2400)
    mock_cg.App.set_loop_interval.assert_called_once_with(
        cv.TimePeriodMilliseconds(milliseconds=50)
    )


def test_device_without_area(yaml_file: Callable[[str], str]) -> None:
    """Test that devices without area_id work correctly."""
    result = load_config_from_fixture(
        yaml_file, "device_without_area.yaml", FIXTURES_DIR
    )
    assert result is not None

    esphome_config = result["esphome"]

    # Verify device was parsed
    assert CONF_DEVICES in esphome_config
    devices = esphome_config[CONF_DEVICES]
    assert len(devices) == 1

    device = devices[0]
    assert device["id"].id == "test_device"
    assert device["name"] == "Test Device"

    # Verify no area_id is present
    assert "area_id" not in device


def test_device_relation(yaml_file: Callable[[str], str]) -> None:
    """Test that device relation accepts via and child in any case."""
    result = load_config_from_fixture(yaml_file, "device_relation.yaml", FIXTURES_DIR)
    assert result is not None

    devices = result[CONF_ESPHOME][CONF_DEVICES]
    assert [device[CONF_RELATION] for device in devices] == ["via", "via", "child"]


def test_device_without_relation(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that a device without a relation fails validation."""
    result = load_config_from_fixture(
        yaml_file, "device_missing_relation.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert "'relation' is a required option" in captured.out


def test_device_with_invalid_relation(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that an unknown device relation fails validation."""
    result = load_config_from_fixture(
        yaml_file, "device_invalid_relation.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert "Unknown value 'parent', valid options are 'via', 'child'" in captured.out


def test_shared_device_relation_defines_cover_all_relations() -> None:
    """Every relation needs an entry, so a new one cannot silently report VIA."""
    assert SHARED_DEVICE_RELATION_DEFINES.keys() == DEVICE_RELATIONS.keys()


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("fixture", "expected_relations", "expected_define"),
    [
        ("device_relation.yaml", ["DEVICE_RELATION_CHILD"], "USE_DEVICE_RELATION"),
        ("device_child_only.yaml", [], "USE_DEVICE_RELATION_ALL_CHILD"),
        ("device_via_only.yaml", [], None),
    ],
)
async def test_device_relation_to_code(
    yaml_file: Callable[[str], Path],
    fixture: str,
    expected_relations: list[str],
    expected_define: str | None,
) -> None:
    """A shared relation becomes a define; only a mix needs per-device setters."""
    result = load_config_from_fixture(yaml_file, fixture, FIXTURES_DIR)
    assert result is not None

    with (
        patch("esphome.core.config.cg") as mock_cg,
        patch("esphome.core.config.app_lists"),
    ):
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda *args, **kwargs: MagicMock()
        await config.to_code(result[CONF_ESPHOME])

    set_relation = mock_cg.new_Pvariable.return_value.set_relation
    assert [
        str(c.args[0].enum_value).rsplit("::", 1)[-1]
        for c in set_relation.call_args_list
    ] == expected_relations
    relation_defines = [
        c.args[0]
        for c in mock_cg.add_define.call_args_list
        if c.args[0].startswith("USE_DEVICE_RELATION")
    ]
    assert relation_defines == ([expected_define] if expected_define else [])


def test_device_with_invalid_area_id(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that device with non-existent area_id fails validation."""
    result = load_config_from_fixture(
        yaml_file, "device_invalid_area.yaml", FIXTURES_DIR
    )
    assert result is None

    # Check for the specific error message in stdout
    captured = capsys.readouterr()
    assert (
        "Couldn't find ID 'nonexistent_area'. Please check you have defined an ID with that name in your configuration."
        in captured.out
    )


def test_device_id_hash_collision(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that device IDs with hash collisions are detected."""
    result = load_config_from_fixture(
        yaml_file, "device_id_collision.yaml", FIXTURES_DIR
    )
    assert result is None

    # Check for the specific error message about hash collision
    captured = capsys.readouterr()
    # The error message shows the ID that collides and includes the hash value
    assert (
        "Device ID 'd6ka' with hash 3082558663 collides with existing device ID 'test_2258'"
        in captured.out
    )


def test_area_id_hash_collision(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that area IDs with hash collisions are detected."""
    result = load_config_from_fixture(
        yaml_file, "area_id_hash_collision.yaml", FIXTURES_DIR
    )
    assert result is None

    # Check for the specific error message about hash collision
    captured = capsys.readouterr()
    # The error message shows the ID that collides and includes the hash value
    assert (
        "Area ID 'd6ka' with hash 3082558663 collides with existing area ID 'test_2258'"
        in captured.out
    )


def test_area_singular_hash_collision(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that area hash collisions between singular area: and areas: list are detected."""
    result = load_config_from_fixture(
        yaml_file, "area_singular_hash_collision.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert (
        "Area ID 'd6ka' with hash 3082558663 collides with existing area ID 'test_2258'"
        in captured.out
    )
    # Error path should point to 'areas' (where the colliding entry is), not 'area'
    assert "areas" in captured.out


def test_device_duplicate_id(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that duplicate device IDs are detected by IDPassValidationStep."""
    result = load_config_from_fixture(
        yaml_file, "device_duplicate_id.yaml", FIXTURES_DIR
    )
    assert result is None

    # Check for the specific error message from IDPassValidationStep
    captured = capsys.readouterr()
    assert "ID duplicate_device redefined!" in captured.out


def test_expander_pin_selected_by_address(yaml_file: Callable[[str], str]) -> None:
    """A pin provider hub with an omitted id can be selected by its address."""
    result = load_config_from_fixture(
        yaml_file, "expander_pin_by_address.yaml", FIXTURES_DIR
    )
    assert result is not None

    resolved = result["binary_sensor"][0]["pin"]["xl9535"]
    assert resolved.id == "xl9535_b"
    # Explicit selection criteria must survive strip_default_ids(), unlike a
    # plain omitted-id auto-pick.
    assert resolved.is_manual is True


def test_expander_pin_selected_by_address_no_match(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Selecting an address that matches no hub of that type fails clearly."""
    result = load_config_from_fixture(
        yaml_file, "expander_pin_by_address_no_match.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert (
        "Couldn't find a 'xl9535::XL9535Component' matching address=0x21. "
        "Are you missing a hub declaration, or is the address wrong?" in captured.out
    )


def test_expander_pin_selected_by_address_ambiguous(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Two hubs sharing the same address (e.g. on different buses) still need an id."""
    result = load_config_from_fixture(
        yaml_file, "expander_pin_by_address_ambiguous.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert (
        "Multiple 'xl9535::XL9535Component' instances match address=0x20: "
        "'xl9535_a', 'xl9535_b'. You must assign an explicit ID to the one you "
        "want to use." in captured.out
    )


def test_expander_pin_ambiguous_without_match_config(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Omitting both id and address with multiple hubs of the same type still
    falls back to the original "too many candidates" error."""
    result = load_config_from_fixture(
        yaml_file, "expander_pin_ambiguous_no_address.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert (
        "Too many candidates found for 'xl9535' type 'xl9535::XL9535Component' "
        "Some are 'xl9535_a', 'xl9535_b'" in captured.out
    )


def test_expander_pin_reuse_detected_across_reference_syntax(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """The same physical pin, reached once by explicit id and once by address,
    must still be flagged as reused -- reuse detection keys on the resolved
    provider id, not on which syntax was used to reference it."""
    result = load_config_from_fixture(
        yaml_file, "expander_pin_reuse_across_syntax.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert "Pin 5 is used in multiple places" in captured.out


def test_substitution_with_id(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that a ids coming from substitutions do not cause false positive ID redefinition."""
    load_config_from_fixture(
        yaml_file, "id_collision_with_substitution.yaml", FIXTURES_DIR
    )
    captured = capsys.readouterr()
    assert "ID some_switch_id redefined!" not in captured.out


def test_add_platform_defines_priority() -> None:
    """Test that _add_platform_defines runs after globals.

    This ensures the fix for issue #10431 where sensor counts were incorrect
    when lambdas were present. The function must run at a lower priority than
    globals (-100.0) to ensure all components (including those using globals
    in lambdas) have registered their entities before the count defines are
    generated.

    Regression test for https://github.com/esphome/esphome/issues/10431
    """
    # Import globals to check its priority
    from esphome.components.globals import to_code as globals_to_code

    # _add_platform_defines must run AFTER globals (lower priority number = runs later)
    assert config._add_platform_defines.priority < globals_to_code.priority, (
        f"_add_platform_defines priority ({config._add_platform_defines.priority}) must be lower than "
        f"globals priority ({globals_to_code.priority}) to fix issue #10431 (sensor count bug with lambdas)"
    )


def test_to_code_priority_above_safe_mode() -> None:
    """Test that core to_code emits the looping_components_ init before safe_mode.

    Regression test for https://github.com/esphome/esphome/issues/16262.
    safe_mode emits an `if (should_enter_safe_mode(...)) return;` line in main()
    at APPLICATION priority. The `App.looping_components_.init(...)` call must be
    emitted at a higher priority than APPLICATION so it lands in main() before
    the early return; otherwise the FixedVector is never sized when safe mode is
    active and loop() never runs (Wi-Fi never connects).
    """
    assert config.to_code.priority > safe_mode_to_code.priority, (
        f"core to_code priority ({config.to_code.priority}) must be greater than "
        f"safe_mode to_code priority ({safe_mode_to_code.priority}) so that "
        "App.looping_components_.init() is emitted before safe_mode's early return"
    )


@pytest.mark.asyncio
async def test_add_controller_registry_dispatch_without_controllers() -> None:
    """Nothing is emitted when no controller registered."""
    CORE.data.pop(KEY_CONTROLLER_REGISTRY_CONTROLLERS, None)

    await config._add_controller_registry_dispatch()

    assert "USE_CONTROLLER_REGISTRY" not in {d.name for d in CORE.defines}
    assert not [s for s in CORE.global_statements if "controller" in str(s)]


@pytest.mark.asyncio
async def test_add_controller_registry_dispatch_with_controllers() -> None:
    """Registered controllers become one tuple plus the dispatch include."""
    CORE.register_controller(cg.MockObj("api_apiserver_id"))
    CORE.register_controller(cg.MockObj("web_server_webserver_id"))

    await config._add_controller_registry_dispatch()

    assert "USE_CONTROLLER_REGISTRY" in {d.name for d in CORE.defines}
    statements = [str(s) for s in CORE.global_statements]
    assert "#include <tuple>" in statements
    assert (
        "static auto esphome_controllers() { return std::tuple{api_apiserver_id, web_server_webserver_id}; }"
        in statements
    )
    assert '#include "esphome/core/controller_dispatch.h"' in statements


def test_valid_include_with_angle_brackets() -> None:
    """Test valid_include accepts angle bracket includes."""
    assert valid_include("<ArduinoJson.h>") == "<ArduinoJson.h>"


def test_valid_include_with_valid_file(tmp_path: Path) -> None:
    """Test valid_include accepts valid include files."""
    CORE.config_path = tmp_path / "test.yaml"
    include_file = tmp_path / "include.h"
    include_file.touch()

    assert valid_include(str(include_file)) == str(include_file)


def test_valid_include_with_valid_directory(tmp_path: Path) -> None:
    """Test valid_include accepts valid directories."""
    CORE.config_path = tmp_path / "test.yaml"
    include_dir = tmp_path / "includes"
    include_dir.mkdir()

    assert valid_include(str(include_dir)) == str(include_dir)


def test_valid_include_invalid_extension(tmp_path: Path) -> None:
    """Test valid_include rejects files with invalid extensions."""
    CORE.config_path = tmp_path / "test.yaml"
    invalid_file = tmp_path / "file.txt"
    invalid_file.touch()

    with pytest.raises(cv.Invalid, match="Include has invalid file extension"):
        valid_include(str(invalid_file))


def test_includes_in_a_package_resolve_next_to_the_package(
    tmp_path: Path, yaml_file: Callable[[str], Path]
) -> None:
    """A package's includes resolve next to the package file (issue #14583)."""
    package_dir = tmp_path / "packages" / "helper"
    package_dir.mkdir(parents=True)
    (package_dir / "my_helper.h").write_text("#pragma once\n")
    (package_dir / "my_c_helper.h").write_text("#pragma once\n")
    (package_dir / "helper.yaml").write_text(
        "esphome:\n  includes:\n    - my_helper.h\n  includes_c:\n    - my_c_helper.h\n"
    )

    result = load_config_from_yaml(
        yaml_file,
        "esphome:\n"
        "  name: test\n"
        "host:\n"
        "packages:\n"
        "  - !include packages/helper/helper.yaml\n",
    )

    assert result is not None
    assert result[CONF_ESPHOME][CONF_INCLUDES] == [str(package_dir / "my_helper.h")]
    assert result[CONF_ESPHOME][CONF_INCLUDES_C] == [str(package_dir / "my_c_helper.h")]


@pytest.fixture(name="esp32_target")
def fixture_esp32_target() -> None:
    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: "esp32"}


@pytest.mark.usefixtures("esp32_target")
@pytest.mark.parametrize(
    "value",
    [
        {"supplier": "Acme Corp", "contact": "psirt@acme.example"},
        {"supplier": "Acme Corp", "url": "https://acme.example/security"},
        {
            "supplier": "Acme Corp",
            "contact": "psirt@acme.example",
            "url": "http://acme.example",
        },
    ],
)
def test_sbom_schema_valid(value: dict[str, str]) -> None:
    assert SBOM_SCHEMA(value) == value


@pytest.mark.usefixtures("esp32_target")
def test_sbom_schema_strips_supplier() -> None:
    config = SBOM_SCHEMA({"supplier": "  Acme Corp ", "contact": "a@b.c"})
    assert config["supplier"] == "Acme Corp"


@pytest.mark.usefixtures("esp32_target")
@pytest.mark.parametrize(
    ("value", "match"),
    [
        ({"supplier": "Acme Corp"}, "at least one of contact, url"),
        ({"supplier": "", "contact": "a@b.c"}, "must not be empty"),
        ({"supplier": "   ", "contact": "a@b.c"}, "must not be empty"),
        ({"supplier": "Acme\nCorp", "contact": "a@b.c"}, "line breaks"),
        ({"contact": "psirt@acme.example"}, "required key not provided"),
        ({"supplier": "Acme (EU)", "contact": "a@b.c"}, "parentheses"),
        ({"supplier": "Acme", "contact": "psirt"}, "email address"),
        ({"supplier": "Acme", "contact": "a b@c.d"}, "email address"),
        ({"supplier": "Acme", "url": "file:///security.txt"}, "http or https"),
        ({"supplier": "Acme", "url": "acme.example"}, "URL scheme"),
    ],
)
def test_sbom_schema_invalid(value: dict[str, str], match: str) -> None:
    """Values esp-idf-sbom would abort on are rejected during validation."""
    with pytest.raises(cv.Invalid, match=match):
        SBOM_SCHEMA(value)


@pytest.mark.parametrize("platform", ["esp8266", "rp2040", "bk72xx", "host"])
def test_sbom_schema_rejects_other_platforms(platform: str) -> None:
    """Only ESP32 builds use it, so elsewhere it must not look like it works."""
    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: platform}
    with pytest.raises(cv.Invalid, match=f"only used on ESP32, not on {platform}"):
        SBOM_SCHEMA({"supplier": "Acme Corp", "contact": "a@b.c"})


def test_valid_project_name_valid() -> None:
    """Test valid_project_name accepts valid project names."""
    assert valid_project_name("esphome.my_project") == "esphome.my_project"


def test_valid_project_name_no_namespace() -> None:
    """Test valid_project_name rejects names without namespace."""
    with pytest.raises(cv.Invalid, match="project name needs to have a namespace"):
        valid_project_name("my_project")


def test_valid_project_name_multiple_dots() -> None:
    """Test valid_project_name rejects names with multiple dots."""
    with pytest.raises(cv.Invalid, match="project name needs to have a namespace"):
        valid_project_name("esphome.my.project")


def test_validate_hostname_valid() -> None:
    """Test validate_hostname accepts valid hostnames."""
    config = {CONF_NAME: "my-device", CONF_NAME_ADD_MAC_SUFFIX: False}
    assert validate_hostname(config) == config


def test_validate_hostname_too_long() -> None:
    """Test validate_hostname rejects hostnames that are too long."""
    config = {
        CONF_NAME: "a" * 32,  # 32 chars, max is 31
        CONF_NAME_ADD_MAC_SUFFIX: False,
    }
    with pytest.raises(cv.Invalid, match="Hostnames can only be 31 characters long"):
        validate_hostname(config)


def test_validate_hostname_too_long_with_mac_suffix() -> None:
    """Test validate_hostname accounts for MAC suffix length."""
    config = {
        CONF_NAME: "a" * 25,  # 25 chars, max is 24 with MAC suffix
        CONF_NAME_ADD_MAC_SUFFIX: True,
    }
    with pytest.raises(cv.Invalid, match="Hostnames can only be 24 characters long"):
        validate_hostname(config)


def test_validate_hostname_with_underscore(caplog) -> None:
    """Test validate_hostname warns about underscores."""
    config = {CONF_NAME: "my_device", CONF_NAME_ADD_MAC_SUFFIX: False}
    assert validate_hostname(config) == config
    assert (
        "Using the '_' (underscore) character in the hostname is discouraged"
        in caplog.text
    )


def test_preload_core_config_basic(setup_core: Path) -> None:
    """Test preload_core_config sets basic CORE attributes."""
    config = {
        CONF_ESPHOME: {
            CONF_NAME: "test_device",
        },
        "esp32": {},
    }
    result = {}

    platform = preload_core_config(config, result)

    assert CORE.name == "test_device"
    assert platform == "esp32"
    assert KEY_CORE in CORE.data
    assert CONF_BUILD_PATH in config[CONF_ESPHOME]
    # Verify default build path is "build/<device_name>"
    build_path = config[CONF_ESPHOME][CONF_BUILD_PATH]
    assert build_path.endswith(str(Path("build") / "test_device"))


def test_preload_core_config_with_build_path(setup_core: Path) -> None:
    """Test preload_core_config uses provided build path."""
    config = {
        CONF_ESPHOME: {
            CONF_NAME: "test_device",
            CONF_BUILD_PATH: "/custom/build/path",
        },
        "esp8266": {},
    }
    result = {}

    platform = preload_core_config(config, result)

    assert config[CONF_ESPHOME][CONF_BUILD_PATH] == "/custom/build/path"
    assert platform == "esp8266"


def test_preload_core_config_env_build_path(setup_core: Path) -> None:
    """Test preload_core_config uses ESPHOME_BUILD_PATH env var."""
    config = {
        CONF_ESPHOME: {
            CONF_NAME: "test_device",
        },
        "rp2040": {},
    }
    result = {}

    with patch.dict(os.environ, {"ESPHOME_BUILD_PATH": "/env/build"}):
        platform = preload_core_config(config, result)

    assert CONF_BUILD_PATH in config[CONF_ESPHOME]
    assert "test_device" in config[CONF_ESPHOME][CONF_BUILD_PATH]
    # Verify it uses the env var path with device name appended
    build_path = config[CONF_ESPHOME][CONF_BUILD_PATH]
    expected_path = str(Path("/env/build") / "test_device")
    assert build_path == expected_path or build_path == expected_path.replace(
        "/", os.sep
    )
    assert platform == "rp2040"


def test_preload_core_config_no_platform(setup_core: Path) -> None:
    """Test preload_core_config raises when no platform is specified."""
    config = {
        CONF_ESPHOME: {
            CONF_NAME: "test_device",
        },
    }
    result = {}

    # Mock _is_target_platform to avoid expensive component loading
    with patch("esphome.core.config._is_target_platform") as mock_is_platform:
        # Return True for known platforms
        mock_is_platform.side_effect = lambda name: (
            name
            in [
                "esp32",
                "esp8266",
                "rp2040",
            ]
        )

        with pytest.raises(cv.Invalid, match="Platform missing"):
            preload_core_config(config, result)


def test_preload_core_config_multiple_platforms(setup_core: Path) -> None:
    """Test preload_core_config raises when multiple platforms are specified."""
    config = {
        CONF_ESPHOME: {
            CONF_NAME: "test_device",
        },
        "esp32": {},
        "esp8266": {},
    }
    result = {}

    # Mock _is_target_platform to avoid expensive component loading
    with patch("esphome.core.config._is_target_platform") as mock_is_platform:
        # Return True for known platforms
        mock_is_platform.side_effect = lambda name: (
            name
            in [
                "esp32",
                "esp8266",
                "rp2040",
            ]
        )

        with pytest.raises(cv.Invalid, match="Found multiple target platform blocks"):
            preload_core_config(config, result)


def test_include_file_header(tmp_path: Path, mock_copy_file_if_changed: Mock) -> None:
    """Test include_file adds include statement for header files."""
    src_file = tmp_path / "source.h"
    src_file.write_text("// Header content")

    CORE.build_path = tmp_path / "build"

    with patch("esphome.core.config.cg") as mock_cg:
        # Mock RawStatement to capture the text
        mock_raw_statement = MagicMock()
        mock_raw_statement.text = ""

        def raw_statement_side_effect(text):
            mock_raw_statement.text = text
            return mock_raw_statement

        mock_cg.RawStatement.side_effect = raw_statement_side_effect

        config.include_file(src_file, Path("test.h"))

        mock_copy_file_if_changed.assert_called_once()
        mock_cg.add_global.assert_called_once()
        # Check that include statement was added
        assert '#include "test.h"' in mock_raw_statement.text


def test_include_file_cpp(tmp_path: Path, mock_copy_file_if_changed: Mock) -> None:
    """Test include_file does not add include for cpp files."""
    src_file = tmp_path / "source.cpp"
    src_file.write_text("// CPP content")

    CORE.build_path = tmp_path / "build"

    with patch("esphome.core.config.cg") as mock_cg:
        config.include_file(src_file, Path("test.cpp"))

        mock_copy_file_if_changed.assert_called_once()
        # Should not add include statement for .cpp files
        mock_cg.add_global.assert_not_called()


def test_include_file_with_c_header(
    tmp_path: Path, mock_copy_file_if_changed: Mock
) -> None:
    """Test include_file wraps header in extern C block when is_c_header is True."""
    src_file = tmp_path / "c_library.h"
    src_file.write_text("// C library header")

    CORE.build_path = tmp_path / "build"

    with patch("esphome.core.config.cg") as mock_cg:
        # Mock RawStatement to capture the text
        mock_raw_statement = MagicMock()
        mock_raw_statement.text = ""

        def raw_statement_side_effect(text):
            mock_raw_statement.text = text
            return mock_raw_statement

        mock_cg.RawStatement.side_effect = raw_statement_side_effect

        config.include_file(src_file, Path("c_library.h"), is_c_header=True)

        mock_copy_file_if_changed.assert_called_once()
        mock_cg.add_global.assert_called_once()
        # Check that include statement is wrapped in extern "C" block
        assert 'extern "C"' in mock_raw_statement.text
        assert '#include "c_library.h"' in mock_raw_statement.text


def test_list_target_platforms(tmp_path: Path) -> None:
    """Test _list_target_platforms returns available platforms."""
    # Create mock components directory structure
    components_dir = tmp_path / "components"
    components_dir.mkdir()

    # Create platform and non-platform directories with __init__.py
    platforms = ["esp32", "esp8266", "rp2040", "libretiny", "host"]
    non_platforms = ["sensor"]

    for component in platforms + non_platforms:
        component_dir = components_dir / component
        component_dir.mkdir()
        (component_dir / "__init__.py").touch()

    # Create a file (not a directory)
    (components_dir / "README.md").touch()

    # Create a directory without __init__.py
    (components_dir / "no_init").mkdir()

    # Mock Path(__file__).parents[1] to return our tmp_path
    with patch("esphome.core.config.Path") as mock_path:
        mock_file_path = MagicMock()
        mock_file_path.parents = [MagicMock(), tmp_path]
        mock_path.return_value = mock_file_path

        platforms = config._list_target_platforms()

    assert isinstance(platforms, list)
    # Should include platform components
    assert "esp32" in platforms
    assert "esp8266" in platforms
    assert "rp2040" in platforms
    assert "libretiny" in platforms
    assert "host" in platforms
    # Should not include non-platform components
    assert "sensor" not in platforms
    assert "README.md" not in platforms
    assert "no_init" not in platforms


def test_is_target_platform() -> None:
    """Test _is_target_platform identifies valid platforms."""
    assert config._is_target_platform("esp32") is True
    assert config._is_target_platform("esp8266") is True
    assert config._is_target_platform("rp2040") is True
    assert config._is_target_platform("invalid_platform") is False
    assert config._is_target_platform("api") is False  # Component but not platform


@pytest.mark.asyncio
async def test_add_includes_with_single_file(
    tmp_path: Path,
    mock_copy_file_if_changed: Mock,
    mock_cg_with_include_capture: tuple[Mock, list[str]],
) -> None:
    """Test add_includes copies a single header file to build directory."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create include file
    include_file = tmp_path / "my_header.h"
    include_file.write_text("#define MY_CONSTANT 42")

    mock_cg, includes_added = mock_cg_with_include_capture

    await config.add_includes([str(include_file)])

    # Verify copy_file_if_changed was called to copy the file
    # Note: add_includes adds files to a src/ subdirectory
    mock_copy_file_if_changed.assert_called_once_with(
        include_file, CORE.build_path / "src" / "my_header.h"
    )

    # Verify include statement was added
    assert any('#include "my_header.h"' in inc for inc in includes_added)


@pytest.mark.asyncio
async def test_add_includes_sit_between_declarations_and_generated_code(
    tmp_path: Path, mock_copy_file_if_changed: Mock
) -> None:
    """A header can name an id, and generated functions and tables can use the header."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)
    header = tmp_path / "my_header.h"
    header.write_text("static constexpr int MY_CONSTANT = 42;")
    CORE.config = {}

    value = cg.new_Pvariable(ID("my_value", is_declaration=True, type=cg.int32))
    cg.static_function(
        "esphome__my_action__fn", cg.void, [], [f"*{value} = MY_CONSTANT;"]
    )
    cg.shared_progmem_array("my_table", cg.int32, [cg.RawExpression("MY_CONSTANT")])
    await config.add_includes([str(header)])
    # A job that runs after the includes still lands before the generated code.
    cg.add_global(cg.RawStatement("static constexpr int FINAL_JOB = 1;"))

    section = CORE.cpp_global_section
    expected_order = [
        "*const my_value",
        "static void esphome__my_action__fn();",
        '#include "my_header.h"',
        "static constexpr int FINAL_JOB = 1;",
        "static void esphome__my_action__fn() {",
        "my_table[] PROGMEM",
    ]
    positions = [section.index(text) for text in expected_order]
    assert positions == sorted(positions), section


@pytest.mark.asyncio
@pytest.mark.skipif(os.name == "nt", reason="Unix-specific test")
async def test_add_includes_with_directory_unix(
    tmp_path: Path,
    mock_copy_file_if_changed: Mock,
    mock_cg_with_include_capture: tuple[Mock, list[str]],
) -> None:
    """Test add_includes copies all files from a directory on Unix."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create include directory with files
    include_dir = tmp_path / "includes"
    include_dir.mkdir()
    (include_dir / "header1.h").write_text("#define HEADER1")
    (include_dir / "header2.hpp").write_text("#define HEADER2")
    (include_dir / "source.cpp").write_text("// Implementation")
    (include_dir / "README.md").write_text(
        "# Documentation"
    )  # Should be copied but not included

    # Create subdirectory with files
    subdir = include_dir / "subdir"
    subdir.mkdir()
    (subdir / "nested.h").write_text("#define NESTED")

    mock_cg, includes_added = mock_cg_with_include_capture

    await config.add_includes([str(include_dir)])

    # Verify copy_file_if_changed was called for all files
    assert mock_copy_file_if_changed.call_count == 5  # 4 code files + 1 README

    # Verify include statements were added for valid extensions
    include_strings = " ".join(includes_added)
    assert "includes/header1.h" in include_strings
    assert "includes/header2.hpp" in include_strings
    assert "includes/subdir/nested.h" in include_strings
    # CPP files are copied but not included
    assert "source.cpp" not in include_strings or "#include" not in include_strings
    # README.md should not have an include statement
    assert "README.md" not in include_strings


@pytest.mark.asyncio
@pytest.mark.skipif(os.name != "nt", reason="Windows-specific test")
async def test_add_includes_with_directory_windows(
    tmp_path: Path,
    mock_copy_file_if_changed: Mock,
    mock_cg_with_include_capture: tuple[Mock, list[str]],
) -> None:
    """Test add_includes copies all files from a directory on Windows."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create include directory with files
    include_dir = tmp_path / "includes"
    include_dir.mkdir()
    (include_dir / "header1.h").write_text("#define HEADER1")
    (include_dir / "header2.hpp").write_text("#define HEADER2")
    (include_dir / "source.cpp").write_text("// Implementation")
    (include_dir / "README.md").write_text(
        "# Documentation"
    )  # Should be copied but not included

    # Create subdirectory with files
    subdir = include_dir / "subdir"
    subdir.mkdir()
    (subdir / "nested.h").write_text("#define NESTED")

    mock_cg, includes_added = mock_cg_with_include_capture

    await config.add_includes([str(include_dir)])

    # Verify copy_file_if_changed was called for all files
    assert mock_copy_file_if_changed.call_count == 5  # 4 code files + 1 README

    # Verify include statements were added for valid extensions
    include_strings = " ".join(includes_added)
    assert "includes\\header1.h" in include_strings
    assert "includes\\header2.hpp" in include_strings
    assert "includes\\subdir\\nested.h" in include_strings
    # CPP files are copied but not included
    assert "source.cpp" not in include_strings or "#include" not in include_strings
    # README.md should not have an include statement
    assert "README.md" not in include_strings


@pytest.mark.asyncio
async def test_add_includes_with_multiple_sources(
    tmp_path: Path, mock_copy_file_if_changed: Mock
) -> None:
    """Test add_includes with multiple files and directories."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create various include sources
    single_file = tmp_path / "single.h"
    single_file.write_text("#define SINGLE")

    dir1 = tmp_path / "dir1"
    dir1.mkdir()
    (dir1 / "file1.h").write_text("#define FILE1")

    dir2 = tmp_path / "dir2"
    dir2.mkdir()
    (dir2 / "file2.cpp").write_text("// File2")

    with patch("esphome.core.config.cg"):
        await config.add_includes([str(single_file), str(dir1), str(dir2)])

    # Verify copy_file_if_changed was called for all files
    assert mock_copy_file_if_changed.call_count == 3  # 3 files total


@pytest.mark.asyncio
async def test_add_includes_empty_directory(
    tmp_path: Path, mock_copy_file_if_changed: Mock
) -> None:
    """Test add_includes with an empty directory doesn't fail."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create empty directory
    empty_dir = tmp_path / "empty"
    empty_dir.mkdir()

    with patch("esphome.core.config.cg"):
        # Should not raise any errors
        await config.add_includes([str(empty_dir)])

    # No files to copy from empty directory
    mock_copy_file_if_changed.assert_not_called()


@pytest.mark.asyncio
@pytest.mark.skipif(os.name == "nt", reason="Unix-specific test")
async def test_add_includes_preserves_directory_structure_unix(
    tmp_path: Path, mock_copy_file_if_changed: Mock
) -> None:
    """Test that add_includes preserves relative directory structure on Unix."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create nested directory structure
    lib_dir = tmp_path / "lib"
    lib_dir.mkdir()

    src_dir = lib_dir / "src"
    src_dir.mkdir()
    (src_dir / "core.h").write_text("#define CORE")

    utils_dir = lib_dir / "utils"
    utils_dir.mkdir()
    (utils_dir / "helper.h").write_text("#define HELPER")

    with patch("esphome.core.config.cg"):
        await config.add_includes([str(lib_dir)])

    # Verify copy_file_if_changed was called with correct paths
    calls = mock_copy_file_if_changed.call_args_list
    dest_paths = [call[0][1] for call in calls]

    # Check that relative paths are preserved
    assert any("lib/src/core.h" in str(path) for path in dest_paths)
    assert any("lib/utils/helper.h" in str(path) for path in dest_paths)


@pytest.mark.asyncio
@pytest.mark.skipif(os.name != "nt", reason="Windows-specific test")
async def test_add_includes_preserves_directory_structure_windows(
    tmp_path: Path, mock_copy_file_if_changed: Mock
) -> None:
    """Test that add_includes preserves relative directory structure on Windows."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create nested directory structure
    lib_dir = tmp_path / "lib"
    lib_dir.mkdir()

    src_dir = lib_dir / "src"
    src_dir.mkdir()
    (src_dir / "core.h").write_text("#define CORE")

    utils_dir = lib_dir / "utils"
    utils_dir.mkdir()
    (utils_dir / "helper.h").write_text("#define HELPER")

    with patch("esphome.core.config.cg"):
        await config.add_includes([str(lib_dir)])

    # Verify copy_file_if_changed was called with correct paths
    calls = mock_copy_file_if_changed.call_args_list
    dest_paths = [call[0][1] for call in calls]

    # Check that relative paths are preserved
    assert any("lib\\src\\core.h" in str(path) for path in dest_paths)
    assert any("lib\\utils\\helper.h" in str(path) for path in dest_paths)


@pytest.mark.asyncio
async def test_add_includes_overwrites_existing_files(
    tmp_path: Path, mock_copy_file_if_changed: Mock
) -> None:
    """Test that add_includes overwrites existing files in build directory."""
    CORE.config_path = tmp_path / "config.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.build_path.mkdir(parents=True, exist_ok=True)

    # Create include file
    include_file = tmp_path / "header.h"
    include_file.write_text("#define NEW_VALUE 42")

    with patch("esphome.core.config.cg"):
        await config.add_includes([str(include_file)])

    # Verify copy_file_if_changed was called (it handles overwriting)
    # Note: add_includes adds files to a src/ subdirectory
    mock_copy_file_if_changed.assert_called_once_with(
        include_file, CORE.build_path / "src" / "header.h"
    )


def test_config_hash_returns_int() -> None:
    """Test that config_hash returns an integer."""
    CORE.reset()
    CORE.config = {"esphome": {"name": "test"}}
    assert isinstance(CORE.config_hash, int)


def test_config_hash_is_cached() -> None:
    """Test that config_hash is computed once and cached."""
    CORE.reset()
    CORE.config = {"esphome": {"name": "test"}}

    # First access computes the hash
    hash1 = CORE.config_hash

    # Modify config (without resetting cache)
    CORE.config = {"esphome": {"name": "different"}}

    # Second access returns cached value
    hash2 = CORE.config_hash

    assert hash1 == hash2


def test_config_hash_reset_clears_cache() -> None:
    """Test that reset() clears the cached config_hash."""
    CORE.reset()
    CORE.config = {"esphome": {"name": "test"}}
    hash1 = CORE.config_hash

    # Reset clears the cache
    CORE.reset()
    CORE.config = {"esphome": {"name": "different"}}

    hash2 = CORE.config_hash

    # After reset, hash should be recomputed
    assert hash1 != hash2


def test_config_hash_deterministic_key_order() -> None:
    """Test that config_hash is deterministic regardless of key insertion order."""
    CORE.reset()
    # Create two configs with same content but different key order
    config1 = {"z_key": 1, "a_key": 2, "nested": {"z_nested": "z", "a_nested": "a"}}
    config2 = {"a_key": 2, "z_key": 1, "nested": {"a_nested": "a", "z_nested": "z"}}

    CORE.config = config1
    hash1 = CORE.config_hash

    CORE.reset()
    CORE.config = config2
    hash2 = CORE.config_hash

    # Hashes should be equal because keys are sorted during serialization
    assert hash1 == hash2


def test_config_hash_different_for_different_configs() -> None:
    """Test that different configs produce different hashes."""
    CORE.reset()
    CORE.config = {"esphome": {"name": "test1"}}
    hash1 = CORE.config_hash

    CORE.reset()
    CORE.config = {"esphome": {"name": "test2"}}
    hash2 = CORE.config_hash

    assert hash1 != hash2


def test_config_hash_ignores_build_path() -> None:
    """Test that config_hash does not depend on the build_path value.

    build_path embeds ESPHOME_BUILD_PATH and OS path separators, so it must
    not make the hash differ between machines.
    """
    CORE.reset()
    CORE.config = {"esphome": {"name": "test", "build_path": "build\\test"}}
    hash1 = CORE.config_hash

    CORE.reset()
    CORE.config = {"esphome": {"name": "test", "build_path": "/build/test"}}
    hash2 = CORE.config_hash

    assert hash1 == hash2


def test_config_hash_same_for_different_config_dirs(tmp_path: Path) -> None:
    """Test that Path values under the config dir hash the same everywhere.

    Simulates the same project checked out at two different locations; the
    absolute paths differ but the layout relative to the config dir is the
    same, so the hashes must match.
    """
    dir1 = tmp_path / "machine_a" / "project"
    dir2 = tmp_path / "machine_b" / "somewhere" / "else"
    dir1.mkdir(parents=True)
    dir2.mkdir(parents=True)

    CORE.reset()
    CORE.config_path = dir1 / "device.yaml"
    CORE.config = {"esphome": {"name": "test"}, "file": dir1 / "fonts" / "arial.ttf"}
    hash1 = CORE.config_hash

    CORE.reset()
    CORE.config_path = dir2 / "device.yaml"
    CORE.config = {"esphome": {"name": "test"}, "file": dir2 / "fonts" / "arial.ttf"}
    hash2 = CORE.config_hash

    assert hash1 == hash2


def test_config_hash_same_for_different_data_dirs(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Test that downloaded file paths hash the same wherever data_dir lives."""
    config_dir = tmp_path / "config"
    config_dir.mkdir()

    CORE.reset()
    CORE.config_path = config_dir / "device.yaml"
    CORE.config = {
        "esphome": {"name": "test"},
        "file": config_dir / ".esphome" / "image" / "c44630d6",
    }
    hash1 = CORE.config_hash

    other_data_dir = tmp_path / "data"
    CORE.reset()
    monkeypatch.setenv("ESPHOME_DATA_DIR", str(other_data_dir))
    CORE.config_path = config_dir / "device.yaml"
    CORE.config = {
        "esphome": {"name": "test"},
        "file": other_data_dir / "image" / "c44630d6",
    }
    hash2 = CORE.config_hash

    assert hash1 == hash2


def test_make_app_name_cpp_no_mac_simple() -> None:
    """Test simple name without MAC suffix returns string literal."""
    cpp_expr, global_decl, byte_len = make_app_name_cpp(
        "my-device", "buf", "-", add_mac_suffix=False
    )
    assert cpp_expr == '"my-device"'
    assert global_decl is None
    assert byte_len == 9


def test_make_app_name_cpp_no_mac_empty() -> None:
    """Test empty name without MAC suffix."""
    cpp_expr, global_decl, byte_len = make_app_name_cpp(
        "", "buf", "-", add_mac_suffix=False
    )
    assert cpp_expr == '""'
    assert global_decl is None
    assert byte_len == 0


def test_make_app_name_cpp_mac_suffix() -> None:
    """Test name with MAC suffix emits static buffer."""
    cpp_expr, global_decl, byte_len = make_app_name_cpp(
        "my-device", "esphome_app_name_buf", "-", add_mac_suffix=True
    )
    assert cpp_expr == "esphome_app_name_buf"
    assert global_decl is not None
    assert "static char esphome_app_name_buf[]" in global_decl
    assert "my-device-XXXXXX" in global_decl
    assert byte_len == len("my-device-XXXXXX")


def test_make_app_name_cpp_mac_suffix_empty() -> None:
    """Test empty name with MAC suffix emits empty static buffer."""
    cpp_expr, global_decl, byte_len = make_app_name_cpp(
        "", "esphome_app_name_buf", "-", add_mac_suffix=True
    )
    assert cpp_expr == "esphome_app_name_buf"
    assert global_decl is not None
    assert "static char esphome_app_name_buf[]" in global_decl
    assert byte_len == 0


def test_make_app_name_cpp_mac_suffix_space_sep() -> None:
    """Test friendly name uses space separator for MAC suffix."""
    cpp_expr, global_decl, byte_len = make_app_name_cpp(
        "My Device", "esphome_app_friendly_name_buf", " ", add_mac_suffix=True
    )
    assert cpp_expr == "esphome_app_friendly_name_buf"
    assert global_decl is not None
    assert "My Device XXXXXX" in global_decl
    assert byte_len == len("My Device XXXXXX")


def _app_name_refs(mock_cg: MagicMock) -> dict[str, tuple[str, int]]:
    """Map each emitted app name StringRef definition to its (pointer, length) arguments."""
    return {
        c.args[0].name: c.args[0].rhs
        for c in mock_cg.add_global.call_args_list
        if isinstance(c.args[0], ExternTableDefinitionExpression)
    }


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("separator_line", "expected"),
    [
        ("", "my device XXXXXX"),
        ('  friendly_name_separator: "-"\n', "my device-XXXXXX"),
        ('  friendly_name_separator: ""\n', "my deviceXXXXXX"),
    ],
)
async def test_friendly_name_separator(
    yaml_file: Callable[[str], Path], separator_line: str, expected: str
) -> None:
    """The friendly name joins the MAC suffix with a space unless told otherwise."""
    result = load_config_from_yaml(
        yaml_file,
        "esphome:\n"
        "  name: my-device\n"
        "  friendly_name: my device\n"
        "  name_add_mac_suffix: true\n" + separator_line + "host:\n",
    )
    assert result is not None

    with patch("esphome.core.config.cg") as mock_cg:
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda text: text
        mock_cg.StringRef.side_effect = lambda *args: args
        await config.to_code(result[CONF_ESPHOME])

    statements = [c.args[0] for c in mock_cg.RawStatement.call_args_list]
    assert f'static char esphome_app_friendly_name_buf[] = "{expected}";' in statements
    assert 'static char esphome_app_name_buf[] = "my-device-XXXXXX";' in statements
    assert _app_name_refs(mock_cg) == {
        "esphome::APP_NAME": ("esphome_app_name_buf", 16),
        "esphome::APP_FRIENDLY_NAME": ("esphome_app_friendly_name_buf", len(expected)),
    }


@pytest.mark.asyncio
async def test_friendly_name_separator_without_mac_suffix(
    yaml_file: Callable[[str], Path],
) -> None:
    """Without the MAC suffix the separator is ignored, as when a device is adopted."""
    result = load_config_from_yaml(
        yaml_file,
        "esphome:\n"
        "  name: my-device\n"
        "  friendly_name: my device\n"
        "  name_add_mac_suffix: false\n"
        '  friendly_name_separator: "-"\n'
        "host:\n",
    )
    assert result is not None
    assert result[CONF_ESPHOME][CONF_FRIENDLY_NAME_SEPARATOR] == "-"

    with patch("esphome.core.config.cg") as mock_cg:
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda text: text
        mock_cg.StringRef.side_effect = lambda *args: args
        await config.to_code(result[CONF_ESPHOME])

    assert not [
        c
        for c in mock_cg.RawStatement.call_args_list
        if "esphome_app_friendly_name_buf" in c.args[0]
    ]
    assert _app_name_refs(mock_cg) == {
        "esphome::APP_NAME": ('"my-device"', 9),
        "esphome::APP_FRIENDLY_NAME": ('"my device"', 9),
    }


def test_make_app_name_cpp_non_ascii_utf8_length() -> None:
    """Test non-ASCII characters use UTF-8 byte length."""
    _, global_decl, byte_len = make_app_name_cpp(
        "café", "buf", "-", add_mac_suffix=False
    )
    assert byte_len == len("café".encode())  # 5 bytes, not 4 chars
    assert global_decl is None


def test_make_app_name_cpp_non_ascii_mac_suffix_utf8_length() -> None:
    """Test non-ASCII with MAC suffix uses UTF-8 byte length."""
    _, _, byte_len = make_app_name_cpp("café", "buf", "-", add_mac_suffix=True)
    assert byte_len == len("café-XXXXXX".encode())


def test_make_app_name_cpp_special_chars_escaped() -> None:
    """Test special characters are properly escaped in C++ string."""
    cpp_expr, _, _ = make_app_name_cpp('my "device"', "buf", "-", add_mac_suffix=False)
    # cpp_string_escape uses octal escapes for quotes
    assert '"' not in cpp_expr[1:-1]  # no unescaped quotes inside the outer quotes


@pytest.mark.parametrize(
    ("lib", "name", "version", "repository"),
    [
        ("ArduinoJson", "ArduinoJson", None, None),
        ("bblanchon/ArduinoJson@7.4.2", "bblanchon/ArduinoJson", "7.4.2", None),
        (
            "noise-c=https://github.com/esphome/noise-c.git",
            "noise-c",
            None,
            "https://github.com/esphome/noise-c.git",
        ),
        # A local file:// source is routed to the repository, not a registry name
        # -- including the fewer-than-two-slashes spelling.
        (
            "TeslaBLE=file:///config/esphome/lib_dev",
            "TeslaBLE",
            None,
            "file:///config/esphome/lib_dev",
        ),
        ("MyLib=file:lib_dev", "MyLib", None, "file:lib_dev"),
    ],
)
def test_add_library_str(
    lib: str, name: str, version: str | None, repository: str | None
) -> None:
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp32",
        KEY_TARGET_FRAMEWORK: "esp-idf",
    }

    config._add_library_str(lib)

    libraries = list(CORE.platformio_libraries.values())
    assert len(libraries) == 1
    assert libraries[0].name == name
    assert libraries[0].version == version
    assert libraries[0].repository == repository


@pytest.mark.asyncio
async def test_add_platformio_options_sdk_nrf(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """sdk-nrf is a native toolchain: build_flags/lib_deps/lib_ignore are
    honored and everything else warns instead of going to platformio.ini."""
    CORE.toolchain = Toolchain.SDK_NRF
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "nrf52",
        KEY_TARGET_FRAMEWORK: "zephyr",
    }

    await config._add_platformio_options(
        {
            "build_flags": ["-DSINGLE_FLAG"],
            "lib_deps": ["bblanchon/ArduinoJson@7.4.2"],
            "lib_ignore": "libsodium",
            "board_build.f_flash": "80000000L",
        }
    )

    assert "-DSINGLE_FLAG" in CORE.build_flags
    assert "ArduinoJson" in CORE.platformio_libraries
    assert CORE.platformio_options == {"lib_ignore": ["libsodium"]}
    assert (
        "esphome->platformio_options->board_build.f_flash is ignored when "
        "building with the native 'sdk-nrf' toolchain" in caplog.text
    )


@pytest.mark.asyncio
async def test_add_platformio_options_native_idf(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """On the native IDF toolchain, build_flags/lib_deps/lib_ignore are
    honored, upload_speed is silent and everything else warns."""
    CORE.toolchain = Toolchain.ESP_IDF
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp32",
        KEY_TARGET_FRAMEWORK: "esp-idf",
    }

    await config._add_platformio_options(
        {
            "build_flags": "-DSINGLE_FLAG",  # string and list forms both valid
            "build_unflags": ["-Os"],
            "lib_deps": ["bblanchon/ArduinoJson@7.4.2"],
            "lib_ignore": "libsodium",
            "upload_speed": "115200",
            "board_build.f_flash": "80000000L",
            # Silently dropped on arduino only; warns here
            "board_upload.flash_size": "2MB",
        }
    )

    assert "-DSINGLE_FLAG" in CORE.build_flags
    assert "ArduinoJson" in CORE.platformio_libraries
    assert "-Os" in CORE.build_unflags
    # lib_ignore is stored (listified) for generate_idf_components to read;
    # nothing else lands in platformio_options on the native toolchain.
    assert CORE.platformio_options == {"lib_ignore": ["libsodium"]}
    assert "esphome->platformio_options->board_build.f_flash is ignored" in caplog.text
    assert (
        "esphome->platformio_options->board_upload.flash_size is ignored" in caplog.text
    )
    assert "upload_speed" not in caplog.text
    # build_flags has a first-class esphome equivalent, so it is deprecated.
    # lib_deps/lib_ignore are kept as valid platformio_options (no warning).
    assert (
        "esphome->platformio_options->build_flags is deprecated; use "
        "esphome->build_flags instead" in caplog.text
    )
    assert "lib_deps is deprecated" not in caplog.text
    assert "lib_ignore is deprecated" not in caplog.text


@pytest.mark.asyncio
async def test_add_platformio_options_platformio(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """On the PlatformIO toolchain all options pass through to the ini,
    with build_flags/lib_ignore listified."""
    CORE.toolchain = Toolchain.PLATFORMIO

    await config._add_platformio_options(
        {
            "build_flags": "-DSINGLE_FLAG",
            "lib_ignore": "libsodium",
            "upload_speed": "115200",
        }
    )

    assert CORE.platformio_options == {
        "build_flags": ["-DSINGLE_FLAG"],
        "lib_ignore": ["libsodium"],
        "upload_speed": "115200",
    }
    # platformio_options is the correct mechanism on the PlatformIO toolchain,
    # so the native-equivalent deprecation must not fire here.
    assert "deprecated" not in caplog.text


def test_add_library_str_bare_url_requires_name() -> None:
    """A bare repository URL has no library name; CORE.add_library rejects it."""
    with pytest.raises(ValueError, match="must have a name"):
        config._add_library_str("https://github.com/esphome/noise-c.git")


@pytest.mark.asyncio
@pytest.mark.filterwarnings("ignore::RuntimeWarning")
async def test_to_code_adds_libraries(yaml_file: Callable[[str], Path]) -> None:
    """esphome->libraries entries are parsed and registered via cg.add_library."""
    result = load_config_from_fixture(yaml_file, "libraries.yaml", FIXTURES_DIR)
    assert result is not None

    with patch("esphome.core.config.cg") as mock_cg:
        mock_cg.RawStatement.side_effect = lambda *args, **kwargs: MagicMock()
        mock_cg.RawExpression.side_effect = lambda *args, **kwargs: MagicMock()
        await config.to_code(result[CONF_ESPHOME])

    mock_cg.add_library.assert_any_call("SomeLib", None)
    mock_cg.add_library.assert_any_call("bblanchon/ArduinoJson", "7.4.2")
    mock_cg.add_library.assert_any_call(
        "noise-c", None, "https://github.com/esphome/noise-c.git"
    )


def test_esphome_build_internals_are_yaml_only() -> None:
    """Raw build-system inputs in the ``esphome:`` block are ``YAML_ONLY``.

    These knobs (compiler flags, raw PlatformIO options, C/C++ includes,
    libraries, build host parallelism, the min-version gate, …) are not
    meaningful as visual-editor form fields and a wrong value breaks the
    build, so they must never render in a schema-aware UI.
    """
    # CONFIG_SCHEMA is cv.All(cv.Schema({...}), validate_hostname).
    inner = config.CONFIG_SCHEMA.validators[0].schema
    markers = {str(k): k for k in inner}
    yaml_only_fields = {
        CONF_BUILD_PATH,
        "platformio_options",
        "build_flags",
        "environment_variables",
        "includes",
        "includes_c",
        "libraries",
        "debug_scheduler",
    }
    for field in yaml_only_fields:
        assert markers[field].visibility is cv.Visibility.YAML_ONLY, field
    # Packaging / build-host knobs are real but rarely-touched overrides:
    # surface them under the editor's advanced disclosure, not yaml-only.
    for field in ("min_version", "compile_process_limit"):
        assert markers[field].visibility is cv.Visibility.ADVANCED, field
    # A regular device-config field stays on the main form.
    assert markers[CONF_NAME_ADD_MAC_SUFFIX].visibility is None


@pytest.mark.asyncio
async def test_add_platformio_options_native_arduino(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The native ESP8266 Arduino toolchain honors board_build.f_cpu (a
    real-world overclock knob) and warns about the rest like native IDF."""
    CORE.toolchain = Toolchain.ARDUINO
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp8266",
        KEY_TARGET_FRAMEWORK: "arduino",
    }

    await config._add_platformio_options(
        {
            "board_build.f_cpu": "160000000L",
            # The schema also permits the list form; the last value wins
            # and reaches the generator as a scalar
            "board_build.ldscript": ["eagle.flash.2m.ld", "eagle.flash.4m2m.ld"],
            "board_build.filesystem": "littlefs",
            "upload_speed": "115200",
            # The Athom shape: maximum_size is the elf2bin fallback,
            # flash_size is dropped silently (PlatformIO never reads it)
            "board_upload.maximum_size": "2097152",
            "board_upload.flash_size": "2MB",
        }
    )

    assert CORE.platformio_options["board_build.f_cpu"] == "160000000L"
    assert CORE.platformio_options["board_build.ldscript"] == "eagle.flash.4m2m.ld"
    assert CORE.platformio_options["board_upload.maximum_size"] == "2097152"
    assert "board_upload.flash_size" not in CORE.platformio_options
    assert "board_build.f_cpu is ignored" not in caplog.text
    assert "board_build.ldscript is ignored" not in caplog.text
    assert "board_upload.maximum_size is ignored" not in caplog.text
    assert "board_upload.flash_size is ignored" not in caplog.text
    assert (
        "esphome->platformio_options->board_build.filesystem is ignored" in caplog.text
    )
    # An empty list for an honored key is not a scalar; it falls through
    # to the ignored-option warning instead of an IndexError
    await config._add_platformio_options({"board_build.ldscript": []})
    assert "board_build.ldscript is ignored" in caplog.text
    assert "'arduino' toolchain" in caplog.text
    assert "upload_speed" not in caplog.text


def test_filter_source_files_drops_util_cpp_without_mqtt() -> None:
    """util.cpp compiles only on MQTT builds; the header stubs it otherwise."""
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp8266",
        KEY_TARGET_FRAMEWORK: "arduino",
    }
    CORE.defines = set()

    excluded = config.FILTER_SOURCE_FILES()
    assert "util.cpp" in excluded
    # The platform map still contributes through the composed function.
    assert "static_task.cpp" in excluded

    CORE.defines = {core.Define("USE_API"), core.Define("USE_MQTT")}
    assert "util.cpp" not in config.FILTER_SOURCE_FILES()


@pytest.mark.parametrize(
    ("friendly_name", "separator", "valid"),
    [
        ("a" * 120, " ", True),  # 127 bytes, the most an API short string holds
        ("a" * 120, " - ", False),
        ("a" * 118, " - ", True),
        ("\u00e9" * 60, " ", True),  # 120 bytes in UTF-8
        ("\u00e9" * 60, "--", False),
    ],
)
def test_validate_friendly_name_with_suffix(
    friendly_name: str, separator: str, valid: bool
) -> None:
    config = {
        CONF_NAME_ADD_MAC_SUFFIX: True,
        CONF_FRIENDLY_NAME: friendly_name,
        CONF_FRIENDLY_NAME_SEPARATOR: separator,
    }
    if valid:
        assert validate_friendly_name_with_suffix(config) == config
    else:
        with pytest.raises(cv.Invalid, match="at most 127 fit"):
            validate_friendly_name_with_suffix(config)
    # Without the suffix nothing is appended
    config[CONF_NAME_ADD_MAC_SUFFIX] = False
    assert validate_friendly_name_with_suffix(config) == config


def test_compile_process_limit_above_local_cpu_count_is_valid() -> None:
    """A limit for a larger remote builder must validate on a small host."""
    result = config.CONFIG_SCHEMA(
        {
            CONF_NAME: "test-device",
            CONF_BUILD_PATH: "build",
            "compile_process_limit": 1024,
        }
    )
    assert result["compile_process_limit"] == 1024


def test_compile_process_limit_must_be_positive() -> None:
    with pytest.raises(cv.Invalid, match="at least 1"):
        config.CONFIG_SCHEMA(
            {
                CONF_NAME: "test-device",
                CONF_BUILD_PATH: "build",
                "compile_process_limit": 0,
            }
        )
