"""Tests for the filesystem path validator."""

import pytest

from esphome.components import filesystem
import esphome.config_validation as cv


def test_validate_path_accepts_absolute() -> None:
    assert filesystem.validate_path("/logs/a.txt") == "/logs/a.txt"


@pytest.mark.parametrize("value", ["logs/a.txt", "/a\0b", 5])
def test_validate_path_rejects(value: object) -> None:
    with pytest.raises(cv.Invalid):
        filesystem.validate_path(value)


def test_validate_vfs_path_accepts_15_bytes() -> None:
    assert filesystem.validate_vfs_path("/" + "a" * 14) == "/" + "a" * 14


@pytest.mark.parametrize("value", ["/" + "a" * 15, "/" + "\u00e9" * 8, "/a/b", "/"])
def test_validate_vfs_path_rejects(value: str) -> None:
    with pytest.raises(cv.Invalid):
        filesystem.validate_vfs_path(value)
