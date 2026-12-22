"""Tests for the partition check of the nor_flash storage platform."""

from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.nor_flash.storage import (
    CONF_PARTITIONS,
    PARTITION_SCHEMA,
    validate_partitions,
)
from esphome.const import CONF_ID, CONF_OFFSET, CONF_SIZE

KB = 1024
MB = 1024 * KB


def _config(*partitions: dict[str, Any]) -> dict[str, Any]:
    return {
        CONF_PARTITIONS: [
            {CONF_ID: f"part_{i}", **partition}
            for i, partition in enumerate(partitions)
        ]
    }


def _offsets(config: dict[str, Any]) -> list[int]:
    return [partition[CONF_OFFSET] for partition in config[CONF_PARTITIONS]]


def test_without_partitions() -> None:
    assert validate_partitions({}) == {}


def test_offsets_follow_the_previous_partition() -> None:
    config = validate_partitions(
        _config({CONF_SIZE: 4 * MB}, {CONF_SIZE: 64 * KB}, {CONF_OFFSET: 6 * MB})
    )
    assert _offsets(config) == [0, 4 * MB, 6 * MB]


@pytest.mark.parametrize(
    ("partitions", "message", "path"),
    [
        (
            [{CONF_OFFSET: 100, CONF_SIZE: 4 * KB}],
            "offset must be a multiple of 4096",
            [CONF_PARTITIONS, 0, CONF_OFFSET],
        ),
        (
            [{CONF_SIZE: 5000}],
            "size must be a multiple of 4096",
            [CONF_PARTITIONS, 0, CONF_SIZE],
        ),
        (
            [{CONF_SIZE: 1 * MB}, {CONF_OFFSET: 512 * KB, CONF_SIZE: 4 * KB}],
            "in order and must not overlap",
            [CONF_PARTITIONS, 1, CONF_OFFSET],
        ),
        (
            [{CONF_OFFSET: 1 * MB}, {CONF_SIZE: 4 * KB}],
            "Only the last partition",
            [CONF_PARTITIONS, 0],
        ),
        (
            [{CONF_OFFSET: 15 * MB, CONF_SIZE: 2 * MB}],
            "end within 16 MiB",
            [CONF_PARTITIONS, 0],
        ),
        (
            [{CONF_OFFSET: 16 * MB}],
            "below 16 MiB",
            [CONF_PARTITIONS, 0, CONF_OFFSET],
        ),
    ],
)
def test_rejects(partitions: list[dict[str, Any]], message: str, path: list) -> None:
    with pytest.raises(cv.Invalid, match=message) as error:
        validate_partitions(_config(*partitions))
    assert error.value.path == path


@pytest.mark.parametrize(
    ("value", "expected"), [(0, 0), ("0", 0), ("4MB", 4 * MB), (8192, 8192)]
)
def test_offset_accepts_zero_and_sizes(value: Any, expected: int) -> None:
    assert (
        PARTITION_SCHEMA({CONF_ID: "part", CONF_OFFSET: value})[CONF_OFFSET] == expected
    )
