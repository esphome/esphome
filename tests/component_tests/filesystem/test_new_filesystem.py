"""Tests for new_filesystem."""

import asyncio

import pytest

from esphome.components import filesystem
from esphome.components.storage import CONF_STORAGE_ID
from esphome.const import CONF_ID
from esphome.core import CORE, ID, EsphomeError


@pytest.fixture(autouse=True)
def _clear_data() -> None:
    CORE.data.pop(filesystem.DOMAIN, None)


def test_two_filesystems_on_one_device_raise() -> None:
    filesystem._get_data().devices["disk"] = "fs_a"
    config = {
        CONF_ID: ID("fs_b", is_declaration=True, type=filesystem.Filesystem),
        CONF_STORAGE_ID: ID("disk"),
    }
    with pytest.raises(EsphomeError, match="'fs_a' and 'fs_b' both use .*'disk'"):
        asyncio.run(filesystem.new_filesystem(config))
