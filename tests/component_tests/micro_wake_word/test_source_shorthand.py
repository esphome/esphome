"""Tests for the micro_wake_word github shorthand validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.micro_wake_word import (
    _GIT_SHORTHAND_RE,
    CONF_MODELS,
    CONFIG_SCHEMA,
    _validate_model_source,
)
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable

MALFORMED_SHORTHANDS = [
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
]


@pytest.mark.parametrize(("shorthand", "match"), MALFORMED_SHORTHANDS)
def test_malformed_shorthand_names_the_problem(shorthand: str, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        _validate_model_source(shorthand)


@pytest.mark.parametrize(("shorthand", "match"), MALFORMED_SHORTHANDS[:2])
def test_config_error_keeps_the_parser_message(
    shorthand: str, match: str, set_core_config: SetCoreConfigCallable
) -> None:
    """The detailed message must survive MODEL_SOURCE_SCHEMA's Any(msg=...)."""
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid, match=match):
        CONFIG_SCHEMA({CONF_MODELS: [shorthand]})


def test_plain_string_gets_the_generic_message(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(
        cv.Invalid,
        match=r"Not a valid model name, local path, http\(s\) url, or github shorthand",
    ):
        CONFIG_SCHEMA({CONF_MODELS: ["invalid string, not shorthand"]})


def test_http_urls_are_not_treated_as_git_shorthands() -> None:
    assert _GIT_SHORTHAND_RE.match("https://github.com/esphome/x.json") is None
    assert _GIT_SHORTHAND_RE.match("http://github.com/esphome/x.json") is None
