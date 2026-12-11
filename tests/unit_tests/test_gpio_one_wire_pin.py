import pytest

from esphome.components.gpio.one_wire import validate_open_drain_pin
import esphome.config_validation as cv
from esphome.const import CONF_INVERTED


@pytest.mark.parametrize("inverted", [False, True])
def test_gpio_one_wire_rejects_inverted_pin(inverted: bool) -> None:
    pin = {CONF_INVERTED: inverted}
    if inverted:
        with pytest.raises(cv.Invalid, match="does not support inverted pins"):
            validate_open_drain_pin(pin)
    else:
        assert validate_open_drain_pin(pin) is pin
