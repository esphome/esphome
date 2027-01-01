"""Tests for the max_response_buffer_size limit."""

import pytest

from esphome import config_validation as cv
from esphome.components.http_request import (
    CONF_MAX_RESPONSE_BUFFER_SIZE,
    HTTP_REQUEST_ACTION_SCHEMA,
)
from esphome.const import CONF_URL


@pytest.mark.parametrize("size", ["2147483647B", "1GB"])
def test_max_response_buffer_size_accepted(size: str) -> None:
    config = HTTP_REQUEST_ACTION_SCHEMA(
        {CONF_URL: "http://example.com", CONF_MAX_RESPONSE_BUFFER_SIZE: size}
    )
    assert config[CONF_MAX_RESPONSE_BUFFER_SIZE] == cv.validate_bytes(size)


# Past 31 bits the size no longer fits the action's field, and at SIZE_MAX the terminator byte wraps
@pytest.mark.parametrize("size", ["2147483648B", "4294967295B", "5GB"])
def test_max_response_buffer_size_rejected(size: str) -> None:
    with pytest.raises(cv.Invalid, match="must be at most 2147483647"):
        HTTP_REQUEST_ACTION_SCHEMA(
            {CONF_URL: "http://example.com", CONF_MAX_RESPONSE_BUFFER_SIZE: size}
        )
