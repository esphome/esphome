"""Tests for the sensor component."""

from collections.abc import Callable
from pathlib import Path
import re

from esphome.components.sensor import DELTA_VALUE
from esphome.config import load_config
from esphome.core import CORE
from esphome.helpers import fnv1_hash_name
from tests.component_tests.helpers import extract_packed_value


def test_sensor_device_class_set(generate_main):
    """
    When the device_class of sensor is set in the yaml file, it should be registered in main
    """
    # Given

    # When
    main_cpp = generate_main("tests/component_tests/sensor/test_sensor.yaml")

    # Then
    expected_hash = fnv1_hash_name("test s1")
    assert (
        "esphome::Application::configure_sensor("
        f's_1, ESPHOME_PSTR("test s1"), {expected_hash}' in main_cpp
    )
    # The `entity_state:` shorthand must carry the YAML source location, like a
    # hand-written lambda would, so a compile error in the generated lambda is reported
    # against the YAML line rather than the generated main.cpp. The path separator in
    # the #line directive is platform-native (`\` on Windows), so match any separator
    # rather than hardcoding one.
    assert re.search(
        r"threshold_id->set_upper_threshold\(\[\]\(\) -> float \{\n"
        r'\s*#line \d+ ".*test_sensor\.yaml"\n'
        r"\s*return s_1->state;",
        main_cpp,
    )
    # Then: device_class: voltage means packed value must be non-zero
    packed = extract_packed_value(main_cpp, "s_1")
    assert packed != 0


def test_entity_state_shorthand_rejects_id_without_state_member() -> None:
    """`entity_state:` pointing at an id whose type has no `.state` member (a uart bus,
    not any kind of sensor/switch/etc.) must fail config validation, not silently produce
    a lambda that only fails to compile later.
    """
    # Given
    CORE.config_path = Path(
        "tests/component_tests/sensor/test_sensor_entity_state_wrong_type.yaml"
    )

    # When
    result = load_config({})

    # Then
    assert result.errors
    assert any(
        "uart_bus" in str(err) and "has no state usable with" in str(err)
        for err in result.errors
    )


def test_calibration_tables_are_shared_progmem(
    generate_main: Callable[[str], str],
) -> None:
    """Calibration data is a PROGMEM table, shared by filters with identical data."""
    main_cpp = generate_main("tests/component_tests/sensor/test_calibrate.yaml")

    linear = re.findall(
        r"static constexpr std::array<float, 3> (\w+)\[\] PROGMEM", main_cpp
    )
    assert len(linear) == 1  # only the exact filters have a table, and they share it
    (exact,) = linear
    assert main_cpp.count(f"sensor::CalibrateLinearFilter({exact});") == 2
    # A single segment needs no table: its function is baked into an apply filter
    assert "return x * 2.0f + 1.0f;" in main_cpp
    # So does an exact one, from two points or from collinear points
    assert "return x * 2.0f + 3.0f;" in main_cpp
    assert "return x * 3.0f + 5.0f;" in main_cpp

    poly = re.search(
        r"static constexpr float (\w+)\[\] PROGMEM = \{2\.0f, 1\.0f, 2\.0f\};", main_cpp
    )
    assert poly is not None
    assert f"sensor::CalibratePolynomialFilter({poly.group(1)});" in main_cpp
    # Table names never reuse a user id.
    assert exact != "sensor_calibrate_linear"
    assert exact != "sensor_calibratelinearfilter_id_data"


def test_clamp_bounds_are_compared_as_float(
    generate_main: Callable[[str], str],
) -> None:
    """A bound beyond float range is no bound; one that rounds to FLT_MAX stays a bound."""
    main_cpp = generate_main("tests/component_tests/sensor/test_clamp.yaml")

    assert "clamp_filter_value(x, 1.25f, NAN, false);" in main_cpp
    assert "clamp_filter_value(x, NAN, 2.75f, true);" in main_cpp
    assert "clamp_filter_value(x, 0.5f, 3.4028235e+38f, false);" in main_cpp
    assert "clamp_filter_value(x, -3.4028235e+38f, 5.5f, false);" in main_cpp
    assert "clamp_filter_value(x, 1.0000000596046448f, NAN, true);" in main_cpp


def test_delta_accept_functions_are_shared(
    generate_main: Callable[[str], str],
) -> None:
    """Identical delta configs share one accept function; a baseline lambda never does."""
    main_cpp = generate_main("tests/component_tests/sensor/test_delta.yaml")

    bodies = re.findall(
        rf"static bool (\w+)\(float x, float {DELTA_VALUE}\) \{{\n(.*?)\n\}}",
        main_cpp,
        re.DOTALL,
    )
    calls = sorted(body.strip() for _, body in bodies)
    call = f"return sensor::delta_passes{{}}({DELTA_VALUE}, {{}});"
    # The two identical `delta: 0.1` filters share one function
    assert calls == sorted(
        [
            call.format("", "x, 0.1f"),
            call.format("<false, true>", "x, 1.0f, 0.1f"),
            call.format("<true>", "x, 0.05f"),
            call.format("", "x, 1.0f, 10.0f"),
            call.format("", "0.0f, 0.0f, 10.0f"),
            call.format("", "20.0f, 0.0f, 10.0f"),
            # A baseline lambda is never shared, even when identical
            call.format("", "static_cast<float>(value->state), 0.0f, 10.0f"),
            call.format("", "static_cast<float>(value->state), 0.0f, 10.0f"),
        ]
    )
