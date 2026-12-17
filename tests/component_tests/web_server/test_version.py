"""Tests for web_server version validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.web_server import CONFIG_SCHEMA
from esphome.const import CONF_VERSION, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize("version", [1, "1"])
def test_version_1_rejected(
    set_core_config: SetCoreConfigCallable, version: int | str
) -> None:
    """Version 1 was removed; the error names the release and the versions to use."""
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(
        cv.Invalid,
        match=(
            r"Version 1 of 'web_server' was removed in 2027\.1\.0\. "
            r"Use version 2 \(the default\) or version 3\."
        ),
    ):
        CONFIG_SCHEMA({CONF_VERSION: version})


@pytest.mark.parametrize(("version", "expected"), [(None, 2), (2, 2), (3, 3)])
def test_supported_versions_accepted(
    set_core_config: SetCoreConfigCallable, version: int | None, expected: int
) -> None:
    """Versions 2 and 3 validate, and version 2 is the default."""
    set_core_config(PlatformFramework.ESP32_IDF)
    config = {} if version is None else {CONF_VERSION: version}
    assert CONFIG_SCHEMA(config)[CONF_VERSION] == expected
