from esphome.components import packet_interface
from esphome.components.const import CONF_PACKET_MODE
from esphome.components.packet_interface.radio_link import (
    new_radio_link,
    radio_link_final_validate,
)
import esphome.config_validation as cv
from esphome.types import ConfigType

from .. import (
    CONF_CC1101_ID,
    CONF_MANCHESTER,
    CONF_MODULATION_TYPE,
    CONF_NUM_PREAMBLE,
    CONF_PACKET_LENGTH,
    CONF_SYMBOL_RATE,
    CONF_SYNC0,
    CONF_SYNC1,
    CONF_SYNC_MODE,
    CC1101Component,
    CC1101Listener,
    ns,
)

CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["cc1101"]

# The FIFO also holds the length byte
MAX_PACKET_SIZE = 63
# By num_preamble
PREAMBLE_BYTES = (2, 3, 4, 6, 8, 12, 16, 24)

CC1101PacketInterface = ns.class_(
    "CC1101PacketInterface", packet_interface.PacketInterface, CC1101Listener
)

# radio_link_schema() would default to 255 bytes, more than the radio sends
CONFIG_SCHEMA = packet_interface.packet_interface_schema(
    CC1101PacketInterface,
    MAX_PACKET_SIZE,
    MAX_PACKET_SIZE,
    chooses_reliability_timeout=True,
).extend({cv.GenerateID(CONF_CC1101_ID): cv.use_id(CC1101Component)})


def _check(config: ConfigType, radio: ConfigType) -> None:
    """The radio must send packets, and listen before talk needs its sync word to tell a packet is arriving."""
    if not radio[CONF_PACKET_MODE]:
        raise cv.Invalid(
            f"The radio's '{CONF_PACKET_MODE}' must be true, as a link sends packets",
            path=[CONF_CC1101_ID],
        )
    if radio[CONF_SYNC_MODE] == "None":
        raise cv.Invalid(
            f"The radio needs a '{CONF_SYNC_MODE}' other than 'None', so that the link can tell when a packet is "
            "arriving and not send over it",
            path=[CONF_CC1101_ID],
        )


def _receive_limit(radio: ConfigType) -> int:
    return MAX_PACKET_SIZE


def _airtime_settings(radio: ConfigType) -> ConfigType:
    bitrate = radio[CONF_SYMBOL_RATE]
    preamble_size = PREAMBLE_BYTES[radio[CONF_NUM_PREAMBLE]]
    if radio[CONF_MANCHESTER]:
        bitrate /= 2
    sync_value = [radio[CONF_SYNC1], radio[CONF_SYNC0]]
    if radio[CONF_SYNC_MODE] == "30/32":
        sync_value *= 2  # Sent twice
    if radio[CONF_MODULATION_TYPE] == "4-FSK":
        # Two bits per symbol, but the preamble and the sync word are sent as 2-FSK
        bitrate *= 2
        preamble_size *= 2
        sync_value *= 2
    return {
        "modulation": "FSK",
        "bitrate": bitrate,
        "preamble_size": preamble_size,
        "sync_value": sync_value,
    }


FINAL_VALIDATE_SCHEMA = radio_link_final_validate(
    CONF_CC1101_ID, CONF_PACKET_LENGTH, None, _check, _receive_limit, _airtime_settings
)


async def to_code(config: ConfigType) -> None:
    await new_radio_link(config, CONF_CC1101_ID, _receive_limit, _airtime_settings)
