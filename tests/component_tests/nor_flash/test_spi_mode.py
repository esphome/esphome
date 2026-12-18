"""Tests for the SPI mode check of the nor_flash storage platform."""

import pytest

from esphome import config_validation as cv
from esphome.components.nor_flash.storage import check_spi_mode
from esphome.components.spi import CONF_SPI_MODE


@pytest.mark.parametrize("mode", [None, "MODE0", "MODE3"])
def test_accepts_modes_0_and_3(mode: str | None) -> None:
    config = {} if mode is None else {CONF_SPI_MODE: mode}
    assert check_spi_mode(config) is config


@pytest.mark.parametrize("mode", ["MODE1", "MODE2"])
def test_rejects_modes_1_and_2(mode: str) -> None:
    with pytest.raises(cv.Invalid, match="need SPI mode 0 or 3") as error:
        check_spi_mode({CONF_SPI_MODE: mode})
    assert error.value.path == [CONF_SPI_MODE]
