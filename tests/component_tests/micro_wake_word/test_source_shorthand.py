"""Tests for the micro_wake_word github shorthand validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.micro_wake_word import _validate_source_shorthand


@pytest.mark.parametrize(
    ("shorthand", "match"),
    [
        pytest.param(
            "someplace://esphome/non-existant-repo/file1.yml@main",
            "Unknown git domain someplace",
            id="unknown_domain",
        ),
        pytest.param(
            "github://esphome/file1.yml",
            "URL is not in expected github://username/name/",
            id="missing_repo",
        ),
        pytest.param(
            "github://esphome/non-existant-repo/@main",
            "URL is not in expected github://username/name/",
            id="missing_file",
        ),
        pytest.param(
            "invalid string, not shorthand",
            "URL is not in expected github://username/name/",
            id="not_a_url",
        ),
    ],
)
def test_rejects_malformed_shorthand_with_config_error(
    shorthand: str, match: str
) -> None:
    with pytest.raises(cv.Invalid, match=match):
        _validate_source_shorthand(shorthand)
