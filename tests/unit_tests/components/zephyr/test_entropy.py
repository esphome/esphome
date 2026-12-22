"""Tests for zephyr_entropy_to_code(), the entropy source every variant picks with."""

from __future__ import annotations

import logging
from unittest.mock import MagicMock

import pytest

from esphome.components import zephyr
from esphome.components.stm32.zephyr_variants import stm32c5
from esphome.components.zephyr import dts_lookup, zephyr_data, zephyr_entropy_to_code
from esphome.components.zephyr.const import KEY_PRJ_CONF
from esphome.const import CONF_FRAMEWORK, KEY_CORE
from esphome.core import CORE

BOARD = "nucleo_c5a3zg"


@pytest.fixture
def rng(monkeypatch: pytest.MonkeyPatch) -> MagicMock:
    """A build of `BOARD`; the RNG lookup finds nothing unless a test sets one."""
    CORE.data[KEY_CORE] = {}
    stm32c5.config_schema({CONF_FRAMEWORK: {}})
    lookup = MagicMock(return_value=None)
    monkeypatch.setattr(dts_lookup, "get_rng_node_label", lookup)
    return lookup


def _generators() -> set[str]:
    return {k for k in zephyr_data()[KEY_PRJ_CONF][""] if k.endswith("_GENERATOR")}


def test_no_hardware_source_skips_the_lookup(rng: MagicMock) -> None:
    """A chip whose RNG is unusable never reads it."""
    zephyr_entropy_to_code(None, allow_insecure=True)

    rng.assert_not_called()
    assert _generators() == {"CONFIG_TEST_RANDOM_GENERATOR"}


def test_allow_insecure_when_the_board_has_no_rng(rng: MagicMock) -> None:
    """In some variants only part of the chips have an RNG."""
    zephyr_entropy_to_code("st,stm32-rng", allow_insecure=True)

    rng.assert_called_once_with(BOARD, "st,stm32-rng")
    assert _generators() == {"CONFIG_TEST_RANDOM_GENERATOR"}


@pytest.mark.parametrize(
    ("advice", "ending"),
    [
        ("", "TLS keys are not secure."),
        ("Use NCS.", "TLS keys are not secure. Use NCS."),
    ],
)
def test_warns_about_the_test_generator(
    rng: MagicMock, caplog: pytest.LogCaptureFixture, advice: str, ending: str
) -> None:
    with caplog.at_level(logging.WARNING, logger=zephyr.__name__):
        zephyr_entropy_to_code(None, advice, allow_insecure=True)

    [message] = [r.getMessage() for r in caplog.records if r.name == zephyr.__name__]
    assert message.startswith(f"Board '{BOARD}' has no hardware random number")
    assert message.endswith(ending)
