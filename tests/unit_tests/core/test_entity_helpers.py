"""Tests for entity helpers: name selection, entity key hashing, duplicate checks."""

import ast
from collections.abc import Callable, Generator
from functools import cache
from importlib import import_module
import logging
from pathlib import Path
import re
from typing import Any
from unittest.mock import AsyncMock, patch

import pytest

from esphome import cpp_generator, final_validate as fv
import esphome.codegen as cg
from esphome.components import (
    binary_sensor,
    button,
    number,
    output,
    select,
    sensor,
    switch,
    text,
    text_sensor,
)
from esphome.config import Config
import esphome.config_validation as cv
from esphome.config_validation import Invalid
from esphome.const import (
    CONF_CLUSTER,
    CONF_DEVICE_CLASS,
    CONF_DEVICE_ID,
    CONF_DISABLED_BY_DEFAULT,
    CONF_ENTITY_CATEGORY,
    CONF_ICON,
    CONF_ID,
    CONF_INTERNAL,
    CONF_MQTT_ID,
    CONF_NAME,
    CONF_SOURCE_ID,
    CONF_UNIT_OF_MEASUREMENT,
    CONF_WEB_SERVER,
)
from esphome.core import CORE, ID, entity_helpers
from esphome.core.entity_helpers import (
    UNRESOLVED_PROPERTY,
    _check_report_deprecation,
    _register_string,
    _setup_entity_impl,
    convert_visual_temperatures,
    entity_duplicate_validator,
    entity_schema_keys,
    finalize_entity_strings,
    get_base_entity_name,
    inherit_property_from,
    lazy_load_setup,
    lazy_load_validator,
    mqtt_component_class,
    register_device_class,
    register_icon,
    register_unit_of_measurement,
    resolve_inherited_property,
    setup_device_class,
    setup_entity,
    setup_entity_integrations,
    setup_unit_of_measurement,
    validate_no_object_id_conflicts,
)
from esphome.cpp_generator import MockObj, MockObjClass, RawExpression
from esphome.helpers import fnv1_hash_name, sanitize, snake_case
from esphome.types import ConfigType

from .common import load_config_from_fixture

# Extracts the name from .configure_entity_(ESPHOME_PSTR("name"), ...)
ENTITY_NAME_PATTERN = re.compile(r'\.configure_entity_\(ESPHOME_PSTR\("([^"]*)"')

FIXTURES_DIR = Path(__file__).parent.parent / "fixtures" / "core" / "entity_helpers"


@pytest.fixture(autouse=True)
def restore_core_state() -> Generator[None, None, None]:
    """Save and restore CORE state for tests."""
    original_name = CORE.name
    original_friendly_name = CORE.friendly_name
    yield
    CORE.name = original_name
    CORE.friendly_name = original_friendly_name


def test_get_base_entity_name_priority_order() -> None:
    """Test the priority order: entity name > device name > friendly name > CORE.name."""
    CORE.name = "core-device"

    # 1. Entity name has highest priority and is used as-is, no transformations
    assert (
        get_base_entity_name("Entity Name", "Friendly Name", "Device Name")
        == "Entity Name"
    )
    assert get_base_entity_name("Température", None) == "Température"

    # 2. Device name is next priority (when entity name is empty)
    assert get_base_entity_name("", "Friendly Name", "Device Name") == "Device Name"

    # 3. Friendly name is next (when entity and device names are empty)
    assert get_base_entity_name("", "Friendly Name", None) == "Friendly Name"

    # 4. CORE.name is last resort; an empty friendly name falls through to it
    assert get_base_entity_name("", None, None) == "core-device"
    assert get_base_entity_name("", "") == "core-device"


# Tests for setup_entity function


@pytest.fixture
def setup_test_environment() -> Generator[list[str], None, None]:
    """Set up test environment for setup_entity tests."""
    # Set CORE state for tests
    CORE.name = "test-device"
    CORE.friendly_name = "Test Device"
    # Store original add function

    original_add = entity_helpers.add
    # Track what gets added
    added_expressions: list[str] = []

    def mock_add(expression: Any) -> Any:
        added_expressions.append(str(expression))
        return original_add(expression)

    # Patch add function in entity_helpers module
    entity_helpers.add = mock_add
    yield added_expressions
    # Clean up
    entity_helpers.add = original_add


def extract_object_id_from_config(config: dict[str, Any]) -> str | None:
    """Extract the object ID from config keys set by _setup_entity_impl."""
    name = config.get("_entity_name")
    if name is None:
        return None
    if name:
        return sanitize(snake_case(name))
    # Empty name - fall back to friendly_name or device name
    if CORE.friendly_name:
        return sanitize(snake_case(CORE.friendly_name))
    return sanitize(snake_case(CORE.name)) if CORE.name else None


def extract_object_id_from_expressions(expressions: list[str]) -> str | None:
    """Extract the object ID from configure_entity_() calls in generated expressions."""
    for expr in expressions:
        if match := ENTITY_NAME_PATTERN.search(expr):
            name = match.group(1)
            if name:
                return sanitize(snake_case(name))
            # Empty name - fall back to friendly_name or device name
            if CORE.friendly_name:
                return sanitize(snake_case(CORE.friendly_name))
            return sanitize(snake_case(CORE.name)) if CORE.name else None
    return None


@pytest.mark.asyncio
async def test_setup_entity_no_duplicates(setup_test_environment: list[str]) -> None:
    """Test setup_entity with unique names."""

    # Create mock entities
    var1 = MockObj("sensor1")
    var2 = MockObj("sensor2")

    # Set up first entity
    config1 = {
        CONF_NAME: "Temperature",
        CONF_DISABLED_BY_DEFAULT: False,
    }
    await _setup_entity_impl(var1, config1, "sensor")

    # Get object ID from first entity (stored in config, emitted later by finalize)
    object_id1 = extract_object_id_from_config(config1)
    assert object_id1 == "temperature"

    # Set up second entity with different name
    config2 = {
        CONF_NAME: "Humidity",
        CONF_DISABLED_BY_DEFAULT: False,
    }
    await _setup_entity_impl(var2, config2, "sensor")

    # Get object ID from second entity
    object_id2 = extract_object_id_from_config(config2)
    assert object_id2 == "humidity"


@pytest.mark.asyncio
async def test_setup_entity_different_platforms(
    setup_test_environment: list[str],
) -> None:
    """Test that same name on different platforms doesn't conflict."""

    # Create mock entities
    sensor = MockObj("sensor1")
    binary_sensor = MockObj("binary_sensor1")
    text_sensor = MockObj("text_sensor1")

    config = {
        CONF_NAME: "Status",
        CONF_DISABLED_BY_DEFAULT: False,
    }

    # Set up entities on different platforms
    platforms = [
        (sensor, "sensor"),
        (binary_sensor, "binary_sensor"),
        (text_sensor, "text_sensor"),
    ]

    for var, platform in platforms:
        await _setup_entity_impl(var, config, platform)

    # All should get the same object ID (name stored in config, not platform-specific)
    assert extract_object_id_from_config(config) == "status"


@pytest.fixture
def mock_get_variable() -> Generator[dict[ID, MockObj], None, None]:
    """Mock get_variable to return test devices."""
    devices = {}
    original_get_variable = entity_helpers.get_variable

    async def _mock_get_variable(device_id: ID) -> MockObj:
        if device_id in devices:
            return devices[device_id]
        return await original_get_variable(device_id)

    entity_helpers.get_variable = _mock_get_variable
    yield devices
    # Clean up
    entity_helpers.get_variable = original_get_variable


@pytest.mark.asyncio
async def test_setup_entity_with_devices(
    setup_test_environment: list[str], mock_get_variable: dict[ID, MockObj]
) -> None:
    """Test that same name on different devices doesn't conflict."""

    # Create mock devices
    device1_id = ID("device1", type="Device")
    device2_id = ID("device2", type="Device")
    device1 = MockObj("device1_obj")
    device2 = MockObj("device2_obj")

    # Register devices with the mock
    mock_get_variable[device1_id] = device1
    mock_get_variable[device2_id] = device2

    # Create sensors with same name on different devices
    sensor1 = MockObj("sensor1")
    sensor2 = MockObj("sensor2")

    config1 = {
        CONF_NAME: "Temperature",
        CONF_DEVICE_ID: device1_id,
        CONF_DISABLED_BY_DEFAULT: False,
    }

    config2 = {
        CONF_NAME: "Temperature",
        CONF_DEVICE_ID: device2_id,
        CONF_DISABLED_BY_DEFAULT: False,
    }

    # Get object IDs
    for var, config in [(sensor1, config1), (sensor2, config2)]:
        await _setup_entity_impl(var, config, "sensor")

    # Both should get base object ID without suffix (different devices)
    assert extract_object_id_from_config(config1) == "temperature"
    assert extract_object_id_from_config(config2) == "temperature"


@pytest.mark.asyncio
async def test_setup_entity_empty_name(setup_test_environment: list[str]) -> None:
    """Test setup_entity with empty entity name."""

    var = MockObj("sensor1")

    config = {
        CONF_NAME: "",
        CONF_DISABLED_BY_DEFAULT: False,
    }

    await _setup_entity_impl(var, config, "sensor")

    object_id = extract_object_id_from_config(config)
    # Should use friendly name
    assert object_id == "test_device"


@pytest.mark.asyncio
async def test_setup_entity_special_characters(
    setup_test_environment: list[str],
) -> None:
    """Test setup_entity with names containing special characters."""

    var = MockObj("sensor1")

    config = {
        CONF_NAME: "Temperature Sensor!",
        CONF_DISABLED_BY_DEFAULT: False,
    }

    await _setup_entity_impl(var, config, "sensor")
    object_id = extract_object_id_from_config(config)

    # Special characters should be sanitized
    assert object_id == "temperature_sensor_"


@pytest.mark.asyncio
async def test_setup_entity_with_icon(setup_test_environment: list[str]) -> None:
    """Test setup_entity sets icon correctly."""

    var = MockObj("sensor1")

    config = {
        CONF_NAME: "Temperature",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_ICON: "mdi:thermometer",
    }

    await _setup_entity_impl(var, config, "sensor")

    # Check icon index was stored in config for finalize_entity_strings
    assert config.get("_entity_icon_idx", 0) > 0


@pytest.mark.asyncio
async def test_setup_entity_disabled_by_default(
    setup_test_environment: list[str],
) -> None:
    """Test setup_entity sets disabled_by_default correctly."""

    var = MockObj("sensor1")

    config = {
        CONF_NAME: "Temperature",
        CONF_DISABLED_BY_DEFAULT: True,
    }

    await _setup_entity_impl(var, config, "sensor")

    # disabled_by_default is now packed into config for configure_entity_()
    assert config.get("_entity_disabled_by_default") == 1


def test_entity_duplicate_validator() -> None:
    """Test the entity_duplicate_validator function."""
    # Create validator for sensor platform
    validator = entity_duplicate_validator("sensor")

    # First entity should pass
    config1 = {CONF_NAME: "Temperature"}
    validated1 = validator(config1)
    assert validated1 == config1
    temperature_key = ("", "sensor", fnv1_hash_name("Temperature"))
    assert temperature_key in CORE.unique_ids
    # Check metadata was stored
    metadata = CORE.unique_ids[temperature_key]
    assert metadata["name"] == "Temperature"
    assert metadata["platform"] == "sensor"

    # Second entity with different name should pass
    config2 = {CONF_NAME: "Humidity"}
    validated2 = validator(config2)
    assert validated2 == config2
    humidity_key = ("", "sensor", fnv1_hash_name("Humidity"))
    assert humidity_key in CORE.unique_ids
    metadata2 = CORE.unique_ids[humidity_key]
    assert metadata2["name"] == "Humidity"

    # Duplicate entity should fail
    config3 = {CONF_NAME: "Temperature"}
    with pytest.raises(
        Invalid, match=r"Duplicate sensor entity with name 'Temperature' found"
    ):
        validator(config3)


def test_entity_duplicate_validator_with_devices() -> None:
    """Test entity_duplicate_validator with devices."""
    # Create validator for sensor platform
    validator = entity_duplicate_validator("sensor")

    # Create mock device IDs
    device1 = ID("device1", type="Device")
    device2 = ID("device2", type="Device")

    # Same name on different devices should pass
    name_hash = fnv1_hash_name("Temperature")
    config1 = {CONF_NAME: "Temperature", CONF_DEVICE_ID: device1}
    validated1 = validator(config1)
    assert validated1 == config1
    assert ("device1", "sensor", name_hash) in CORE.unique_ids
    metadata1 = CORE.unique_ids[("device1", "sensor", name_hash)]
    assert metadata1["device_id"] == "device1"

    config2 = {CONF_NAME: "Temperature", CONF_DEVICE_ID: device2}
    validated2 = validator(config2)
    assert validated2 == config2
    assert ("device2", "sensor", name_hash) in CORE.unique_ids
    metadata2 = CORE.unique_ids[("device2", "sensor", name_hash)]
    assert metadata2["device_id"] == "device2"

    # Duplicate on same device should fail
    config3 = {CONF_NAME: "Temperature", CONF_DEVICE_ID: device1}
    with pytest.raises(
        Invalid,
        match=r"Duplicate sensor entity with name 'Temperature' found on device 'device1'",
    ):
        validator(config3)


def test_duplicate_entity_yaml_validation(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that duplicate entity names are caught during YAML config validation."""
    result = load_config_from_fixture(yaml_file, "duplicate_entity.yaml", FIXTURES_DIR)
    assert result is None

    # Check for the duplicate entity error message
    captured = capsys.readouterr()
    assert "Duplicate sensor entity with name 'Temperature' found" in captured.out


def test_duplicate_entity_with_devices_yaml_validation(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test duplicate entity validation with devices."""
    result = load_config_from_fixture(
        yaml_file, "duplicate_entity_with_devices.yaml", FIXTURES_DIR
    )
    assert result is None

    # Check for the duplicate entity error message with device
    captured = capsys.readouterr()
    assert (
        "Duplicate sensor entity with name 'Temperature' found on device 'device1'"
        in captured.out
    )


def test_entity_different_platforms_yaml_validation(
    yaml_file: Callable[[str], str],
) -> None:
    """Test that same entity name on different platforms is allowed."""
    result = load_config_from_fixture(
        yaml_file, "entity_different_platforms.yaml", FIXTURES_DIR
    )
    # This should succeed
    assert result is not None


@pytest.mark.parametrize(
    ("fixture", "message"),
    [
        (
            "object_id_conflict_mqtt.yaml",
            "mqtt builds default topics and discovery topics from the entity object_id",
        ),
        (
            "object_id_conflict_prometheus.yaml",
            "prometheus builds metric labels from the entity object_id",
        ),
    ],
)
def test_object_id_conflict_yaml_validation(
    yaml_file: Callable[[str], str],
    capsys: pytest.CaptureFixture[str],
    fixture: str,
    message: str,
) -> None:
    """Test that names sanitizing to the same object_id fail with mqtt or prometheus."""
    result = load_config_from_fixture(yaml_file, fixture, FIXTURES_DIR)
    assert result is None

    captured = capsys.readouterr()
    assert message in captured.out


def test_object_id_conflict_without_mqtt_yaml_validation(
    yaml_file: Callable[[str], str],
) -> None:
    """Test that names sanitizing to the same object_id pass without mqtt/prometheus."""
    result = load_config_from_fixture(
        yaml_file, "object_id_conflict_no_mqtt.yaml", FIXTURES_DIR
    )
    # This should succeed
    assert result is not None


def test_entity_duplicate_validator_error_message() -> None:
    """Test that duplicate entity error messages include helpful metadata."""
    # Create validator for sensor platform
    validator = entity_duplicate_validator("sensor")

    # Set current component to simulate validation context for uptime sensor
    CORE.current_component = "sensor.uptime"

    # First entity should pass
    config1 = {CONF_NAME: "Battery", CONF_ID: ID("battery_1")}
    validated1 = validator(config1)
    assert validated1 == config1

    # Reset component to simulate template sensor
    CORE.current_component = "sensor.template"

    # Duplicate entity should fail with detailed error
    config2 = {CONF_NAME: "Battery", CONF_ID: ID("battery_2")}
    with pytest.raises(
        Invalid,
        match=r"Duplicate sensor entity with name 'Battery' found.*"
        r"Conflicts with entity 'Battery' \(id: battery_1\) from component 'sensor\.uptime'",
    ):
        validator(config2)

    # Clean up
    CORE.current_component = None


def test_entity_conflict_between_components_yaml(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that conflicts between different components show helpful error messages."""
    result = load_config_from_fixture(
        yaml_file, "entity_conflict_components.yaml", FIXTURES_DIR
    )
    assert result is None

    # Check for the enhanced error message
    captured = capsys.readouterr()
    # The error should mention both the conflict and which component created it
    assert "Duplicate sensor entity with name 'Battery' found" in captured.out
    # Should mention it conflicts with an entity from a specific sensor platform
    assert "from component 'sensor." in captured.out
    # Should show it's a conflict between wifi_signal and template
    assert "sensor.wifi_signal" in captured.out or "sensor.template" in captured.out


def test_entity_duplicate_validator_internal_entities() -> None:
    """Test that internal entities are excluded from duplicate name validation."""
    # Create validator for sensor platform
    validator = entity_duplicate_validator("sensor")

    # First entity should pass
    config1 = {CONF_NAME: "Temperature"}
    validated1 = validator(config1)
    assert validated1 == config1
    # New format includes device_id (empty string for main device)
    temperature_key = ("", "sensor", fnv1_hash_name("Temperature"))
    assert temperature_key in CORE.unique_ids

    # Internal entity with same name should pass (not added to unique_ids)
    config2 = {CONF_NAME: "Temperature", CONF_INTERNAL: True}
    validated2 = validator(config2)
    assert validated2 == config2
    # Internal entity should not be added to unique_ids
    # Count how many times the key appears (should still be 1)
    count = sum(1 for k in CORE.unique_ids if k == temperature_key)
    assert count == 1

    # Another internal entity with same name should also pass
    config3 = {CONF_NAME: "Temperature", CONF_INTERNAL: True}
    validated3 = validator(config3)
    assert validated3 == config3
    # Still only one entry in unique_ids (from the non-internal entity)
    count = sum(1 for k in CORE.unique_ids if k == temperature_key)
    assert count == 1

    # Non-internal entity with same name should fail
    config4 = {CONF_NAME: "Temperature"}
    with pytest.raises(
        Invalid, match=r"Duplicate sensor entity with name 'Temperature' found"
    ):
        validator(config4)


def test_empty_or_null_device_id_on_entity() -> None:
    """Test that empty or null device IDs are handled correctly."""
    # Create validator for sensor platform
    validator = entity_duplicate_validator("sensor")

    # Entity with empty device_id should pass
    config1 = {CONF_NAME: "Battery", CONF_DEVICE_ID: ""}
    validated1 = validator(config1)
    assert validated1 == config1

    # Entity with None device_id should pass
    config2 = {CONF_NAME: "Temperature", CONF_DEVICE_ID: None}
    validated2 = validator(config2)
    assert validated2 == config2


def test_entity_duplicate_validator_non_ascii_names() -> None:
    """Test that distinct non-ASCII names no longer collide.

    These names used to be rejected because both sanitize to only underscores;
    the entity key now hashes the raw name so they stay distinct.
    """
    # Create validator for binary_sensor platform
    validator = entity_duplicate_validator("binary_sensor")

    # Both Russian sensors should pass even though they sanitize identically
    config1 = {CONF_NAME: "Датчик открытия основного крана"}
    validated1 = validator(config1)
    assert validated1 == config1

    config2 = {CONF_NAME: "Датчик закрытия основного крана"}
    validated2 = validator(config2)
    assert validated2 == config2

    # An exact duplicate still fails
    config3 = {CONF_NAME: "Датчик открытия основного крана"}
    with pytest.raises(
        Invalid,
        match=r"Duplicate binary_sensor entity with name 'Датчик открытия основного крана' found",
    ):
        validator(config3)


def test_entity_duplicate_validator_hash_collision() -> None:
    """Test that two different names with the same FNV-1 hash are rejected."""
    # Brute-forced FNV-1 32-bit collision pair; both hash to 0x0ee5ff7b
    name_a = "Sensor m2CZ"
    name_b = "Sensor qCaa"
    assert name_a != name_b
    assert fnv1_hash_name(name_a) == fnv1_hash_name(name_b)

    validator = entity_duplicate_validator("sensor")

    config1 = {CONF_NAME: name_a}
    validated1 = validator(config1)
    assert validated1 == config1

    config2 = {CONF_NAME: name_b}
    with pytest.raises(
        Invalid,
        match=re.compile(
            rf"Duplicate sensor entity with name '{name_b}' found.*"
            rf"The names '{name_b}' and '{name_a}' produce the.*"
            r"same entity key hash \(0x0ee5ff7b\).*"
            r"To fix: Rename one of the entities",
            re.DOTALL,
        ),
    ):
        validator(config2)


def test_object_id_conflicts_rejected_by_component_validator() -> None:
    """Test that object_id conflicts pass entity validation but fail for mqtt/prometheus."""
    validator = entity_duplicate_validator("sensor")

    # Both names validate fine in general (distinct raw names, distinct keys)
    validator({CONF_NAME: "Датчик открытия"})
    validator({CONF_NAME: "Датчик закрытия"})

    # A component that addresses entities by object_id must reject the config
    component_validator = validate_no_object_id_conflicts(
        "mqtt builds default topics from the entity object_id"
    )
    with pytest.raises(
        Invalid,
        match=re.compile(
            r"mqtt builds default topics from the entity object_id.*"
            r"sensor entities 'Датчик открытия', 'Датчик закрытия' "
            r"share the object_id '_______________'.*"
            r"To fix: Add unique ASCII characters",
            re.DOTALL,
        ),
    ):
        component_validator({})


def test_object_id_conflicts_skipped_in_testing_mode() -> None:
    """Test that testing_mode skips the conflict check, as used for grouped testing."""
    validator = entity_duplicate_validator("sensor")
    validator({CONF_NAME: "Датчик открытия"})
    validator({CONF_NAME: "Датчик закрытия"})

    component_validator = validate_no_object_id_conflicts(
        "mqtt builds default topics from the entity object_id"
    )
    CORE.testing_mode = True
    try:
        config: dict = {}
        assert component_validator(config) is config
    finally:
        CORE.testing_mode = False


def test_object_id_conflicts_device_scoped() -> None:
    """Test that the object_id conflict check is scoped per device.

    Same-named entities on different sub-devices were accepted before entity keys
    moved to raw names, so the check keeps that scope; conflicts within one device
    are still reported with the device named in the message.
    """
    validator = entity_duplicate_validator("sensor")
    validator({CONF_NAME: "Temperature", CONF_DEVICE_ID: ID("device1", type="Device")})
    validator({CONF_NAME: "Temperature", CONF_DEVICE_ID: ID("device2", type="Device")})

    component_validator = validate_no_object_id_conflicts(
        "prometheus builds metric labels from the entity object_id"
    )
    config: dict = {}
    assert component_validator(config) is config

    # Two names sanitizing identically on the same sub-device still conflict
    validator(
        {CONF_NAME: "Датчик открытия", CONF_DEVICE_ID: ID("device1", type="Device")}
    )
    validator(
        {CONF_NAME: "Датчик закрытия", CONF_DEVICE_ID: ID("device1", type="Device")}
    )
    with pytest.raises(
        Invalid,
        match=re.compile(
            r"prometheus builds metric labels.*on device 'device1'", re.DOTALL
        ),
    ):
        component_validator({})


def test_entity_duplicate_validator_same_name_no_enhanced_message() -> None:
    """Test that identical names don't show the enhanced message."""
    # Create validator for sensor platform
    validator = entity_duplicate_validator("sensor")

    # First entity should pass
    config1 = {CONF_NAME: "Temperature"}
    validated1 = validator(config1)
    assert validated1 == config1

    # Second entity with exact same name should fail without enhanced message
    config2 = {CONF_NAME: "Temperature"}
    with pytest.raises(
        Invalid,
        match=r"Duplicate sensor entity with name 'Temperature' found.*"
        r"Each entity on a device must have a unique name within its platform\.$",
    ):
        validator(config2)


@pytest.mark.asyncio
async def test_setup_entity_empty_name_with_device(
    setup_test_environment: list[str],
) -> None:
    """Test setup_entity with empty entity name on a sub-device.

    For empty-name entities, Python passes 0 and C++ calculates the hash
    at runtime from the device's actual name.
    """
    added_expressions = setup_test_environment

    # Mock get_variable to return a mock device
    original_get_variable = entity_helpers.get_variable

    async def mock_get_variable(id_: ID) -> MockObj:
        return MockObj("sub_device_1")

    entity_helpers.get_variable = mock_get_variable

    var = MockObj("sensor1")
    device_id = ID("sub_device_1", type="Device")

    config = {
        CONF_NAME: "",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_DEVICE_ID: device_id,
    }

    await _setup_entity_impl(var, config, "sensor")

    entity_helpers.get_variable = original_get_variable

    # Check that set_device_ was called (separate protected call, accessible via friend)
    assert any("sensor1.set_device_" in expr for expr in added_expressions)

    # For empty-name entities, Python stores hash 0 - C++ calculates hash at runtime
    assert config.get("_entity_name") == ""
    assert config.get("_entity_key") == 0


@pytest.mark.asyncio
async def test_setup_entity_empty_name_with_mac_suffix(
    setup_test_environment: list[str],
) -> None:
    """Test setup_entity with empty name and MAC suffix enabled.

    For empty-name entities, Python passes 0 and C++ calculates the hash
    at runtime from friendly_name (bug-for-bug compatibility).
    """

    # Set up CORE.config with name_add_mac_suffix enabled
    CORE.config = {"name_add_mac_suffix": True}
    # Set friendly_name to a specific value
    CORE.friendly_name = "My Device"

    var = MockObj("sensor1")

    config = {
        CONF_NAME: "",
        CONF_DISABLED_BY_DEFAULT: False,
    }

    await _setup_entity_impl(var, config, "sensor")

    # For empty-name entities, Python stores hash 0 - C++ calculates hash at runtime
    assert config.get("_entity_name") == ""
    assert config.get("_entity_key") == 0


@pytest.mark.asyncio
async def test_setup_entity_empty_name_with_mac_suffix_no_friendly_name(
    setup_test_environment: list[str],
) -> None:
    """Test setup_entity with empty name, MAC suffix enabled, but no friendly_name.

    For empty-name entities, Python passes 0 and C++ calculates the hash
    at runtime. In this case C++ will hash the empty friendly_name
    (bug-for-bug compatibility).
    """

    # Set up CORE.config with name_add_mac_suffix enabled
    CORE.config = {"name_add_mac_suffix": True}
    # Set friendly_name to empty
    CORE.friendly_name = ""

    var = MockObj("sensor1")

    config = {
        CONF_NAME: "",
        CONF_DISABLED_BY_DEFAULT: False,
    }

    await _setup_entity_impl(var, config, "sensor")

    # For empty-name entities, Python stores hash 0 - C++ calculates hash at runtime
    assert config.get("_entity_name") == ""
    assert config.get("_entity_key") == 0


@pytest.mark.asyncio
async def test_setup_entity_empty_name_no_mac_suffix_no_friendly_name(
    setup_test_environment: list[str],
) -> None:
    """Test setup_entity with empty name, no MAC suffix, and no friendly_name.

    For empty-name entities, Python passes 0 and C++ calculates the hash
    at runtime from the device name.
    """

    # No MAC suffix (either not set or False)
    CORE.config = {}
    # No friendly_name
    CORE.friendly_name = ""
    # Device name is set
    CORE.name = "my-test-device"

    var = MockObj("sensor1")

    config = {
        CONF_NAME: "",
        CONF_DISABLED_BY_DEFAULT: False,
    }

    await _setup_entity_impl(var, config, "sensor")

    # For empty-name entities, Python stores hash 0 - C++ calculates hash at runtime
    assert config.get("_entity_name") == ""
    assert config.get("_entity_key") == 0


def test_register_string_overflow() -> None:
    """Test _register_string raises ValueError when max count is exceeded."""
    category: dict[str, int] = {}
    for i in range(3):
        _register_string(f"val_{i}", category, 3, "test")
    with pytest.raises(ValueError, match="Too many unique test values"):
        _register_string("overflow", category, 3, "test")


def test_register_icon_max_length() -> None:
    """Test register_icon rejects icons exceeding 63 characters."""
    # 63 chars should succeed
    max_icon = "mdi:" + "a" * 59  # 63 total
    idx = register_icon(max_icon)
    assert idx > 0

    # 64 chars should fail
    too_long = "mdi:" + "a" * 60  # 64 total
    with pytest.raises(ValueError, match="Icon string too long"):
        register_icon(too_long)

    # Empty string returns 0
    assert register_icon("") == 0


def test_register_device_class_max_length() -> None:
    """Test register_device_class rejects device classes exceeding 47 characters."""
    # 47 chars should succeed
    max_dc = "a" * 47
    idx = register_device_class(max_dc)
    assert idx > 0

    # 48 chars should fail
    too_long = "a" * 48
    with pytest.raises(ValueError, match="Device class string too long"):
        register_device_class(too_long)

    # Empty string returns 0
    assert register_device_class("") == 0


def test_register_unit_of_measurement_max_length() -> None:
    """Test register_unit_of_measurement rejects units exceeding 63 characters."""
    # 63 chars should succeed
    max_uom = "a" * 63
    idx = register_unit_of_measurement(max_uom)
    assert idx > 0

    # 64 chars should fail
    too_long = "a" * 64
    with pytest.raises(ValueError, match="Unit of measurement string too long"):
        register_unit_of_measurement(too_long)

    # Empty string returns 0
    assert register_unit_of_measurement("") == 0


@pytest.mark.asyncio
async def test_setup_entity_with_entity_category(
    setup_test_environment: list[str],
) -> None:
    """Test entity_category is packed correctly through the full setup flow."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Temperature",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_ENTITY_CATEGORY: "diagnostic",
    }
    await _setup_entity_impl(var, config, "sensor")
    finalize_entity_strings(var, config)
    packed = _extract_packed_value(added_expressions)
    assert packed != 0
    assert "category:diagnostic" in added_expressions[0]


@pytest.mark.asyncio
async def test_setup_entity_direct_call(setup_test_environment: list[str]) -> None:
    """Test setup_entity in direct call mode (legacy / backward compat)."""
    added_expressions = setup_test_environment

    var = MockObj("camera1")
    config = {
        CONF_NAME: "My Camera",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_ICON: "mdi:camera",
    }

    # Direct call mode: await setup_entity(var, config, "camera")
    await setup_entity(var, config, "camera")

    # Should have emitted configure_entity_
    object_id = extract_object_id_from_expressions(added_expressions)
    assert object_id == "my_camera"

    # Icon index should have been stored and finalized
    assert config.get("_entity_icon_idx", 0) > 0


@pytest.mark.asyncio
async def test_setup_entity_decorator_mode(setup_test_environment: list[str]) -> None:
    """Test setup_entity in decorator mode."""
    added_expressions = setup_test_environment

    body_called = False

    @setup_entity("sensor")
    async def my_setup(var, config):
        nonlocal body_called
        body_called = True

    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Temperature",
        CONF_DISABLED_BY_DEFAULT: False,
    }

    await my_setup(var, config)

    assert body_called
    object_id = extract_object_id_from_expressions(added_expressions)
    assert object_id == "temperature"


# Tests for finalize_entity_strings packing
#
# These tests verify that flags and string indices produce non-zero packed values
# and correct inline comments. The actual bit layout correctness (Python _*_SHIFT
# matching C++ ENTITY_FIELD_*_SHIFT) is verified end-to-end by the integration
# test test_host_mode_entity_fields, which compiles firmware and checks values
# via the native API.


def _extract_packed_value(expressions: list[str]) -> int:
    """Extract the third argument (packed value) from a configure_entity_() call."""
    for expr in expressions:
        if "configure_entity_" in expr:
            # Match the last integer argument before the closing ");"
            match = re.search(r",\s*(\d+)\s*\)", expr)
            if match:
                return int(match.group(1))
    raise AssertionError("No configure_entity_ call found")


@pytest.mark.asyncio
async def test_finalize_no_flags(setup_test_environment: list[str]) -> None:
    """Test entity with no special flags — packed value is 0, no comment."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Test",
        CONF_DISABLED_BY_DEFAULT: False,
    }
    await _setup_entity_impl(var, config, "sensor")
    finalize_entity_strings(var, config)
    packed = _extract_packed_value(added_expressions)
    assert packed == 0
    assert "//" not in added_expressions[0]
    # Names go through ESPHOME_PSTR so they stay in flash on ESP8266
    assert 'ESPHOME_PSTR("Test")' in added_expressions[0]


@pytest.mark.asyncio
async def test_finalize_internal(setup_test_environment: list[str]) -> None:
    """Test entity with internal=True packs the internal flag."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Test",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_INTERNAL: True,
    }
    await _setup_entity_impl(var, config, "sensor")
    finalize_entity_strings(var, config)
    packed = _extract_packed_value(added_expressions)
    assert packed != 0
    assert "// internal" in added_expressions[0]


@pytest.mark.asyncio
async def test_finalize_disabled_by_default(
    setup_test_environment: list[str],
) -> None:
    """Test entity with disabled_by_default=True packs the flag."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Test",
        CONF_DISABLED_BY_DEFAULT: True,
    }
    await _setup_entity_impl(var, config, "sensor")
    finalize_entity_strings(var, config)
    packed = _extract_packed_value(added_expressions)
    assert packed != 0
    assert "// disabled_by_default" in added_expressions[0]


@pytest.mark.asyncio
async def test_finalize_entity_category(
    setup_test_environment: list[str],
) -> None:
    """Test entity_category values are packed and described in comment."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")

    # Test diagnostic
    config = {
        CONF_NAME: "Test",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_ENTITY_CATEGORY: "diagnostic",
    }
    await _setup_entity_impl(var, config, "sensor")
    finalize_entity_strings(var, config)
    packed_diag = _extract_packed_value(added_expressions)
    assert packed_diag != 0
    assert "category:diagnostic" in added_expressions[0]

    # Test config — different packed value
    added_expressions.clear()
    config2 = {
        CONF_NAME: "Test2",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_ENTITY_CATEGORY: "config",
    }
    await _setup_entity_impl(var, config2, "sensor")
    finalize_entity_strings(var, config2)
    packed_cfg = _extract_packed_value(added_expressions)
    assert packed_cfg != 0
    assert packed_cfg != packed_diag
    assert "category:config" in added_expressions[0]


@pytest.mark.asyncio
async def test_finalize_string_indices(
    setup_test_environment: list[str],
) -> None:
    """Test device_class, unit_of_measurement, and icon produce non-zero packed value."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Test",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_DEVICE_CLASS: "temperature",
        CONF_UNIT_OF_MEASUREMENT: "°C",
        CONF_ICON: "mdi:thermometer",
    }
    await _setup_entity_impl(var, config, "sensor")
    setup_device_class(config)
    setup_unit_of_measurement(config)
    finalize_entity_strings(var, config)
    packed = _extract_packed_value(added_expressions)
    assert packed != 0
    comment = added_expressions[0]
    assert "dc:temperature" in comment
    assert "uom:°C" in comment
    assert "icon:mdi:thermometer" in comment


@pytest.mark.asyncio
async def test_finalize_all_fields(
    setup_test_environment: list[str],
) -> None:
    """Test all fields set: flags, string indices, and comment."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Test",
        CONF_DISABLED_BY_DEFAULT: True,
        CONF_INTERNAL: True,
        CONF_ENTITY_CATEGORY: "diagnostic",
        CONF_DEVICE_CLASS: "temperature",
        CONF_UNIT_OF_MEASUREMENT: "°C",
        CONF_ICON: "mdi:thermometer",
    }
    await _setup_entity_impl(var, config, "sensor")
    setup_device_class(config)
    setup_unit_of_measurement(config)
    finalize_entity_strings(var, config)
    packed = _extract_packed_value(added_expressions)
    assert packed != 0
    # Verify comment contains all flags with actual string values
    comment_line = added_expressions[0]
    assert (
        "// internal, disabled_by_default, category:diagnostic,"
        " dc:temperature, uom:°C, icon:mdi:thermometer" in comment_line
    )


@pytest.mark.asyncio
async def test_finalize_comment_sanitization(
    setup_test_environment: list[str],
) -> None:
    """Test that user strings in comments are sanitized against injection."""
    added_expressions = setup_test_environment
    var = MockObj("sensor1")
    config = {
        CONF_NAME: "Test",
        CONF_DISABLED_BY_DEFAULT: False,
        # Backslash at end would cause line splice eating next code line
        CONF_ICON: "mdi:evil\\",
    }
    await _setup_entity_impl(var, config, "sensor")
    finalize_entity_strings(var, config)
    comment_line = added_expressions[0]
    # Backslash must be replaced to prevent line splice
    assert "\\" not in comment_line
    assert "mdi:evil/" in comment_line

    added_expressions.clear()
    config2 = {
        CONF_NAME: "Test2",
        CONF_DISABLED_BY_DEFAULT: False,
        CONF_ICON: "mdi:evil\nINJECTED_CODE();",
    }
    await _setup_entity_impl(var, config2, "sensor")
    finalize_entity_strings(var, config2)
    comment_line = added_expressions[0]
    # Newline must be replaced to prevent breaking out of comment
    assert "\n" not in comment_line
    assert "INJECTED_CODE" in comment_line  # still visible but safe in comment


@pytest.mark.parametrize(
    ("value", "warns"),
    [
        ("coordinator", True),
        ("enable", False),
        ("force", False),
        ("default", False),
    ],
)
def test_check_report_deprecation(
    value: str, warns: bool, caplog: pytest.LogCaptureFixture
) -> None:
    """Deprecated zigbee report options warn; the value always passes through."""
    with caplog.at_level(logging.WARNING):
        assert _check_report_deprecation(value) == value
    assert ("deprecated" in caplog.text) is warns


def test_lazy_load_validator_defers_import() -> None:
    """The validator no-ops without importing unless the component is loaded."""
    validator = lazy_load_validator("zigbee", "validate_binary_sensor")
    config = {CONF_NAME: "test"}

    with (
        patch.object(CORE, "loaded_integrations", set()),
        patch("esphome.core.entity_helpers.import_module") as import_mock,
    ):
        assert validator(config) is config
        import_mock.assert_not_called()

        CORE.loaded_integrations.add("zigbee")
        delegate = import_mock.return_value.validate_binary_sensor
        delegate.return_value = {CONF_NAME: "validated"}
        assert validator(config) == {CONF_NAME: "validated"}
        import_mock.assert_called_once_with("esphome.components.zigbee")
        delegate.assert_called_once_with(config)


@pytest.mark.asyncio
async def test_lazy_load_setup_defers_import() -> None:
    """The setup hook no-ops without importing unless the component is loaded."""
    with (
        patch.object(CORE, "loaded_integrations", set()),
        patch("esphome.core.entity_helpers.import_module") as import_mock,
    ):
        await lazy_load_setup("zigbee", "setup_number", "var", {}, 0, 10, 1)
        import_mock.assert_not_called()

        CORE.loaded_integrations.add("zigbee")
        import_mock.return_value.setup_number = AsyncMock()
        await lazy_load_setup("zigbee", "setup_number", "var", {}, 0, 10, 1)
        import_mock.assert_called_once_with("esphome.components.zigbee")
        import_mock.return_value.setup_number.assert_awaited_once_with(
            "var", {}, 0, 10, 1
        )


@pytest.mark.asyncio
async def test_lazy_load_setup_names_missing_hook() -> None:
    with (
        patch.object(CORE, "loaded_integrations", {"zigbee"}),
        pytest.raises(ValueError, match="no_such_hook"),
    ):
        await lazy_load_setup("zigbee", "no_such_hook", "var", {})


def test_lazy_load_validator_rejects_unknown_component() -> None:
    """A typo in the component name fails at schema construction."""
    with pytest.raises(ValueError, match="no_such_component"):
        lazy_load_validator("no_such_component", "validate_binary_sensor")


def test_lazy_load_validator_names_missing_hook() -> None:
    """A missing hook raises a clear error naming the component and hook."""
    validator = lazy_load_validator("zigbee", "no_such_hook")

    with (
        patch.object(CORE, "loaded_integrations", {"zigbee"}),
        patch("esphome.core.entity_helpers.import_module") as import_mock,
        pytest.raises(ValueError, match="no_such_hook"),
    ):
        del import_mock.return_value.no_such_hook
        validator({})


def test_integration_class_handles_match_owning_definitions() -> None:
    """The cheap class handles must stay string-equal to the integrations'
    own declarations, or use_id/declare_id resolution silently drifts."""
    from esphome.components import mqtt, web_server

    mqtt_handle = mqtt_component_class("MQTTBinarySensorComponent")
    assert str(mqtt_handle) == str(mqtt.MQTTBinarySensorComponent)
    assert mqtt_handle.inherits_from(mqtt.MQTTComponent)
    assert mqtt.MQTTBinarySensorComponent.inherits_from(entity_helpers._MQTTComponent)

    assert str(entity_helpers._WebServer) == str(web_server.WebServer)
    assert entity_helpers._WebServer.inherits_from(web_server.WebServer)
    assert web_server.WebServer.inherits_from(entity_helpers._WebServer)


@cache
def _component_calls_by_name() -> dict[str, list[tuple[Path, ast.Call]]]:
    components = Path(entity_helpers.__file__).parent.parent / "components"
    calls: dict[str, list[tuple[Path, ast.Call]]] = {}
    for path in components.rglob("*.py"):
        for node in ast.walk(ast.parse(path.read_text(encoding="utf-8"))):
            if isinstance(node, ast.Call) and (name := getattr(node.func, "id", None)):
                calls.setdefault(name, []).append((path, node))
    return calls


def _component_calls(func: str, nargs: int) -> set[tuple[str, ...]]:
    """The leading string arguments of every call to ``func`` in the component sources."""
    calls: set[tuple[str, ...]] = set()
    for path, node in _component_calls_by_name().get(func, []):
        args = node.args[:nargs]
        # A computed name would escape the checks below
        assert all(
            isinstance(arg, ast.Constant) and isinstance(arg.value, str) for arg in args
        ), f"{path}:{node.lineno} {func} needs string literal arguments"
        calls.add(tuple(arg.value for arg in args))
    return calls


def test_mqtt_component_class_names_exist() -> None:
    """Every mqtt_component_class("...") call names a class mqtt declares."""
    from esphome.components import mqtt

    names = _component_calls("mqtt_component_class", 1)
    assert ("MQTTSensorComponent",) in names
    for (name,) in names:
        assert str(mqtt_component_class(name)) == str(getattr(mqtt, name)), name


def test_lazy_load_targets_exist() -> None:
    """Every lazy_load_validator/lazy_load_setup call names a real component hook."""
    calls = _component_calls("lazy_load_validator", 2) | _component_calls(
        "lazy_load_setup", 2
    )
    assert ("zigbee", "setup_switch") in calls
    for component, name in calls:
        module = import_module(f"esphome.components.{component}")
        assert getattr(module, name, None) is not None, (component, name)


def test_datetime_time_handle_matches_time_component() -> None:
    from esphome.components import datetime, time

    assert str(datetime._RealTimeClock) == str(time.RealTimeClock)


def test_zigbee_endpoint_needs_only_zigbee() -> None:
    """nRF52 builds load zigbee without esp32."""
    with patch.object(CORE, "loaded_integrations", {"zigbee"}):
        assert entity_helpers.ZIGBEE_BASE_ENTITY_SCHEMA({"endpoint": 17}) == {
            "endpoint": 17
        }


def test_zigbee_entity_schema_cluster_options() -> None:
    """The cluster key only exists for esp32 + zigbee and is limited to the
    platform's options, with the first option as its default."""
    schema = entity_helpers.ZIGBEE_BINARY_SENSOR_SCHEMA

    with patch.object(CORE, "loaded_integrations", set()):
        assert schema({}) == {}
        with pytest.raises(Invalid, match="requires component zigbee"):
            schema({CONF_CLUSTER: "generic"})

    with patch.object(CORE, "loaded_integrations", {"esp32", "zigbee"}):
        assert schema({}) == {CONF_CLUSTER: "generic"}
        assert schema({CONF_CLUSTER: "Device_Class"}) == {CONF_CLUSTER: "device_class"}
        with pytest.raises(Invalid, match="Unknown value 'on_off'"):
            schema({CONF_CLUSTER: "on_off"})

    with patch.object(CORE, "loaded_integrations", {"nrf52", "zigbee"}):
        assert CONF_CLUSTER not in schema({})
        with pytest.raises(Invalid, match="requires component esp32"):
            schema({CONF_CLUSTER: "generic"})


@pytest.mark.asyncio
async def test_sub_entities_creates_and_sets(
    monkeypatch: pytest.MonkeyPatch, setup_test_environment: list[str]
) -> None:
    """A configured key creates the entity, sets the parent before the setter and returns it."""
    calls: list[tuple[Any, ...]] = []
    created = MockObj("child")

    async def new_entity(conf: dict[str, Any], *args: Any, **kwargs: Any) -> MockObj:
        calls.append((conf, args, kwargs))
        return created

    async def fake_register_parented(var: MockObj, parent: MockObj) -> None:
        setup_test_environment.append(f"parent {var} {parent}")

    monkeypatch.setattr(entity_helpers.cg, "register_parented", fake_register_parented)
    hub = MockObj("hub", "->")
    conf = {CONF_ID: ID("child")}
    sub = entity_helpers.SubEntities(new_entity, {"child": conf}, parent=hub)

    assert await sub("child", hub.set_child, 1, step=2) is created
    assert calls == [(conf, (1,), {"step": 2})]
    assert setup_test_environment == ["parent child hub", "hub->set_child(child)"]


@pytest.mark.asyncio
async def test_sub_entities_missing_key(setup_test_environment: list[str]) -> None:
    """A missing key creates nothing and emits no code."""

    async def new_entity(conf: dict[str, Any]) -> MockObj:
        raise AssertionError("must not be called")

    hub = MockObj("hub", "->")
    sub = entity_helpers.SubEntities(new_entity, {})

    assert await sub("child", hub.set_child) is None
    assert setup_test_environment == []


@pytest.mark.asyncio
async def test_sub_entities_without_parent(
    monkeypatch: pytest.MonkeyPatch, setup_test_environment: list[str]
) -> None:
    """Without a bound parent, register_parented is not called."""

    async def fail_register_parented(var: MockObj, parent: MockObj) -> None:
        raise AssertionError("must not be called")

    async def new_entity(conf: dict[str, Any]) -> MockObj:
        return MockObj("child")

    monkeypatch.setattr(entity_helpers.cg, "register_parented", fail_register_parented)
    hub = MockObj("hub", "->")
    sub = entity_helpers.SubEntities(new_entity, {"child": {CONF_ID: "child"}})

    assert await sub("child", hub.set_child) is not None
    assert setup_test_environment == ["hub->set_child(child)"]


async def _new_child(conf: dict[str, Any]) -> MockObj:
    return MockObj(conf[CONF_ID])


@pytest.mark.asyncio
async def test_sub_entities_hub_setter(setup_test_environment: list[str]) -> None:
    """An omitted setter is the bound hub's set_<key>_<domain>; None still means no setter."""
    hub = MockObj("hub", "->")
    config = {"temp": {CONF_ID: "t"}, "hum": {CONF_ID: "h"}}
    sub = entity_helpers.SubEntities(_new_child, config, hub=hub, domain="sensor")

    assert str(await sub("temp")) == "t"
    assert await sub("absent") is None
    await sub("hum", None)
    assert setup_test_environment == ["hub->set_temp_sensor(t)"]


@pytest.mark.parametrize(
    ("hub", "expected"),
    [
        (None, "parent->set_x_switch(x_id)"),
        (MockObj("hub", "->"), "hub->set_x_switch(x_id)"),
    ],
)
@pytest.mark.asyncio
async def test_sub_entities_hub_setter_parent_fallback(
    monkeypatch: pytest.MonkeyPatch,
    setup_test_environment: list[str],
    hub: MockObj | None,
    expected: str,
) -> None:
    """Without hub= the setter is derived on the parent; a bound hub takes precedence."""

    async def fake_register_parented(var: MockObj, parent: MockObj) -> None:
        """Parent registration is covered by test_sub_entities_creates_and_sets."""

    monkeypatch.setattr(entity_helpers.cg, "register_parented", fake_register_parented)
    sub = entity_helpers.SubEntities(
        _new_child,
        {"x": {CONF_ID: "x_id"}},
        parent=MockObj("parent", "->"),
        hub=hub,
        domain="switch",
    )

    await sub("x")
    assert setup_test_environment == [expected]


@pytest.mark.asyncio
async def test_sub_entities_each(setup_test_environment: list[str]) -> None:
    """each() creates every configured key in order and skips absent ones."""
    hub = MockObj("hub", "->")
    config = {"b": {CONF_ID: "b_id"}, "a": {CONF_ID: "a_id"}}
    sub = entity_helpers.SubEntities(_new_child, config, hub=hub, domain="switch")

    created = await sub.each("a", "missing", "b")
    assert [str(var) if var else None for var in created] == ["a_id", None, "b_id"]
    assert setup_test_environment == [
        "hub->set_a_switch(a_id)",
        "hub->set_b_switch(b_id)",
    ]


@pytest.mark.asyncio
async def test_sub_entities_hub_setter_from_id(
    monkeypatch: pytest.MonkeyPatch, setup_test_environment: list[str]
) -> None:
    """A hub bound by ID is looked up before its setter is derived."""
    hub_id = ID("my_hub")

    async def fake_get_variable(id_: ID) -> MockObj:
        assert id_ is hub_id
        return MockObj("my_hub", "->")

    monkeypatch.setattr(entity_helpers, "get_variable", fake_get_variable)
    sub = entity_helpers.SubEntities(
        _new_child, {"x": {CONF_ID: "x_id"}}, hub=hub_id, domain="number"
    )

    await sub("x")
    assert setup_test_environment == ["my_hub->set_x_number(x_id)"]


@pytest.mark.parametrize(
    ("hub", "domain", "match"),
    [
        (None, "sensor", "x: pass a setter, or bind hub="),
        (MockObj("hub", "->"), None, "x: this helper has no domain"),
    ],
)
@pytest.mark.asyncio
async def test_sub_entities_hub_setter_unbound(
    hub: MockObj | None, domain: str | None, match: str
) -> None:
    """Deriving a setter without a hub or a domain is a codegen error."""
    sub = entity_helpers.SubEntities(
        _new_child, {"x": {CONF_ID: "x_id"}}, hub=hub, domain=domain
    )

    with pytest.raises(ValueError, match=match):
        await sub("x")


@pytest.mark.asyncio
async def test_sub_entities_indexed(setup_test_environment: list[str]) -> None:
    """indexed() passes each group's position, with the prefix in the setter name."""
    created: list[tuple[str, dict[str, Any]]] = []

    async def new_entity(conf: dict[str, Any], **kwargs: Any) -> MockObj:
        created.append((conf[CONF_ID], kwargs))
        return MockObj(conf[CONF_ID])

    hub = MockObj("hub", "->")
    config = {
        "target_1": {"x": {CONF_ID: "x1"}, "y": {CONF_ID: "y1"}},
        "target_3": {"y": {CONF_ID: "y3"}},
    }
    sub = entity_helpers.SubEntities(new_entity, config, hub=hub, domain="sensor")

    await sub.indexed(("target_1", "target_2", "target_3"), "x", "y", prefix="target")
    await sub.indexed(("target_1",), "x", step=2)
    assert setup_test_environment == [
        "hub->set_target_x_sensor(0, x1)",
        "hub->set_target_y_sensor(0, y1)",
        "hub->set_target_y_sensor(2, y3)",
        "hub->set_x_sensor(0, x1)",
    ]
    assert created == [("x1", {}), ("y1", {}), ("y3", {}), ("x1", {"step": 2})]


@pytest.mark.parametrize(
    ("config_order", "expected"),
    [
        (False, ["hub->set_pv_x_sensor(0, x1)", "hub->set_pv_y_sensor(0, y1)"]),
        (True, ["hub->set_pv_y_sensor(0, y1)", "hub->set_pv_x_sensor(0, x1)"]),
    ],
)
@pytest.mark.asyncio
async def test_sub_entities_indexed_config_order(
    setup_test_environment: list[str], config_order: bool, expected: list[str]
) -> None:
    """config_order follows the user's key order, so a filter can use a sibling above it."""
    hub = MockObj("hub", "->")
    config = {"pv1": {"y": {CONF_ID: "y1"}, "other": 1, "x": {CONF_ID: "x1"}}}
    sub = entity_helpers.SubEntities(_new_child, config, hub=hub, domain="sensor")

    await sub.indexed(("pv1",), "x", "y", prefix="pv", config_order=config_order)
    assert setup_test_environment == expected


@pytest.mark.asyncio
async def test_sub_entities_indexed_group_entity(
    setup_test_environment: list[str],
) -> None:
    """Without keys each group is the entity itself."""
    hub = MockObj("hub", "->")
    config = {"zone_2": {CONF_ID: "z2"}}
    sub = entity_helpers.SubEntities(
        _new_child, config, hub=hub, domain="binary_sensor"
    )

    await sub.indexed(("zone_1", "zone_2"), prefix="zone")
    assert setup_test_environment == ["hub->set_zone_binary_sensor(1, z2)"]
    with pytest.raises(ValueError, match="without keys needs prefix="):
        await sub.indexed(("zone_1", "zone_2"))


@pytest.mark.parametrize(
    ("sub_fn", "domain"),
    [
        (sensor.sub_sensors, "sensor"),
        (binary_sensor.sub_binary_sensors, "binary_sensor"),
        (text_sensor.sub_text_sensors, "text_sensor"),
        (button.sub_buttons, "button"),
        (switch.sub_switches, "switch"),
        (number.sub_numbers, "number"),
        (select.sub_selects, "select"),
        (text.sub_texts, "text"),
    ],
)
def test_domain_sub_entities_hub(
    sub_fn: Callable[..., entity_helpers.SubEntities], domain: str
) -> None:
    """Each domain's sub helper binds hub= and names its setter suffix."""
    hub = MockObj("hub", "->")
    sub = sub_fn({}, hub=hub)
    assert sub.hub is hub
    assert sub.domain == domain


@pytest.mark.parametrize(
    ("delta_keys", "delta_section"),
    [(("step",), None), (("target", "current"), "steps")],
    ids=["flat step", "nested steps"],
)
@pytest.mark.parametrize(
    ("unit", "expected_min", "expected_step"),
    [(None, 10.0, 1.0), ("°F", 50.0, 1.8)],
    ids=["celsius entity", "fahrenheit entity"],
)
def test_convert_visual_temperatures(
    delta_keys: tuple[str, ...],
    delta_section: str | None,
    unit: str | None,
    expected_min: float,
    expected_step: float,
) -> None:
    """Absolute values and the step differences land in the entity's unit, whatever the key shape."""
    steps = dict.fromkeys(delta_keys, (1.0, "°C"))
    visual = {"min_temperature": (50.0, "°F"), "max_temperature": (30.0, None)}
    if delta_section is None:
        visual.update(steps)
    else:
        visual[delta_section] = steps
    config = {"visual": visual}
    if unit is not None:
        config["unit_of_measurement"] = cv.temperature_unit(unit)

    convert_visual_temperatures(config, delta_keys, delta_section)

    assert visual["min_temperature"] == pytest.approx(expected_min)
    assert visual["max_temperature"] == 30.0
    section = visual if delta_section is None else visual[delta_section]
    assert all(section[key] == pytest.approx(expected_step) for key in delta_keys)

    # A domain whose steps are nested may leave them out
    convert_visual_temperatures({"visual": {}}, delta_keys, delta_section)


def test_convert_visual_temperatures_without_a_visual_section() -> None:
    """A platform entry that only holds nested entities has no visual section and is left alone."""
    nested = {"visual": {"min_temperature": (50.0, "°F")}}
    config = {"zone_1": nested}

    assert convert_visual_temperatures(config, ("step",)) is config
    assert nested["visual"]["min_temperature"] == (50.0, "°F")


@pytest.mark.asyncio
async def test_setup_entity_integrations_registers_mqtt_and_web_server(
    monkeypatch: pytest.MonkeyPatch, setup_test_environment: list[str]
) -> None:
    """Both integrations are wired up and the mqtt companion is returned."""
    from esphome.components import mqtt, web_server

    calls: list[tuple[str, Any]] = []

    async def register_mqtt_component(var: MockObj, config: dict[str, Any]) -> None:
        calls.append(("mqtt", var))

    async def add_entity_config(var: MockObj, config: dict[str, Any]) -> None:
        calls.append(("web_server", config))

    monkeypatch.setattr(mqtt, "register_mqtt_component", register_mqtt_component)
    monkeypatch.setattr(web_server, "add_entity_config", add_entity_config)
    config = {
        CONF_MQTT_ID: ID(
            "mqtt_switch", is_declaration=True, type=MockObj("MQTTSwitch")
        ),
        CONF_WEB_SERVER: {"sorting_weight": 1.0},
    }

    mqtt_ = await setup_entity_integrations(MockObj("switch_1"), config)

    assert mqtt_ is not None
    assert calls == [("mqtt", mqtt_), ("web_server", {"sorting_weight": 1.0})]


@pytest.mark.asyncio
async def test_setup_entity_integrations_without_integrations(
    setup_test_environment: list[str],
) -> None:
    """Without mqtt_id or web_server config nothing is registered."""
    assert await setup_entity_integrations(MockObj("switch_1"), {}) is None
    assert setup_test_environment == []


@pytest.fixture
def apply_functions(monkeypatch: pytest.MonkeyPatch) -> list[tuple[str, str, str]]:
    """Record every generated apply function as (name, parameters, body)."""
    emitted: list[tuple[str, str, str]] = []

    def fake_static_function(
        name: str,
        return_type: Any,
        parameters: list[tuple[Any, str]],
        body: list[str],
        add_global_: Any = None,
    ) -> RawExpression:
        assert str(return_type) == "void"
        params = ", ".join(f"{type_} {arg}" for type_, arg in parameters)
        emitted.append((name, params, "\n".join(body)))
        return RawExpression(name)

    monkeypatch.setattr(cpp_generator, "static_function", fake_static_function)
    CORE.data.pop(entity_helpers._APPLY_DOMAIN, None)
    return emitted


_HUB = MockObj("hub", "->")
_APPLY_SWITCH_CLS = cg.esphome_ns.namespace("switch_").class_("ApplySwitch")
_SWITCH_APPLY = entity_helpers.ApplyEntity(
    _APPLY_SWITCH_CLS,
    ((RawExpression("switch_::Switch *"), "entity"), (RawExpression("bool"), "state")),
    "entity->publish_state(state);",
    momentary=("entity->publish_state(false);", "state"),
)
_BUTTON_APPLY = entity_helpers.ApplyEntity(
    cg.esphome_ns.namespace("button").class_("ApplyButton"),
    ((RawExpression("button::Button *"), "entity"),),
)


def _apply_conf(name: str, type_: MockObjClass = _APPLY_SWITCH_CLS) -> dict[str, ID]:
    return {CONF_ID: ID(name, type=type_)}


def _apply_sub(
    calls: list[tuple[Any, ...]],
    config: dict[str, Any],
    apply_entity: entity_helpers.ApplyEntity = _SWITCH_APPLY,
    parent: MockObj | ID | None = _HUB,
) -> entity_helpers.SubEntities:
    async def new_entity(conf: dict[str, Any], *args: Any, **kwargs: Any) -> MockObj:
        calls.append((conf[CONF_ID].id, *(str(a) for a in args)))
        return MockObj(conf[CONF_ID].id)

    return entity_helpers.SubEntities(new_entity, config, parent, apply_entity)


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("publish", "body"),
    [
        (None, "::hub->set_bluetooth(state);"),
        (
            "before",
            "entity->publish_state(state);\n::hub->set_bluetooth(state);",
        ),
        ("after", "::hub->set_bluetooth(state);\nentity->publish_state(state);"),
    ],
)
async def test_sub_entities_apply_generates_function(
    monkeypatch: pytest.MonkeyPatch,
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
    publish: str | None,
    body: str,
) -> None:
    """With apply the entity is templated on a generated function and stores no parent."""

    async def fail_register_parented(var: MockObj, parent: MockObj) -> None:
        raise AssertionError("must not be called")

    monkeypatch.setattr(entity_helpers.cg, "register_parented", fail_register_parented)
    calls: list[tuple[Any, ...]] = []
    sub = _apply_sub(calls, {"bt": _apply_conf("bt_sw")})

    var = await sub(
        "bt", _HUB.set_bt_switch, apply="set_bluetooth(state)", publish=publish
    )
    assert str(var) == "bt_sw"
    assert calls == [("bt_sw", "<esphome__bt_sw__fn>")]
    assert apply_functions == [
        ("esphome__bt_sw__fn", "switch_::Switch * entity, bool state", body)
    ]
    assert setup_test_environment == ["hub->set_bt_switch(bt_sw)"]


_SELECT_APPLY = entity_helpers.ApplyEntity(
    cg.esphome_ns.namespace("select").class_("ApplySelect"),
    ((RawExpression("select::Select *"), "entity"), (RawExpression("size_t"), "index")),
    "entity->publish_state(index);",
    (("option", "const char *option = entity->option_at(index);"),),
)


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("apply", "publish", "body"),
    [
        (
            "set_mode(option)",
            "after",
            (
                "const char *option = entity->option_at(index);\n"
                "::hub->set_mode(option);\nentity->publish_state(index);"
            ),
        ),
        (
            "set_mode(option)",
            "before",
            (
                "entity->publish_state(index);\n"
                "const char *option = entity->option_at(index);\n"
                "::hub->set_mode(option);"
            ),
        ),
        (
            "set_mode(index, options_)",
            "after",
            "::hub->set_mode(index, options_);\nentity->publish_state(index);",
        ),
        (
            "set_mode(option)",
            "on_success",
            (
                "const char *option = entity->option_at(index);\n"
                "static_assert(std::is_same_v<decltype(::hub->set_mode(option)), bool>, "
                '"publish=\\"on_success\\" needs a hub call that returns bool");\n'
                "if (::hub->set_mode(option)) { entity->publish_state(index); }"
            ),
        ),
    ],
)
async def test_sub_entities_apply_locals(
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
    apply: str,
    publish: str,
    body: str,
) -> None:
    """A local is declared before its first use, and only when named as a whole identifier."""
    conf = _apply_conf("m_sel", _SELECT_APPLY.cls)
    sub = _apply_sub([], {"m": conf}, _SELECT_APPLY)
    await sub("m", None, apply=apply, publish=publish)
    assert apply_functions == [
        ("esphome__m_sel__fn", "select::Select * entity, size_t index", body)
    ]


@pytest.mark.asyncio
async def test_sub_entities_apply_shares_equal_functions(
    setup_test_environment: list[str], apply_functions: list[tuple[str, str, str]]
) -> None:
    """Entities with the same statement share one function, so one class instantiation."""
    calls: list[tuple[Any, ...]] = []
    config = {
        "a": _apply_conf("a_sw"),
        "b": _apply_conf("b_sw"),
        "c": _apply_conf("c_sw"),
    }
    sub = _apply_sub(calls, config)
    await sub("a", _HUB.set_a, apply="refresh()", publish="before")
    await sub("b", _HUB.set_b, apply="refresh()", publish="before")
    await sub("c", _HUB.set_c, apply="refresh()")
    assert calls == [
        ("a_sw", "<esphome__a_sw__fn>"),
        ("b_sw", "<esphome__a_sw__fn>"),
        ("c_sw", "<esphome__c_sw__fn>"),
    ]
    assert [name for name, _, _ in apply_functions] == [
        "esphome__a_sw__fn",
        "esphome__c_sw__fn",
    ]


@pytest.mark.asyncio
async def test_sub_outputs_share_one_function_per_hub(
    setup_test_environment: list[str], apply_functions: list[tuple[str, str, str]]
) -> None:
    """A hub's channels pass their channel as the index, so they share one function."""
    calls: list[tuple[Any, ...]] = []
    cls = output.ApplyFloatOutput
    config = {"a": _apply_conf("ch0", cls), "b": _apply_conf("ch5", cls)}
    sub = _apply_sub(calls, config, output.FLOAT_APPLY_ENTITY)
    await sub("a", None, 0, apply="write_channel(index, state)")
    await sub("b", None, 5, apply="write_channel(index, state)")
    assert calls == [
        ("ch0", "<esphome__ch0__fn>", "0"),
        ("ch5", "<esphome__ch0__fn>", "5"),
    ]
    assert apply_functions == [
        (
            "esphome__ch0__fn",
            "output::FloatOutput * entity, uint16_t index, float state",
            "::hub->write_channel(index, state);",
        )
    ]


@pytest.mark.asyncio
async def test_sub_entities_apply_parent_id(
    monkeypatch: pytest.MonkeyPatch,
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
) -> None:
    """A parent given as an ID is looked up once and named from global scope."""

    async def fake_get_variable(id_: ID) -> MockObj:
        assert id_ == ID("my_hub")
        return MockObj("my_hub", "->")

    monkeypatch.setattr(entity_helpers, "get_variable", fake_get_variable)
    calls: list[tuple[Any, ...]] = []
    sub = _apply_sub(calls, {"r": _apply_conf("r_sw")}, parent=ID("my_hub"))
    await sub("r", MockObj("my_hub", "->").set_r, apply="restart()")
    assert apply_functions[0][2] == "::my_hub->restart();"


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("apply_entity", "conf", "kwargs", "match"),
    [
        (_SWITCH_APPLY, _apply_conf("k_id"), {}, "needs apply="),
        (
            _SWITCH_APPLY,
            _apply_conf("k_id", cg.esphome_ns.namespace("x").class_("MySwitch")),
            {"apply": "x()"},
            "needs the domain's Apply class",
        ),
        (
            _BUTTON_APPLY,
            _apply_conf(
                "k_id", cg.esphome_ns.namespace("button").class_("ApplyButton")
            ),
            {"apply": "restart()", "publish": "before"},
            "publish= needs",
        ),
        (
            _SWITCH_APPLY,
            _apply_conf("k_id", cg.esphome_ns.namespace("x").class_("MySwitch")),
            {"publish": "before"},
            "publish= needs",
        ),
        (
            _SWITCH_APPLY,
            _apply_conf("k_id"),
            {"apply": "x()", "publish": "Before"},
            "must be",
        ),
        (
            _SELECT_APPLY,
            _apply_conf("k_id", _SELECT_APPLY.cls),
            {"apply": "x()", "publish": "momentary"},
            "not supported",
        ),
    ],
)
async def test_sub_entities_apply_errors(
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
    apply_entity: entity_helpers.ApplyEntity,
    conf: dict[str, ID],
    kwargs: dict[str, str],
    match: str,
) -> None:
    """A mismatch between the declared class and apply= fails in Python, not in C++."""
    calls: list[tuple[Any, ...]] = []
    sub = _apply_sub(calls, {"k": conf}, apply_entity)
    with pytest.raises(ValueError, match=match):
        await sub("k", MockObj("hub", "->").set_k, **kwargs)
    assert calls == []
    assert apply_functions == []


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("parent", "apply", "body"),
    [
        (
            _HUB,
            "restart()",
            "entity->publish_state(false);\nif (state) { ::hub->restart(); }",
        ),
        (
            None,
            "restart::restart_device()",
            "entity->publish_state(false);\nif (state) { restart::restart_device(); }",
        ),
    ],
)
async def test_sub_entities_apply_momentary(
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
    parent: MockObj | None,
    apply: str,
    body: str,
) -> None:
    """A momentary switch publishes off first and acts only when turned on."""
    sub = _apply_sub([], {"r": _apply_conf("r_sw")}, parent=parent)
    await sub("r", None, apply=apply, publish="momentary")
    assert apply_functions[0][2] == body


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("parent", "apply", "body"),
    [
        (
            _HUB,
            "write_level(state)",
            (
                "static_assert(std::is_same_v<decltype(::hub->write_level(state)), bool>, "
                '"publish=\\"on_success\\" needs a hub call that returns bool");\n'
                "if (::hub->write_level(state)) { entity->publish_state(state); }"
            ),
        ),
        (
            None,
            "chip::write_level(state)",
            (
                "static_assert(std::is_same_v<decltype(chip::write_level(state)), bool>, "
                '"publish=\\"on_success\\" needs a hub call that returns bool");\n'
                "if (chip::write_level(state)) { entity->publish_state(state); }"
            ),
        ),
    ],
)
async def test_sub_entities_apply_on_success(
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
    parent: MockObj | None,
    apply: str,
    body: str,
) -> None:
    """publish="on_success" publishes only when the hub call returns true."""
    sub = _apply_sub([], {"k": _apply_conf("k_sw")}, parent=parent)
    await sub("k", None, apply=apply, publish="on_success")
    assert apply_functions[0][2] == body


@pytest.mark.asyncio
async def test_sub_entities_apply_without_parent_needs_namespaced_call(
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
) -> None:
    """A hub method with no parent bound fails in Python, not as an undeclared name in C++."""
    calls: list[tuple[Any, ...]] = []
    conf = _apply_conf("k_id", _BUTTON_APPLY.cls)
    sub = _apply_sub(calls, {"k": conf}, _BUTTON_APPLY, parent=None)
    with pytest.raises(ValueError, match="namespaced free function"):
        await sub("k", None, apply="restart()")
    assert calls == []
    assert apply_functions == []


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("apply_entity", "type_", "publish", "params", "body"),
    [
        (
            _BUTTON_APPLY,
            _BUTTON_APPLY.cls,
            None,
            "button::Button * entity",
            "restart::restart_device();",
        ),
        (
            _SWITCH_APPLY,
            _APPLY_SWITCH_CLS,
            "after",
            "switch_::Switch * entity, bool state",
            "restart::restart_device();\nentity->publish_state(state);",
        ),
    ],
)
async def test_sub_entities_apply_without_parent(
    monkeypatch: pytest.MonkeyPatch,
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
    apply_entity: entity_helpers.ApplyEntity,
    type_: MockObjClass,
    publish: str | None,
    params: str,
    body: str,
) -> None:
    """Without a parent the statement runs as written, with no parent lookup or deref."""

    async def fail(*args: Any) -> None:
        raise AssertionError("must not be called")

    monkeypatch.setattr(entity_helpers.cg, "register_parented", fail)
    monkeypatch.setattr(entity_helpers, "get_variable", fail)
    calls: list[tuple[Any, ...]] = []
    sub = _apply_sub(calls, {}, apply_entity, parent=None)
    var = await sub.create(
        _apply_conf("rst", type_),
        None,
        apply="restart::restart_device()",
        publish=publish,
    )
    assert str(var) == "rst"
    assert calls == [("rst", "<esphome__rst__fn>")]
    assert apply_functions == [("esphome__rst__fn", params, body)]
    assert setup_test_environment == []


@pytest.mark.asyncio
async def test_sub_entities_apply_without_parent_shares_equal_functions(
    setup_test_environment: list[str], apply_functions: list[tuple[str, str, str]]
) -> None:
    """Parentless entities with the same statement share one function."""
    calls: list[tuple[Any, ...]] = []
    sub = _apply_sub(calls, {}, _BUTTON_APPLY, parent=None)
    for name in ("a_btn", "b_btn"):
        await sub.create(_apply_conf(name, _BUTTON_APPLY.cls), None, apply="x::go()")
    await sub.create(_apply_conf("c_btn", _BUTTON_APPLY.cls), None, apply="x::stop()")
    assert calls == [
        ("a_btn", "<esphome__a_btn__fn>"),
        ("b_btn", "<esphome__a_btn__fn>"),
        ("c_btn", "<esphome__c_btn__fn>"),
    ]
    assert [body for _, _, body in apply_functions] == ["x::go();", "x::stop();"]


@pytest.mark.parametrize(
    ("sub_fn", "cls", "params", "publish"),
    [
        (button.sub_buttons, button.ApplyButton, "button::Button * entity", None),
        (
            switch.sub_switches,
            switch.ApplySwitch,
            "switch_::Switch * entity, bool state",
            "entity->publish_state(state);",
        ),
        (
            number.sub_numbers,
            number.ApplyNumber,
            "number::Number * entity, float value",
            "entity->publish_state(value);",
        ),
        (
            select.sub_selects,
            select.ApplySelect,
            "select::Select * entity, size_t index",
            "entity->publish_state(index);",
        ),
        (
            text.sub_texts,
            text.ApplyText,
            "text::Text * entity, const std::string & value",
            "entity->publish_state(value);",
        ),
        (
            output.sub_binary_outputs,
            output.ApplyBinaryOutput,
            "output::BinaryOutput * entity, uint16_t index, bool state",
            None,
        ),
        (
            output.sub_float_outputs,
            output.ApplyFloatOutput,
            "output::FloatOutput * entity, uint16_t index, float state",
            None,
        ),
    ],
)
def test_domain_apply_entities(
    sub_fn: Callable[..., entity_helpers.SubEntities],
    cls: MockObjClass,
    params: str,
    publish: str | None,
) -> None:
    """Each domain's sub helper declares its Apply class and the function it calls."""
    apply_entity = sub_fn({}).apply_entity
    assert apply_entity.cls is cls
    assert ", ".join(f"{type_} {arg}" for type_, arg in apply_entity.params) == params
    assert apply_entity.publish == publish


@pytest.mark.asyncio
async def test_sub_texts_apply_through_new_text(
    monkeypatch: pytest.MonkeyPatch,
    setup_test_environment: list[str],
    apply_functions: list[tuple[str, str, str]],
) -> None:
    """sub_texts forwards the generated function through new_text to ApplyText."""
    registered: list[tuple[str, dict[str, Any]]] = []

    async def fake_register_text(
        var: MockObj, config: ConfigType, **kwargs: Any
    ) -> None:
        registered.append((str(var), kwargs))

    monkeypatch.setattr(text, "register_text", fake_register_text)
    conf = {CONF_ID: ID("pin_txt", is_declaration=True, type=text.ApplyText)}
    var = await text.sub_texts({"pin": conf}, parent=_HUB)(
        "pin", None, apply="set_pin(value)", publish="after", max_length=8
    )

    assert str(var.base.type) == "text::ApplyText<esphome__pin_txt__fn>"
    assert registered == [
        (str(var), {"min_length": 0, "max_length": 8, "pattern": None})
    ]
    assert apply_functions == [
        (
            "esphome__pin_txt__fn",
            "text::Text * entity, const std::string & value",
            "::hub->set_pin(value);\nentity->publish_state(value);",
        )
    ]


@pytest.mark.asyncio
async def test_sub_entities_without_setter(
    setup_test_environment: list[str], apply_functions: list[tuple[str, str, str]]
) -> None:
    """A hub that does not keep the entity passes no setter; nothing else is emitted."""
    calls: list[tuple[Any, ...]] = []
    sub = _apply_sub(calls, {"vent": _apply_conf("vent_sw")})
    assert await sub("vent", None, apply="vent_door()") is not None
    assert calls == [("vent_sw", "<esphome__vent_sw__fn>")]
    assert setup_test_environment == []


@pytest.mark.asyncio
async def test_sub_entities_create_from_whole_config(
    setup_test_environment: list[str], apply_functions: list[tuple[str, str, str]]
) -> None:
    """create() builds the entity from a config that is the entity itself."""
    calls: list[tuple[Any, ...]] = []
    sub = _apply_sub(calls, {})
    var = await sub.create(
        _apply_conf("rf_sw"),
        _HUB.set_rf_switch,
        apply="set_rf_mode(state)",
        publish="before",
    )
    assert str(var) == "rf_sw"
    assert calls == [("rf_sw", "<esphome__rf_sw__fn>")]
    assert setup_test_environment == ["hub->set_rf_switch(rf_sw)"]


@pytest.mark.parametrize(
    ("follow", "expected"),
    [
        (
            sensor.follow_sensor,
            [
                (
                    "src->add_on_state_callback([](float x) -> void {\n"
                    "    ::dst->publish_state(x);\n})"
                )
            ],
        ),
        (
            text_sensor.follow_text_sensor,
            [
                (
                    "src->add_on_state_callback([](const std::string & x) -> void {\n"
                    "    ::dst->publish_state(x);\n})"
                )
            ],
        ),
    ],
)
def test_follow_entity(
    setup_test_environment: list[str],
    follow: Callable[[MockObj, MockObj], None],
    expected: list[str],
) -> None:
    """The entity follows its source through a lambda that captures nothing."""
    follow(MockObj("dst", "->"), MockObj("src", "->"))
    assert setup_test_environment == expected


def test_follow_entity_hub_callback(setup_test_environment: list[str]) -> None:
    """A hub callback takes leading arguments and the published value is an expression."""
    follow = entity_helpers.FollowEntity(
        "register_listener", ((cg.uint8, "x"),), "x == 3"
    )
    follow(MockObj("dst", "->"), MockObj("hub", "->"), 7)
    assert setup_test_environment == [
        (
            "hub->register_listener(7, [](uint8_t x) -> void {\n"
            "    ::dst->publish_state(x == 3);\n})"
        )
    ]


def test_entity_duplicate_validator_shared_key_namespace() -> None:
    """Platforms that share a key namespace reject each other's names."""
    infrared_validator = entity_duplicate_validator("infrared", key_namespace="ir_rf")
    rf_validator = entity_duplicate_validator("radio_frequency", key_namespace="ir_rf")

    config1 = {CONF_NAME: "Receiver"}
    assert infrared_validator(config1) == config1
    assert ("", "ir_rf", fnv1_hash_name("Receiver")) in CORE.unique_ids

    with pytest.raises(
        Invalid,
        match=r"Duplicate radio_frequency entity with name 'Receiver' found.*"
        r"unique name across the infrared and radio_frequency platforms",
    ):
        rf_validator({CONF_NAME: "Receiver"})


def test_entity_ir_rf_shared_key_yaml_validation(
    yaml_file: Callable[[str], str], capsys: pytest.CaptureFixture[str]
) -> None:
    """Test that an infrared and a radio_frequency entity cannot share a name."""
    result = load_config_from_fixture(
        yaml_file, "entity_ir_rf_shared_key.yaml", FIXTURES_DIR
    )
    assert result is None

    captured = capsys.readouterr()
    assert "entity with name 'Receiver' found" in captured.out
    assert re.search(
        r"across the (infrared and radio_frequency|radio_frequency and infrared) "
        r"platforms",
        captured.out,
    )


def test_entity_duplicate_validator_without_name() -> None:
    """A config with no name is returned untouched and not tracked."""
    validator = entity_duplicate_validator("sensor")
    config = {CONF_ID: "no_name"}

    assert validator(config) is config
    assert not CORE.unique_ids


def test_entity_duplicate_validator_testing_mode_allows_duplicates() -> None:
    validator = entity_duplicate_validator("sensor")
    config = {CONF_NAME: "Temperature"}
    validator(dict(config))
    CORE.testing_mode = True
    try:
        assert validator(dict(config)) == config
    finally:
        CORE.testing_mode = False


def _inherit_config() -> tuple[Config, ID, dict[str, Any]]:
    parent_id = ID("parent", is_declaration=True)
    child_id = ID("child", is_declaration=True)
    parent = {CONF_ID: parent_id, CONF_ICON: "mdi:parent"}
    child = {CONF_ID: child_id, "source": ID("parent"), "inner": {"x": 1}}
    config = Config()
    config["sensor"] = [parent, child]
    config.declare_ids.append((parent_id, ["sensor", 0, CONF_ID]))
    config.declare_ids.append((child_id, ["sensor", 1, CONF_ID]))
    return config, child_id, child


def test_inherit_property_from_path_inherits_value() -> None:
    config, child_id, child = _inherit_config()
    validator = inherit_property_from(["inner", CONF_ICON], "source")
    token = fv.full_config.set(config)
    try:
        assert validator(child) is child
    finally:
        fv.full_config.reset(token)

    assert config["sensor"][1]["inner"][CONF_ICON] == "mdi:parent"


def test_inherit_property_from_path_missing_is_ignored() -> None:
    config, _, child = _inherit_config()
    validator = inherit_property_from(["absent", CONF_ICON], "source")
    token = fv.full_config.set(config)
    try:
        assert validator(child) is child
    finally:
        fv.full_config.reset(token)

    assert "absent" not in config["sensor"][1]


def _copy_chain_config(*sources: str | None) -> Config:
    """sensor.0 is a template sensor in °C; sensor.N is a copy of the sensor its source names."""
    config = Config()
    config["sensor"] = [
        {CONF_ID: ID("s0", is_declaration=True), CONF_UNIT_OF_MEASUREMENT: "°C"}
    ]
    config.declare_ids.append((config["sensor"][0][CONF_ID], ["sensor", 0, CONF_ID]))
    for index, source in enumerate(sources, start=1):
        sensor_id = ID(f"s{index}", is_declaration=True)
        config["sensor"].append(
            {CONF_ID: sensor_id, "platform": "copy", "source_id": ID(source)}
        )
        config.declare_ids.append((sensor_id, ["sensor", index, CONF_ID]))
    return config


@pytest.mark.parametrize(
    ("sources", "entity", "expected"),
    [
        (("s0",), "s1", "°C"),
        (("s0", "s1"), "s2", "°C"),
        (("s2", "s1"), "s2", UNRESOLVED_PROPERTY),
    ],
    ids=["copy", "copy of copy", "cycle"],
)
def test_resolve_inherited_property_follows_the_inherit_chain(
    sources: tuple[str, ...], entity: str, expected: str | object | None
) -> None:
    """The unit is found before the copy platform's own final validation has run."""
    token = fv.full_config.set(_copy_chain_config(*sources))
    try:
        assert (
            resolve_inherited_property(ID(entity), CONF_UNIT_OF_MEASUREMENT) == expected
        )
    finally:
        fv.full_config.reset(token)


def test_inherit_property_from_follows_the_parent_chain() -> None:
    """A consumer inherits the unit from a copy before the copy's own validation has run."""
    config = _copy_chain_config("s0")
    consumer_id = ID("consumer", is_declaration=True)
    consumer = {CONF_ID: consumer_id, CONF_SOURCE_ID: ID("s1")}
    config["sensor"].append(consumer)
    config.declare_ids.append((consumer_id, ["sensor", 2, CONF_ID]))
    token = fv.full_config.set(config)
    try:
        inherit_property_from(CONF_UNIT_OF_MEASUREMENT, CONF_SOURCE_ID)(consumer)
    finally:
        fv.full_config.reset(token)
    assert consumer[CONF_UNIT_OF_MEASUREMENT] == "°C"


def _declare(config: Config, path: list[str | int], entry: ConfigType) -> None:
    """Place ``entry`` at ``path`` and declare its id there."""
    parent = config
    for key in path[:-1]:
        parent = parent[key]
    parent[path[-1]] = entry
    config.declare_ids.append((entry[CONF_ID], [*path, CONF_ID]))


def test_resolve_inherited_property_applies_the_transform() -> None:
    """An integration of a sensor in W reports in Wh, as its final validation would set it."""
    config = Config()
    config["sensor"] = [None, None]
    _declare(
        config,
        ["sensor", 0],
        {CONF_ID: ID("power", is_declaration=True), CONF_UNIT_OF_MEASUREMENT: "W"},
    )
    _declare(
        config,
        ["sensor", 1],
        {
            CONF_ID: ID("energy", is_declaration=True),
            "platform": "integration",
            "sensor": ID("power"),
            "time_unit": "h",
        },
    )
    token = fv.full_config.set(config)
    try:
        assert (
            resolve_inherited_property(ID("energy"), CONF_UNIT_OF_MEASUREMENT) == "Wh"
        )
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize(
    "path",
    [["no_such_component"], ["hub", 0, "temperature"]],
    ids=["unknown component", "nested entity without platform"],
)
def test_resolve_inherited_property_cannot_follow_the_chain(
    path: list[str | int],
) -> None:
    """Unresolved, not None, when no component tells where the property would come from."""
    config = Config()
    if len(path) > 1:
        config[path[0]] = [{}]
    _declare(config, path, {CONF_ID: ID("entity", is_declaration=True)})
    token = fv.full_config.set(config)
    try:
        assert (
            resolve_inherited_property(ID("entity"), CONF_UNIT_OF_MEASUREMENT)
            is UNRESOLVED_PROPERTY
        )
    finally:
        fv.full_config.reset(token)


_RESTORE_FIELDS = cv.Schema({cv.Optional("state", default="KEEP"): cv.string})


def test_restore_state_schema_shorthands() -> None:
    validate = entity_helpers.restore_state_schema(
        _RESTORE_FIELDS, {"state": "INITIAL"}
    )
    assert validate(" all ") == {"state": "KEEP"}
    assert validate("None") == {"state": "INITIAL"}
    assert validate({"state": "INVERT"}) == {"state": "INVERT"}
    with pytest.raises(Invalid, match="expected 'all', 'none' or a mapping"):
        validate("everything")


def test_restore_state_schema_keeps_a_keyword_for_none() -> None:
    validate = entity_helpers.restore_state_schema(
        _RESTORE_FIELDS, entity_helpers.RESTORE_STATE_NONE
    )
    assert validate("none") == entity_helpers.RESTORE_STATE_NONE


def test_restore_state_keyword() -> None:
    keywords = (entity_helpers.RESTORE_STATE_KEEP, entity_helpers.RESTORE_STATE_INVERT)
    assert entity_helpers.restore_state_keyword(" invert ", keywords) == "INVERT"
    assert entity_helpers.restore_state_keyword("INITIAL", keywords) is None
    assert entity_helpers.restore_state_keyword(True, keywords) is None


def test_entity_schema_keys_adds_only_what_is_set() -> None:
    """An undefined class or default leaves its key out of the schema."""
    assert entity_schema_keys(cv.UNDEFINED, ("mode", cv.UNDEFINED, cv.string)) == {}


def test_entity_schema_keys_declares_the_class_and_sets_defaults() -> None:
    """The platform's defaults apply, a value from the user is validated and wins."""
    class_ = cg.esphome_ns.class_("TestEntity")
    schema = cv.Schema({cv.Optional("icon"): cv.icon}).extend(
        entity_schema_keys(
            class_,
            ("mode", "box", cv.one_of("box", "slider")),
            icon="mdi:test",
            entity_category="config",
            id_key="output_id",
        )
    )

    config = schema({})
    assert config["output_id"].type is class_
    assert config["output_id"].is_declaration
    assert config["icon"] == "mdi:test"
    assert str(config["entity_category"]) == "config"
    assert config["mode"] == "box"

    assert schema({"icon": "mdi:other"})["icon"] == "mdi:other"
    with pytest.raises(Invalid, match="mode"):
        schema({"mode": "dial"})
