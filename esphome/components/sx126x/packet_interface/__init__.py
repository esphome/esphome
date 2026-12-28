from esphome.components import packet_interface
from esphome.components.packet_interface import CONF_MAX_PACKET_SIZE
from esphome.components.packet_interface.radio_link import (
    MAX_PACKET_SIZE,
    new_radio_link,
    radio_link_final_validate,
    radio_link_schema,
)
import esphome.config_validation as cv
from esphome.types import ConfigType

from .. import (
    CC1101_MAX_PACKET_SIZE,
    CONF_CC1101_FRAMING,
    CONF_MODULATION,
    CONF_PAYLOAD_LENGTH,
    CONF_RX_START,
    CONF_SX126X_ID,
    CONF_SYNC_VALUE,
    SX126x,
    SX126xListener,
    sx126x_ns,
)

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["sx126x"]

SX126xPacketInterface = sx126x_ns.class_(
    "SX126xPacketInterface", packet_interface.PacketInterface, SX126xListener
)

CONFIG_SCHEMA = radio_link_schema(SX126xPacketInterface, CONF_SX126X_ID, SX126x)


def _check_fsk(config: ConfigType, radio: ConfigType) -> None:
    """Without LoRa, the radio can tell that a packet is arriving only from its sync word, which listen before talk
    needs. Packets with CC1101 framing are shorter.
    """
    if radio[CONF_MODULATION] != "LORA" and not radio[CONF_SYNC_VALUE]:
        raise cv.Invalid(
            f"Without LoRa modulation the radio needs a '{CONF_SYNC_VALUE}', so that the link can tell when a packet "
            "is arriving and not send over it",
            path=[CONF_SX126X_ID],
        )
    if config[CONF_MAX_PACKET_SIZE] > (limit := _receive_limit(radio)):
        raise cv.Invalid(
            f"With '{CONF_CC1101_FRAMING}' the radio sends at most {limit} bytes",
            path=[CONF_MAX_PACKET_SIZE],
        )


def _receive_limit(radio: ConfigType) -> int:
    return CC1101_MAX_PACKET_SIZE if radio.get(CONF_CC1101_FRAMING) else MAX_PACKET_SIZE


FINAL_VALIDATE_SCHEMA = radio_link_final_validate(
    CONF_SX126X_ID, CONF_PAYLOAD_LENGTH, CONF_RX_START, _check_fsk, _receive_limit
)


async def to_code(config: ConfigType) -> None:
    await new_radio_link(config, CONF_SX126X_ID, _receive_limit)
