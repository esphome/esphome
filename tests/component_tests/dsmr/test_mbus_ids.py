"""The dsmr MBus ids must stay inside the DSMR P1 channel range."""

import pytest

from esphome import config_validation as cv
from esphome.components.dsmr import CONFIG_SCHEMA


def _base(**extra):
    config = {"id": "dsmr", "uart_id": "uart_bus"}
    config.update(extra)
    return config


@pytest.mark.parametrize(
    "key",
    ["gas_mbus_id", "water_mbus_id", "thermal_mbus_id"],
)
@pytest.mark.parametrize(
    "value",
    [0, -1, 5, 100],
)
def test_mbus_ids_outside_the_p1_channels_are_rejected(key, value):
    """The P1 telegram carries M-Bus device numbers 1-4 only.

    A build flag with any other number can never match a telegram line, so the
    meter silently never published anything for it instead of raising a config
    error.
    """
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA(_base(**{key: value}))


@pytest.mark.parametrize(
    "key",
    ["gas_mbus_id", "water_mbus_id", "thermal_mbus_id"],
)
@pytest.mark.parametrize(
    "value",
    [1, 2, 3, 4],
)
def test_p1_channel_ids_validate(key, value):
    """Every real M-Bus channel number keeps validating."""
    CONFIG_SCHEMA(_base(**{key: value}))
