"""The built-in model tables: payload sizes and fields that must not overlap."""

import pytest

from esphome.components.vbus import MODELS as VBUS_MODELS, payload_size
from esphome.components.vbus.binary_sensor import MODELS as BINARY_SENSOR_MODELS
from esphome.components.vbus.sensor import MODELS as SENSOR_MODELS


# The smallest payload that holds every field of each model.
@pytest.mark.parametrize(
    ("model", "sensor_size", "binary_sensor_size"),
    [
        ("deltasol_bs_plus", 28, 16),
        ("deltasol_bs_2009", 34, 26),
        ("deltasol_bs2", 26, 11),
        ("deltasol_c", 24, 11),
        ("deltasol_cs2", 30, 19),
        ("deltasol_cs4", 40, 21),
        ("deltasol_cs_plus", 40, 21),
    ],
)
def test_payload_size(model: str, sensor_size: int, binary_sensor_size: int) -> None:
    assert payload_size(SENSOR_MODELS[model]) == sensor_size
    assert payload_size(BINARY_SENSOR_MODELS[model]) == binary_sensor_size


def test_every_model_has_both_platforms() -> None:
    assert SENSOR_MODELS.keys() == VBUS_MODELS.keys()
    assert BINARY_SENSOR_MODELS.keys() == VBUS_MODELS.keys()


@pytest.mark.parametrize("model", SENSOR_MODELS)
def test_sensor_fields_do_not_overlap(model: str) -> None:
    used: set[int] = set()
    for field in SENSOR_MODELS[model].values():
        taken = set(range(field.offset, field.offset + field.size))
        assert not used & taken
        used |= taken


@pytest.mark.parametrize("model", BINARY_SENSOR_MODELS)
def test_binary_sensor_fields_do_not_overlap(model: str) -> None:
    fields = BINARY_SENSOR_MODELS[model].values()
    for field in fields:
        assert field.format.bit_count() == 1
    assert len({(field.offset, field.format) for field in fields}) == len(fields)


# Sensors are published in table order, and an on_value automation may read another sensor of the
# same telegram, so the order of each model must not change.
@pytest.mark.parametrize(
    ("model", "order"),
    [
        (
            "deltasol_bs_plus",
            ["pump_speed_1", "pump_speed_2", "operating_hours_1", "operating_hours_2"]
            + ["heat_quantity", "time", "version"],
        ),
        (
            "deltasol_bs_2009",
            ["pump_speed_1", "pump_speed_2", "operating_hours_1", "operating_hours_2"]
            + ["heat_quantity", "time", "version"],
        ),
        (
            "deltasol_bs2",
            ["pump_speed_1", "pump_speed_2", "operating_hours_1", "operating_hours_2"]
            + ["heat_quantity", "version"],
        ),
        (
            "deltasol_c",
            ["pump_speed_1", "pump_speed_2", "operating_hours_1", "operating_hours_2"]
            + ["heat_quantity", "time"],
        ),
        (
            "deltasol_cs2",
            ["pump_speed", "operating_hours", "heat_quantity", "version"],
        ),
        (
            "deltasol_cs4",
            ["temperature_5", "pump_speed_1", "pump_speed_2", "operating_hours_1"]
            + ["operating_hours_2", "heat_quantity", "time", "version", "flow_rate"],
        ),
        (
            "deltasol_cs_plus",
            ["temperature_5", "pump_speed_1", "pump_speed_2", "operating_hours_1"]
            + ["operating_hours_2", "heat_quantity", "time", "version", "flow_rate"],
        ),
    ],
)
def test_sensor_publish_order(model: str, order: list[str]) -> None:
    temperatures = ["temperature_1", "temperature_2", "temperature_3", "temperature_4"]
    assert list(SENSOR_MODELS[model]) == temperatures + order
