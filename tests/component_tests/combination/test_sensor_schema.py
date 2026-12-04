import pytest

from esphome import config_validation as cv
from esphome.components.combination.sensor import (
    CONFIG_SCHEMA,
    WEIGHTED_MEAN_SOURCE_SCHEMA,
)
from esphome.core import Lambda


@pytest.mark.parametrize(
    "config",
    [
        {"type": "kalman", "name": "Combination", "process_std_dev": 1.0},
        {"type": "linear", "name": "Combination"},
        {"type": "max", "name": "Combination"},
        {"type": "mean", "name": "Combination"},
        {"type": "median", "name": "Combination"},
        {"type": "min", "name": "Combination"},
        {"type": "most_recently_updated", "name": "Combination"},
        {"type": "range", "name": "Combination"},
        {"type": "sum", "name": "Combination"},
        {"type": "weighted_mean", "name": "Combination"},
    ],
)
def test_combination_types_require_at_least_one_source(
    config: dict[str, str | float],
) -> None:
    with pytest.raises(cv.Invalid, match="at least 1"):
        CONFIG_SCHEMA({**config, "sources": []})


@pytest.mark.parametrize("weight", [0.0, 1.5, Lambda("return 1.0f;")])
def test_weighted_mean_accepts_weights(weight: float | Lambda) -> None:
    config = WEIGHTED_MEAN_SOURCE_SCHEMA({"source": "source", "weight": weight})
    assert config["weight"] == weight


def test_weighted_mean_rejects_a_negative_weight() -> None:
    with pytest.raises(cv.Invalid):
        WEIGHTED_MEAN_SOURCE_SCHEMA({"source": "source", "weight": -1.0})
