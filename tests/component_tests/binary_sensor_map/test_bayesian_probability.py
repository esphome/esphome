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


@pytest.mark.parametrize(
    ("key", "value"),
    [
        pytest.param("prob_given_true", 1e-46, id="given_true_underflow"),
        pytest.param("prob_given_false", 1e-46, id="given_false_underflow"),
        pytest.param("prob_given_true", 0.99999999, id="given_true_rounds_to_1"),
        pytest.param("prob_given_false", 0.99999999, id="given_false_rounds_to_1"),
    ],
)
def test_values_rounding_to_the_float32_endpoints_are_rejected(
    key: str, value: float
) -> None:
    """1e-46 and 0.99999999 round to 0.0f / 1.0f in the generated C++."""
    observation = {
        "binary_sensor": "bs1",
        "prob_given_true": 0.8,
        "prob_given_false": 0.2,
    }
    observation[key] = value
    with pytest.raises(cv.Invalid, match="rounds to"):
        cv.Schema(entry_bayesian_parameters)(observation)


@pytest.mark.parametrize("prior", [1e-46, 0.99999999])
def test_prior_rounding_to_the_float32_endpoints_is_rejected(prior: float) -> None:
    with pytest.raises(cv.Invalid, match="rounds to"):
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


@pytest.mark.parametrize(
    ("key", "value"),
    [
        pytest.param("prob_given_true", 1e-45, id="given_true_subnormal"),
        pytest.param("prob_given_false", 1e-45, id="given_false_subnormal"),
    ],
)
def test_subnormal_probabilities_are_rejected(key: str, value: float) -> None:
    """A subnormal float32 likelihood passes an endpoint check but the
    denominator's products underflow back to zero, publishing NaN anyway."""
    observation = {
        "binary_sensor": "bs1",
        "prob_given_true": 0.8,
        "prob_given_false": 0.2,
    }
    observation[key] = value
    with pytest.raises(cv.Invalid, match="subnormal"):
        cv.Schema(entry_bayesian_parameters)(observation)


def test_subnormal_prior_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="subnormal"):
        CONFIG_SCHEMA(
            {
                "type": "bayesian",
                "name": "Bayes",
                "prior": 1e-45,
                "observations": [
                    {
                        "binary_sensor": "bs1",
                        "prob_given_true": 0.8,
                        "prob_given_false": 0.2,
                    }
                ],
            }
        )


@pytest.mark.parametrize(
    ("key", "value"),
    [
        pytest.param("prob_given_true", float("nan"), id="given_true_nan"),
        pytest.param("prob_given_false", float("nan"), id="given_false_nan"),
    ],
)
def test_nan_probabilities_get_a_probability_error(key: str, value: float) -> None:
    """NaN must be reported as an unusable probability, not a range error."""
    observation = {
        "binary_sensor": "bs1",
        "prob_given_true": 0.8,
        "prob_given_false": 0.2,
    }
    observation[key] = value
    with pytest.raises(cv.Invalid, match="finite probability"):
        cv.Schema(entry_bayesian_parameters)(observation)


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
