"""Sensor value listeners run from generated dispatch functions."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import dispatched_entities
from tests.testing_helpers import get_define_value

CONFIG = Path(__file__).parent / "config" / "value_dispatch.yaml"


def test_value_and_raw_automations_are_dispatch_blocks(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(CONFIG)
    text = " ".join(main_cpp.split())

    value = text[text.index("void esphome::sensor::sensor_value_dispatch(") :]
    value = value[: value.index("} }") + 3]
    assert "if (esphome__entity == ::s_auto) {" in value
    assert "::s_auto_mqtt->on_sensor_state();" in value
    raw = text[text.index("void esphome::sensor::sensor_raw_dispatch(") :]
    raw = raw[: raw.index("} }") + 3]
    assert "if (esphome__entity == ::s_auto) {" in raw
    assert "s_plain" not in value + raw
    table = dispatched_entities(main_cpp)
    # Flagged once, though it has a block in both functions
    assert table.count("__s_auto__pstorage") == 1
    assert "__s_plain__pstorage" not in table
    assert "add_on_state_callback" not in main_cpp
    assert "add_on_raw_state_callback" not in main_cpp
    assert get_define_value("USE_SENSOR_VALUE_DISPATCH") is not None
    assert get_define_value("USE_SENSOR_RAW_DISPATCH") is not None
