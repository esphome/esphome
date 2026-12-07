"""Tests for final_validate_filesystem."""

from collections.abc import Iterator

import pytest

from esphome.components import filesystem
from esphome.components.storage import CONF_STORAGE_ID
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PLATFORM
from esphome.core import ID
import esphome.final_validate as fv
from esphome.types import ConfigType


def _entry(fs_id: str, device: str, vfs_path: str | None = None) -> ConfigType:
    entry = {CONF_PLATFORM: "fatfs", CONF_ID: ID(fs_id), CONF_STORAGE_ID: ID(device)}
    if vfs_path is not None:
        entry[filesystem.CONF_VFS_PATH] = vfs_path
    return entry


@pytest.fixture
def entries() -> Iterator[list[ConfigType]]:
    entries: list[ConfigType] = []
    token = fv.full_config.set({filesystem.DOMAIN: entries})
    yield entries
    fv.full_config.reset(token)


def test_one_filesystem_per_device_passes(entries: list[ConfigType]) -> None:
    entries += [_entry("fs_a", "disk_a"), _entry("fs_b", "disk_b")]
    assert filesystem.final_validate_filesystem(entries[1]) is entries[1]


def test_two_filesystems_on_one_device_raise(entries: list[ConfigType]) -> None:
    entries += [_entry("fs_a", "disk"), _entry("fs_b", "disk")]
    with pytest.raises(
        cv.Invalid, match="'disk' has more than one filesystem: fs_a, fs_b"
    ) as err:
        filesystem.final_validate_filesystem(entries[1])
    assert err.value.path == [CONF_STORAGE_ID]


def test_different_mount_points_pass(entries: list[ConfigType]) -> None:
    entries += [_entry("fs_a", "disk_a", "/sd"), _entry("fs_b", "disk_b", "/data")]
    assert filesystem.final_validate_filesystem(entries[1]) is entries[1]


def test_two_filesystems_on_one_mount_point_raise(entries: list[ConfigType]) -> None:
    entries += [_entry("fs_a", "disk_a", "/sd"), _entry("fs_b", "disk_b", "/sd")]
    with pytest.raises(
        cv.Invalid, match="'/sd' is used by more than one filesystem: fs_a, fs_b"
    ) as err:
        filesystem.final_validate_filesystem(entries[1])
    assert err.value.path == [filesystem.CONF_VFS_PATH]
