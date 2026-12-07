"""The built-in model tables: payload sizes and fields that must not overlap."""

import pytest

from esphome.components.vbus import MODELS as VBUS_MODELS, Field
from esphome.components.vbus.binary_sensor import MODELS as BINARY_SENSOR_MODELS
from esphome.components.vbus.sensor import MODELS as SENSOR_MODELS


def payload_size(fields: dict[str, Field]) -> int:
    return max(field.offset + field.size for field in fields.values())


# The payload size each model's telegram has, from the Resol VBus specification.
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
