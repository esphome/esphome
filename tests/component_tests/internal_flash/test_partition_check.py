"""Tests for the internal_flash check that a partition without size is in the partition table."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import EsphomeError


@pytest.mark.parametrize(
    "config_file", ["partition_listed.yaml", "partition_added.yaml"]
)
def test_partition_in_table_passes(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    assert "internal_flash::InternalFlash" in generate_main(
        component_config_path(config_file)
    )


def test_partition_not_in_table_raises(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    with pytest.raises(
        EsphomeError, match="Partition 'nothere' is not in the partition table"
    ):
        generate_main(component_config_path("partition_missing.yaml"))
