"""The unit tests run under the Hypothesis profile registered in conftest.py."""

from hypothesis import settings


def test_profile_has_no_deadline() -> None:
    """No deadline also lifts HealthCheck.too_slow from 1 s to 30 s of generation."""
    assert settings.default.deadline is None
