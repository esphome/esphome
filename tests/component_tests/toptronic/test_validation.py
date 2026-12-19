"""Tests for the toptronic datapoint validation."""

import pytest

from esphome.components.toptronic import (
    CONF_DATAPOINT,
    CONF_DEVICE_ADDR,
    CONF_DEVICE_TYPE,
    CONF_FUNCTION_GROUP,
    CONF_FUNCTION_NUMBER,
    CONF_LANGUAGE,
    CONF_TOPTRONIC_ID,
    CONF_VALUES,
    _final_validate,
    _get_data,
    _register_preset_entities,
    button as tt_button,
    number as tt_number,
    select as tt_select,
    switch as tt_switch,
    text_sensor as tt_text_sensor,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_OPTIONS,
    CONF_TYPE,
    CONF_VALUE,
    PlatformFramework,
)
from esphome.core import ID
from tests.component_tests.types import SetCoreConfigCallable

HUB = "tt_hub"
COORDS = {
    CONF_TOPTRONIC_ID: HUB,
    CONF_FUNCTION_GROUP: 50,
    CONF_FUNCTION_NUMBER: 0,
    CONF_DATAPOINT: 40652,
}
HUB_CONFIG = {CONF_ID: ID(HUB), CONF_DEVICE_TYPE: "HV", CONF_LANGUAGE: "en"}


def _entity(**extra: object) -> dict:
    """A hand-written entity config as it appears in the validated config tree."""
    return {"platform": "toptronic", **COORDS, **extra}


def test_two_read_entities_on_one_datapoint_are_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The second entity would never be polled, so it has to fail at config time."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={"sensor": [_entity(name="A"), _entity(name="B")]},
    )
    with pytest.raises(cv.Invalid, match="already read"):
        _final_validate(HUB_CONFIG)


def test_number_and_sensor_on_one_datapoint_are_allowed(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A write entity takes its state from the read entity, so sharing the key is the normal case."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={"sensor": [_entity()], "number": [_entity()]},
    )
    _final_validate(HUB_CONFIG)


def test_two_write_entities_on_one_datapoint_are_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The hub keys inputs by datapoint, so the second entity would overwrite the first."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={"number": [_entity(name="A"), _entity(name="B")]},
    )
    with pytest.raises(cv.Invalid, match="already written"):
        _final_validate(HUB_CONFIG)


def test_two_buttons_on_one_datapoint_are_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Buttons for two different values on one datapoint would leave the first one dead."""
    button = {
        "platform": "toptronic",
        **COORDS,
        CONF_TYPE: "U8",
    }
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={
            "button": [
                {**button, "name": "A", "value": 1},
                {**button, "name": "B", "value": 2},
            ]
        },
    )
    with pytest.raises(cv.Invalid, match="already written"):
        _final_validate(HUB_CONFIG)


def test_select_paired_with_a_numeric_sensor_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The hub would cast the select to a number, which is undefined behaviour."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={"sensor": [_entity()], "select": [_entity()]},
    )
    with pytest.raises(cv.Invalid, match="can only take its state from a text_sensor"):
        _final_validate(HUB_CONFIG)


def test_preset_entity_counts_as_the_read_entity(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """HV ships a preset sensor on 50/0/40651; a second sensor on that key is a duplicate."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={"sensor": [_entity(datapoint=40651)]},
    )
    with pytest.raises(cv.Invalid, match="preset sensor"):
        _final_validate(HUB_CONFIG)


def test_button_value_uses_the_configured_type() -> None:
    """A U32 button carries its value in four bytes, so 100000 is in range."""
    config = tt_button.CONFIG_SCHEMA(
        {
            "name": "Reset",
            **COORDS,
            CONF_TYPE: "U32",
            CONF_VALUE: 100000,
        }
    )
    assert config[CONF_VALUE] == 100000


def test_button_value_outside_the_type_range_is_rejected() -> None:
    """S8 cannot carry 200, so the value would be clamped to 127 on the wire."""
    with pytest.raises(cv.Invalid, match="outside the S8 range"):
        tt_button.CONFIG_SCHEMA(
            {
                "name": "Reset",
                **COORDS,
                CONF_TYPE: "S8",
                CONF_VALUE: 200,
            }
        )


def test_select_value_must_fit_the_type() -> None:
    """S8 cannot carry 200, so the option would silently write 127 instead."""
    with pytest.raises(cv.Invalid, match="does not fit type S8"):
        tt_select.CONFIG_SCHEMA(
            {
                "name": "Choice",
                **COORDS,
                CONF_OPTIONS: ["Off", "On"],
                CONF_VALUES: [0, 200],
                CONF_TYPE: "S8",
            }
        )


def test_select_value_within_the_type_is_accepted() -> None:
    config = tt_select.CONFIG_SCHEMA(
        {
            "name": "Choice",
            **COORDS,
            CONF_OPTIONS: ["Low", "High"],
            CONF_VALUES: [0, 127],
            CONF_TYPE: "S8",
        }
    )
    assert config[CONF_VALUES] == [0, 127]


def test_options_and_values_must_have_the_same_length() -> None:
    """A shorter 'values' would index out of range during code generation."""
    with pytest.raises(cv.Invalid, match="must match 'values' length"):
        tt_select.CONFIG_SCHEMA(
            {
                "name": "Choice",
                **COORDS,
                CONF_OPTIONS: ["Off", "On"],
                CONF_VALUES: [0],
            }
        )


def test_text_sensor_options_and_values_must_have_the_same_length() -> None:
    with pytest.raises(cv.Invalid, match="must match 'values' length"):
        tt_text_sensor.CONFIG_SCHEMA(
            {
                "name": "State",
                **COORDS,
                CONF_OPTIONS: ["Off"],
                CONF_VALUES: [0, 1],
            }
        )


def test_number_decimal_is_bounded() -> None:
    """A large decimal overflows the float multiplier to infinity."""
    with pytest.raises(cv.Invalid):
        tt_number.CONFIG_SCHEMA(
            {
                "name": "Setpoint",
                **COORDS,
                CONF_TYPE: "S16",
                "min_value": 100,
                "max_value": 300,
                "step": 5,
                "decimal": 7,
            }
        )


def test_number_range_and_step_are_raw_units() -> None:
    """min_value/max_value/step stay in raw units and are only divided for the entity."""
    config = tt_number.CONFIG_SCHEMA(
        {
            "name": "Setpoint",
            **COORDS,
            CONF_TYPE: "S16",
            "min_value": 100,
            "max_value": 300,
            "step": 5,
            "decimal": 1,
        }
    )
    assert config["min_value"] == 100
    assert config["max_value"] == 300
    assert config["step"] == 5


def test_debug_switch_starts_off() -> None:
    """The debug logs always start off, so ALWAYS_OFF is the mode the switch gets."""
    config = tt_switch.CONFIG_SCHEMA(
        {CONF_TOPTRONIC_ID: HUB, "candump": {"name": "CAN dump"}}
    )
    assert config["candump"]["restore_mode"] == "ALWAYS_OFF"


def test_debug_switch_explicit_always_off_reaches_codegen_as_an_enum() -> None:
    """A written restore_mode must not reach set_restore_mode() as a string."""
    config = tt_switch.CONFIG_SCHEMA(
        {
            CONF_TOPTRONIC_ID: HUB,
            "candump": {"name": "CAN dump", "restore_mode": "always_off"},
        }
    )
    mode = config["candump"]["restore_mode"]
    assert str(mode.enum_value).endswith("SWITCH_ALWAYS_OFF")


def test_debug_switch_rejects_a_restoring_mode() -> None:
    """A restored ON state would start a log the component never turned on."""
    with pytest.raises(cv.Invalid, match="ALWAYS_OFF"):
        tt_switch.CONFIG_SCHEMA(
            {
                CONF_TOPTRONIC_ID: HUB,
                "candump": {"name": "CAN dump", "restore_mode": "RESTORE_DEFAULT_ON"},
            }
        )


def test_debug_switch_rejects_initial_state() -> None:
    with pytest.raises(cv.Invalid, match="always start off"):
        tt_switch.CONFIG_SCHEMA(
            {
                CONF_TOPTRONIC_ID: HUB,
                "candump": {"name": "CAN dump", "initial_state": True},
            }
        )


def test_debug_switch_rejects_inverted() -> None:
    with pytest.raises(cv.Invalid, match="Inverted is not supported"):
        tt_switch.CONFIG_SCHEMA(
            {
                CONF_TOPTRONIC_ID: HUB,
                "candump": {"name": "CAN dump", "inverted": True},
            }
        )


NUMBER = {CONF_TYPE: "S16", "min_value": 100, "max_value": 300, "step": 5}


def test_linked_number_and_sensor_must_share_the_wire_type(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={
            "sensor": [_entity(type="U16")],
            "number": [_entity(**NUMBER)],
        },
    )
    with pytest.raises(cv.Invalid, match="wire types must match"):
        _final_validate(HUB_CONFIG)


def test_linked_select_and_text_sensor_must_share_the_mapping(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={
            "text_sensor": [_entity(options=["Off", "On"], values=[0, 1])],
            "select": [_entity(options=["Low", "High"], values=[0, 1])],
        },
    )
    with pytest.raises(cv.Invalid, match="mapping differs"):
        _final_validate(HUB_CONFIG)


def test_linked_select_may_list_the_same_mapping_in_another_order(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={
            "text_sensor": [_entity(options=["Off", "On"], values=[0, 1])],
            "select": [_entity(options=["On", "Off"], values=[1, 0])],
        },
    )
    _final_validate(HUB_CONFIG)


@pytest.mark.parametrize(
    "bounds", [{"max_value": 1000}, {"min_value": -1, "max_value": 100}]
)
def test_number_bounds_must_fit_the_wire_type(bounds) -> None:
    with pytest.raises(cv.Invalid, match="must fit type U8"):
        tt_number.CONFIG_SCHEMA(
            {"name": "Setpoint", **COORDS, **NUMBER, CONF_TYPE: "U8", **bounds}
        )


def test_number_step_must_be_positive() -> None:
    with pytest.raises(cv.Invalid):
        tt_number.CONFIG_SCHEMA({"name": "Setpoint", **COORDS, **NUMBER, "step": 0})


@pytest.mark.parametrize("key", ["min_value", "max_value", "step"])
def test_number_raw_values_must_be_integers(key) -> None:
    with pytest.raises(cv.Invalid, match="no fractional part"):
        tt_number.CONFIG_SCHEMA({"name": "Setpoint", **COORDS, **NUMBER, key: 100.5})


@pytest.mark.parametrize(
    "bounds",
    [{"max_value": (1 << 22) + 1}, {"min_value": -(1 << 22) - 1, "max_value": 0}],
)
def test_number_bounds_must_be_exact_as_a_float(bounds) -> None:
    with pytest.raises(cv.Invalid, match="cannot hold every value exactly"):
        tt_number.CONFIG_SCHEMA(
            {"name": "Setpoint", **COORDS, **NUMBER, CONF_TYPE: "S32", **bounds}
        )


def test_text_sensor_without_options_is_accepted() -> None:
    tt_text_sensor.CONFIG_SCHEMA({"name": "Serial", **COORDS})


@pytest.mark.parametrize("lone", [{CONF_OPTIONS: ["Off"]}, {CONF_VALUES: [0]}])
def test_text_sensor_needs_options_and_values_together(lone) -> None:
    with pytest.raises(cv.Invalid, match="either none or all"):
        tt_text_sensor.CONFIG_SCHEMA({"name": "Mode", **COORDS, **lone})


def test_duplicate_option_values_are_rejected() -> None:
    with pytest.raises(cv.Invalid, match="'values' must be unique"):
        tt_select.CONFIG_SCHEMA(
            {
                "name": "Choice",
                **COORDS,
                CONF_OPTIONS: ["Off", "On"],
                CONF_VALUES: [1, 1],
            }
        )


def test_duplicate_select_labels_are_rejected() -> None:
    with pytest.raises(cv.Invalid, match="must be unique for a select"):
        tt_select.CONFIG_SCHEMA(
            {
                "name": "Choice",
                **COORDS,
                CONF_OPTIONS: ["Off", "Off"],
                CONF_VALUES: [0, 1],
            }
        )


def _hub(hub_id: str, device_type: str, addr: int) -> dict:
    return {
        CONF_ID: ID(hub_id),
        CONF_DEVICE_TYPE: device_type,
        CONF_DEVICE_ADDR: addr,
        CONF_LANGUAGE: "en",
    }


def _generated_names(hub: dict) -> set[str]:
    return {
        entity["name"]
        for _, entity in _get_data().generated_entities[str(hub[CONF_ID])]
    }


def test_preset_names_are_qualified_by_hub_when_type_and_address_repeat(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Two HV/8 devices on different buses would otherwise get identical names."""
    first, second = _hub("hv_a", "HV", 8), _hub("hv_b", "HV", 8)
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config={"toptronic": [first, second]}
    )
    _register_preset_entities(first)
    _register_preset_entities(second)
    names_a, names_b = _generated_names(first), _generated_names(second)
    assert names_a
    assert all(name.startswith("HV 8 hv_a: ") for name in names_a)
    assert not names_a & names_b


def test_preset_names_use_type_and_address_when_they_differ(
    set_core_config: SetCoreConfigCallable,
) -> None:
    first, second = _hub("hv_a", "HV", 8), _hub("hv_b", "HV", 9)
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config={"toptronic": [first, second]}
    )
    _register_preset_entities(first)
    assert all(name.startswith("HV 8: ") for name in _generated_names(first))
