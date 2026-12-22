"""Tests for the binary_sensor_map Bayesian probability bounds."""

import pytest

from esphome import config_validation as cv
from esphome.components.binary_sensor_map.sensor import (
    CONFIG_SCHEMA,
    entry_bayesian_parameters,
)


@pytest.mark.parametrize(
    ("key", "value", "match"),
    [
        pytest.param("prob_given_true", 0, "higher than", id="given_true_0"),
        pytest.param("prob_given_true", 1, "lower than", id="given_true_1"),
        pytest.param("prob_given_false", 0, "higher than", id="given_false_0"),
        pytest.param("prob_given_false", 1, "lower than", id="given_false_1"),
    ],
)
def test_observation_probabilities_are_strictly_between_0_and_1(
    key: str, value: float, match: str
) -> None:
    """A 0/1 likelihood makes the update divide by zero for some sensor state."""
    observation = {
        "binary_sensor": "bs1",
        "prob_given_true": 0.8,
        "prob_given_false": 0.2,
    }
    observation[key] = value
    with pytest.raises(cv.Invalid, match=match):
        cv.Schema(entry_bayesian_parameters)(observation)


@pytest.mark.parametrize("prior", [0, 1])
def test_prior_is_strictly_between_0_and_1(prior: float) -> None:
    """A 0/1 prior leaves the update denominator zero for some sensor state."""
    with pytest.raises(cv.Invalid, match="higher than|lower than"):
        CONFIG_SCHEMA(
            {
                "type": "bayesian",
                "name": "Bayes",
                "prior": prior,
                "observations": [
                    {
                        "binary_sensor": "bs1",
                        "prob_given_true": 0.8,
                        "prob_given_false": 0.2,
                    }
                ],
            }
        )


def test_accepts_probabilities_strictly_between_0_and_1() -> None:
    config = CONFIG_SCHEMA(
        {
            "type": "bayesian",
            "name": "Bayes",
            "prior": 0.5,
            "observations": [
                {
                    "binary_sensor": "bs1",
                    "prob_given_true": 0.8,
                    "prob_given_false": 0.2,
                }
            ],
        }
    )
    assert config["prior"] == 0.5
